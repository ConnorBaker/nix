#include "linux-derivation-builder.hh"
#include "unix-derivation-builder-impl.hh"
#include "chroot-derivation-builder.hh"
#include "chroot-linux-derivation-builder.hh"

#include "store-config-private.hh"

#include "nix/store/globals.hh"
#include "nix/store/personality.hh"
#include "nix/store/filetransfer.hh"
#include "nix/util/cgroup.hh"
#include "nix/util/linux-namespaces.hh"
#include "nix/util/file-system-at.hh"
#include "nix/util/os-filename.hh"
#include "nix/util/logging.hh"
#include "nix/util/serialise.hh"
#include "nix/util/config-global.hh"
#include "nix/util/current-process.hh"
#include "nix/util/unix-domain-socket.hh"
#include "nix/util/signals.hh"
#include "nix/store/derivation/aterm.hh"
#include "nix/store/builtins.hh"
#include "linux/fchmodat2-compat.hh"
#include "nix/util/system-error.hh"

#include <algorithm>
#include <string_view>
#include <cassert>
#include <cstdint>
#include <atomic>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/ip.h>
#include <sys/mman.h>
#include <sched.h>
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/syscall.h>
#include <sys/prctl.h>
#include <grp.h>
#include <dlfcn.h>
#include <sys/socket.h>

#if HAVE_SECCOMP
#  include <seccomp.h>
#endif

#define pivot_root(new_root, put_old) (syscall(SYS_pivot_root, new_root, put_old))

/* Polyfill for musl that doesn't have the syscall wrappers. */

#if !HAVE_OPEN_TREE

#  ifndef OPEN_TREE_CLONE
#    define OPEN_TREE_CLONE 1
#  endif

#  ifndef OPEN_TREE_CLOEXEC
#    define OPEN_TREE_CLOEXEC O_CLOEXEC
#  endif

static int open_tree(int dirfd, const char * filename, unsigned int flags)
{
    return ::syscall(__NR_open_tree, dirfd, filename, flags);
}

#endif

#if !HAVE_MOVE_MOUNT

#  ifndef MOVE_MOUNT_F_EMPTY_PATH
#    define MOVE_MOUNT_F_EMPTY_PATH 0x00000004
#  endif

#  ifndef MOVE_MOUNT_T_EMPTY_PATH
#    define MOVE_MOUNT_T_EMPTY_PATH 0x00000040
#  endif

static int move_mount(int sourceDirFd, const char * source, int destDirFd, const char * dest, unsigned int flags)
{
    return ::syscall(__NR_move_mount, sourceDirFd, source, destDirFd, dest, flags);
}

#endif

namespace nix {

void setupSeccomp(const LocalSettings & localSettings)
{
    if (!localSettings.filterSyscalls)
        return;

#if HAVE_SECCOMP
    scmp_filter_ctx ctx;

    if (!(ctx = seccomp_init(SCMP_ACT_ALLOW)))
        throw SysError("unable to initialize seccomp mode 2");

    Finally cleanup([&]() { seccomp_release(ctx); });

    constexpr std::string_view nativeSystem = NIX_LOCAL_SYSTEM;

    if (nativeSystem == "x86_64-linux" && seccomp_arch_add(ctx, SCMP_ARCH_X86) != 0)
        throw SysError("unable to add 32-bit seccomp architecture");

    if (nativeSystem == "x86_64-linux" && seccomp_arch_add(ctx, SCMP_ARCH_X32) != 0)
        throw SysError("unable to add X32 seccomp architecture");

    if (nativeSystem == "aarch64-linux" && seccomp_arch_add(ctx, SCMP_ARCH_ARM) != 0)
        printError(
            "unable to add ARM seccomp architecture; this may result in spurious build failures if running 32-bit ARM processes");

    if (nativeSystem == "mips64-linux" && seccomp_arch_add(ctx, SCMP_ARCH_MIPS) != 0)
        printError("unable to add mips seccomp architecture");

    if (nativeSystem == "mips64-linux" && seccomp_arch_add(ctx, SCMP_ARCH_MIPS64N32) != 0)
        printError("unable to add mips64-*abin32 seccomp architecture");

    if (nativeSystem == "mips64el-linux" && seccomp_arch_add(ctx, SCMP_ARCH_MIPSEL) != 0)
        printError("unable to add mipsel seccomp architecture");

    if (nativeSystem == "mips64el-linux" && seccomp_arch_add(ctx, SCMP_ARCH_MIPSEL64N32) != 0)
        printError("unable to add mips64el-*abin32 seccomp architecture");

    /* Prevent builders from creating setuid/setgid binaries. */
    for (int perm : {S_ISUID, S_ISGID}) {
        if (seccomp_rule_add(
                ctx,
                SCMP_ACT_ERRNO(EPERM),
                SCMP_SYS(chmod),
                1,
                SCMP_A1(SCMP_CMP_MASKED_EQ, (scmp_datum_t) perm, (scmp_datum_t) perm))
            != 0)
            throw SysError("unable to add seccomp rule");

        if (seccomp_rule_add(
                ctx,
                SCMP_ACT_ERRNO(EPERM),
                SCMP_SYS(fchmod),
                1,
                SCMP_A1(SCMP_CMP_MASKED_EQ, (scmp_datum_t) perm, (scmp_datum_t) perm))
            != 0)
            throw SysError("unable to add seccomp rule");

        if (seccomp_rule_add(
                ctx,
                SCMP_ACT_ERRNO(EPERM),
                SCMP_SYS(fchmodat),
                1,
                SCMP_A2(SCMP_CMP_MASKED_EQ, (scmp_datum_t) perm, (scmp_datum_t) perm))
            != 0)
            throw SysError("unable to add seccomp rule");

        if (seccomp_rule_add(
                ctx,
                SCMP_ACT_ERRNO(EPERM),
                NIX_SYSCALL_FCHMODAT2,
                1,
                SCMP_A2(SCMP_CMP_MASKED_EQ, (scmp_datum_t) perm, (scmp_datum_t) perm))
            != 0)
            throw SysError("unable to add seccomp rule");
    }

    /* Prevent builders from using EAs or ACLs. Not all filesystems
       support these, and they're not allowed in the Nix store because
       they're not representable in the NAR serialisation. */
    if (seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(listxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(llistxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(flistxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(getxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(lgetxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(fgetxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(setxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(lsetxattr), 0) != 0
        || seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOTSUP), SCMP_SYS(fsetxattr), 0) != 0)
        throw SysError("unable to add seccomp rule");

    if (seccomp_attr_set(ctx, SCMP_FLTATR_CTL_NNP, localSettings.allowNewPrivileges ? 0 : 1) != 0)
        throw SysError("unable to set 'no new privileges' seccomp attribute");

    if (seccomp_load(ctx) != 0)
        throw SysError("unable to load seccomp BPF program");
#else
    throw Error(
        "seccomp is not supported on this platform; "
        "you can bypass this error by setting the option 'filter-syscalls' to false, but note that untrusted builds can then create setuid binaries!");
#endif
}

#if DO_LANDLOCK

/* We are using LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET on best-effort basis. There are no glibc wrappers for now. */

static int landlockCreateRuleset(const ::landlock_ruleset_attr * attr, std::size_t size, std::uint32_t flags)
{
    return ::syscall(__NR_landlock_create_ruleset, attr, size, flags);
}

static int landlockRestrictSelf(Descriptor rulesetFd, std::uint32_t flags)
{
    return ::syscall(__NR_landlock_restrict_self, rulesetFd, flags);
}

static int getLandlockAbiVersion()
{
    int abiVersion = landlockCreateRuleset(nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    return abiVersion;
}

static void setupLandlock()
{
    bool landlockSupportsScopeAbstractUnixSocket = []() {
        int abiVersion = getLandlockAbiVersion();
        if (abiVersion >= 6)
            /* All good, we can use LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET. See
               https://docs.kernel.org/userspace-api/landlock.html#abstract-unix-socket-abi-6 */
            return true;

        if (abiVersion == -1) {
            debug("landlock is not available");
            return false;
        }

        debug("landlock version %d does not support LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET", abiVersion);
        return false;
    }();

    /* Bail out early if landlock is not enabled or LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET wouldn't work.
       TODO: Consider adding more landlock rules for filesystem access as defense-in-depth on top. */
    if (!landlockSupportsScopeAbstractUnixSocket)
        return;

    ::landlock_ruleset_attr attr = {
        /* This prevents multiple FODs from communicating with each other
           via abstract sockets. Note that cooperating processes outside the
           sandbox can still connect to an abstract socket created by the FOD. To
           mitigate that issue entirely we'd still need network namespaces. */
        .scoped = LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET,
    };

    /* This better not fail - if the kernel reports a new enough ABI version we
       should treat any errors as fatal from now on. */
    AutoCloseFD rulesetFd = landlockCreateRuleset(&attr, sizeof(attr), 0);
    if (!rulesetFd)
        throw SysError("failed to create a landlock ruleset");

    if (landlockRestrictSelf(rulesetFd.get(), 0) == -1)
        throw SysError("failed to apply landlock");

    debug("applied landlock sandboxing");
}

#endif

static void doBind(
    const std::filesystem::path & source,
    Descriptor chrootRootDirFd,
    const std::filesystem::path & target,
    const std::filesystem::path & chrootRootDirPath,
    bool optional = false)
{
    /* `target` denotes a relative path inside the chroot directory. All operations happen
        relative to chrootRootDirFd. Bail out if the path is not what we expect. */
    if (target.empty() || target.is_absolute())
        throw Error("invalid path to bind mount in the chroot: %s", PathFmt(target));

    /* Sanity check against insane setups. This would never be passed in
       sandbox paths for dependencies, but the user might specify it in
       extra-sandbox-paths. */
    if (const auto filename = target.filename().native(); filename == "." || filename == "..")
        throw Error("sandbox path to bind mount in the chroot has an invalid filename: %s", PathFmt(target));

    debug("bind mounting %1% to %2%", PathFmt(source), PathFmt(chrootRootDirPath / target));

    /* A trailing slash means the destination must be a directory, which is fine for a
       bind mount but not when we are creating a name. Call this only after walking the
       parents, so a path escaping the chroot is still reported as such. */
    auto requireFilename = [&]() {
        if (!target.has_filename()) {
            assert(target.native().back() == '/'); /* i.e. a trailing slash, given the checks above. */
            throw Error(
                "sandbox path %s has a trailing slash, but its source %s is not a directory",
                PathFmt(chrootRootDirPath / target),
                PathFmt(source));
        }
        return OsFilename::fromPathAsserting(target.filename());
    };

    auto fallbackBindMount = [&](Descriptor sourceFd, Descriptor destFd) {
        auto selfProcSourcePath = std::filesystem::path("/proc/self/fd") / std::to_string(sourceFd);
        auto selfProcDestPath = std::filesystem::path("/proc/self/fd") / std::to_string(destFd);

        if (mount(selfProcSourcePath.c_str(), selfProcDestPath.c_str(), "", MS_BIND | MS_REC, 0) == -1)
            throw SysError(
                "bind mount from %1% (%3%) to %2% (%4%) failed",
                PathFmt(source),
                PathFmt(chrootRootDirPath / target),
                PathFmt(selfProcSourcePath),
                PathFmt(selfProcDestPath));
    };

    auto bindMount = [&](Descriptor sourceFd, Descriptor destFd) {
        static std::atomic_flag openTreeUnsupported{};
        if (openTreeUnsupported.test())
            return fallbackBindMount(sourceFd, destFd);

        AutoCloseFD treeFd =
            ::open_tree(sourceFd, "", OPEN_TREE_CLONE | AT_RECURSIVE | OPEN_TREE_CLOEXEC | AT_EMPTY_PATH);

        if (!treeFd) {
            if (errno != ENOSYS)
                throw SysError("opening bind mount source %1%", PathFmt(source));

            /* Cache and try the old fallback via procfs. */
            openTreeUnsupported.test_and_set();
            return fallbackBindMount(sourceFd, destFd);
        }

        if (::move_mount(treeFd.get(), "", destFd, "", MOVE_MOUNT_T_EMPTY_PATH | MOVE_MOUNT_F_EMPTY_PATH) == -1)
            throw SysError("bind mount from %1% to %2% failed", PathFmt(source), PathFmt(chrootRootDirPath / target));
    };

    /* TODO: Replace the sucky implementation of createDirs and use that instead. */
    auto createDirsAndOpen =
        [&](const std::filesystem::path & path) -> std::tuple<AutoCloseFD, Descriptor, bool /*isRoot*/> {
        Descriptor parentFd = chrootRootDirFd;
        AutoCloseFD maybeParentFdOwned;
        /* How many directories deep we are. */
        unsigned nestedDirCount = 0;

        for (const auto & p : path) {
            /* Trailing `/`, we don't care. It might matter for symlink resolution, so better skip it.
               Also skip `.` as a no-op. */
            if (p.native().empty() || p.native() == ".")
                continue;

            /* TODO: Add additional validation in config parsing in case the
               user specified a borked `extra-sandbox-paths`. Maybe we should just
               reject `..` components completely? */
            if (p.native() == "..") {
                if (nestedDirCount == 0)
                    throw Error("sandbox path %s escapes the chroot", PathFmt(path));
                --nestedDirCount;
            } else {
                ++nestedDirCount;
            }

            assert(!p.native().starts_with("/")); /* Already check that the path is relative, can't happen. */

            /* No symlinks shall be followed. */
            AutoCloseFD nextComponent = ::openat(parentFd, p.c_str(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (!nextComponent) {
                if (errno != ENOENT) /* We might have to create it if it doesn't exist. */
                    throw SysError("creating directory component %s in the sandbox path %s", PathFmt(p), PathFmt(path));

                /* Let the umask restrict the permissions. TODO: Do we want
                   this? We don't handle EEXIST here because that would mean
                   somebody is already racing us. Fail closed. */
                if (::mkdirat(parentFd, p.c_str(), 0777) == -1)
                    throw SysError("creating directory component %s in the sandbox path %s", PathFmt(p), PathFmt(path));

                /* Try again after creating the directory. Should succeed. */
                nextComponent = ::openat(parentFd, p.c_str(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                if (!nextComponent) /* Something is terribly wrong, bail out. */
                    throw SysError("creating directory component %s in the sandbox path %s", PathFmt(p), PathFmt(path));
            }

            /* Proceed to the next iteration. */
            maybeParentFdOwned = std::move(nextComponent);
            parentFd = maybeParentFdOwned.get();
        }

        return {std::move(maybeParentFdOwned), parentFd, nestedDirCount == 0};
    };

    AutoCloseFD sourceFd = ::open(source.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC);

    /* Skip non-existent files source paths if .optional is set. */
    if (!sourceFd) {
        if (optional && (errno == ENOENT || errno == ENOTDIR))
            return;
        else
            throw SysError("getting attributes of path %1%", PathFmt(source));
    }

    auto st = nix::fstat(sourceFd.get());

    if (S_ISDIR(st.st_mode)) {
        auto [maybeDirFdOwned, dirFd, isRoot] = createDirsAndOpen(target);
        /* We must always open a fresh directory - i.e. the path must not resolve to chrootRootDir itself. */
        if (isRoot || !maybeDirFdOwned)
            throw Error("sandbox path %s escapes the chroot", PathFmt(chrootRootDirPath / target));
        assert(maybeDirFdOwned.get() == dirFd); /* See the comment above. */
        bindMount(sourceFd.get(), dirFd);
    } else if (S_ISLNK(st.st_mode)) {
        /* Symlinks can't be bind-mounted, so copy the contents.
           The kernel implies AT_EMPTY_PATH for readlinkat
           since https://github.com/torvalds/linux/commit/65cfc6722361 (v2.6.39).
           See also: https://github.com/cyphar/libpathrs/issues/18 */
        auto symlinkTarget = readLinkAt(sourceFd.get(), CanonPath::root);
        auto [maybeParentFdOwned, parentFd, isRoot] = createDirsAndOpen(target.parent_path());
        auto filename = requireFilename();
        if (::symlinkat(symlinkTarget.data(), parentFd, filename.c_str()) == -1)
            throw SysError("creating symlink %s", PathFmt(chrootRootDirPath / target));
        /* Copy the write/access time from the source symlink. */
        const std::array<::timespec, 2> times = {st.st_atim, st.st_mtim};
        if (::utimensat(parentFd, filename.c_str(), times.data(), AT_SYMLINK_NOFOLLOW) == -1)
            throw SysError("changing write time of %s", PathFmt(chrootRootDirPath / target));
    } else {
        auto [maybeParentFdOwned, parentFd, isRoot] = createDirsAndOpen(target.parent_path());
        auto filename = requireFilename();
        /* Strictly speaking, O_NOFOLLOW is redundant because O_CREAT | O_EXCL would never follow links anyway. */
        AutoCloseFD destFd =
            ::openat(parentFd, filename.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0666);
        if (!destFd)
            throw SysError("creating regular file %s", PathFmt(chrootRootDirPath / target));
        bindMount(sourceFd.get(), destFd.get());
    }
}

static const std::filesystem::path procPath = "/proc";

void LinuxDerivationBuilder::enterChroot()
{
    using namespace linux;

    auto & localSettings = store->getLocalSettings();

    /* Set the NO_NEW_PRIVS before doing seccomp/landlock setup.
       landlock_restrict_self requires either NO_NEW_PRIVS or CAP_SYS_ADMIN.
       With user namespaces we do get CAP_SYS_ADMIN. */
    if (!localSettings.allowNewPrivileges)
        if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == -1)
            throw SysError("failed to set PR_SET_NO_NEW_PRIVS");

    setupSeccomp(localSettings);

#if DO_LANDLOCK
    try {
        setupLandlock();
    } catch (SysError & e) {
        if (e.errNo != EPERM)
            throw;
        /* If allowNewPrivileges is true and we don't have CAP_SYS_ADMIN
           this code path might be hit. */
        warn("setting up landlock: %s", e.message());
    }
#endif

    setPersonality({
        .system = drv.platform,
        /* For improved determinism. This assumes that we don't care about security benefits it provides,
           which might not be exactly true in case of FODs that download content the internet. */
        .disableASLR = true,
    });
}

static bool buildChildEntry = false;
static void (*loadPlugins)() = nullptr;

/**
 * Sent first to the build child server, which refuses to run if it differs:
 * it may be a helper from another build of Nix. Increment the number
 * whenever what spawnBuildChild() sends changes.
 */
static const std::string buildChildVersion = "nix-build-child 1 " PACKAGE_VERSION;

void buildChildMain(int argc, char ** argv, void (*initPlugins)())
{
    loadPlugins = initPlugins;
    if (argc > 0 && std::string_view(argv[0]) == "__build-child")
        LinuxDerivationBuilder::runBuildChild();
    buildChildEntry = true;
}

/**
 * The program to run as the build child: this one, if it calls
 * buildChildMain(), or else the helper built with the libnixstore this
 * process loaded, found next to it (in a build directory) or in its
 * libexecdir (when installed).
 */
static std::filesystem::path buildChildProgram()
{
    if (buildChildEntry)
        return "/proc/self/exe";
#ifdef NIX_LIBEXEC_FROM_LIBDIR
    Dl_info info;
    if (dladdr(reinterpret_cast<void *>(&buildChildMain), &info) && info.dli_fname) {
        auto dir = std::filesystem::absolute(info.dli_fname).parent_path();
        for (auto & helper : {dir / "nix-build-child", dir / NIX_LIBEXEC_FROM_LIBDIR / "nix-build-child"})
            if (pathExists(helper))
                return helper;
    }
#endif
    throw Error(
        "this program cannot build locally: it calls neither buildChildMain() nor nix_build_child_main(), and no nix-build-child was installed with its libnixstore");
}

static thread_local BuildChildServer * currentBuildChildServer = nullptr;

BuildChildServer::BuildChildServer()
    : previous(currentBuildChildServer)
{
    currentBuildChildServer = this;
}

BuildChildServer::~BuildChildServer()
{
    currentBuildChildServer = previous;
}

/**
 * Start the build child server, a fresh exec of Nix (see runBuildChild()),
 * and check that it is from the same build as this one.
 */
static void startBuildChildServer(BuildChildServer & server)
{
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == -1)
        throw SysError("creating socket pair");
    AutoCloseFD socket = sv[0], theirs = sv[1];
    /* Not our stdout, which may be a daemon client's connection. */
    AutoCloseFD devNull = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (!devNull)
        throw SysError("opening /dev/null");
    /* In its own session, out of reach of the terminal's signals. */
    SpawnOptions options{
        .program = buildChildProgram(),
        .lookupPath = false,
        .argv0 = "__build-child",
        .setSid = true,
        .restoreMounts = false,
    };
    Pid pid = spawnProgram(
        throughLoader(options),
        std::to_array<FdRedirection>({
            {.from = theirs.get(), .to = STDIN_FILENO},
            {.from = devNull.get(), .to = STDOUT_FILENO},
        }));
    theirs.close();

    char reply[256];
    ssize_t n = 0;
    /* A server that exited has closed its end: the send fails, or the receive gets nothing or a reset. */
    if (send(socket.get(), buildChildVersion.data(), buildChildVersion.size(), MSG_NOSIGNAL) != -1)
        while ((n = recv(socket.get(), reply, sizeof reply, 0)) == -1 && errno == EINTR)
            ;
    else if (errno != EPIPE && errno != ECONNRESET)
        throw SysError("sending to the build child server");
    if (n == -1 && errno != ECONNRESET)
        throw SysError("receiving from the build child server");
    if (n <= 0)
        throw Error(
            "the build child server %s exited before it replied with its version: %s",
            PathFmt(options.program),
            statusToString(pid.wait()));
    if (std::string_view(reply, n) != buildChildVersion)
        throw Error(
            "the build child server %s is from a different Nix build (%s) than this program (%s)",
            PathFmt(options.program),
            std::string_view(reply, n),
            buildChildVersion);
    server.pid = std::move(pid);
    server.socket = std::move(socket);
}

/**
 * Start a child of this process that runs Nix with `state` on stdin after
 * the settings, and `fds`. A fork of this multithreaded process could run
 * no Nix code, so the build child server forks it instead (see
 * BuildChildServer).
 */
static Pid spawnBuildChild(std::string_view state, std::vector<FdRedirection> fds)
{
    std::map<std::string, AbstractConfig::SettingInfo> settings;
    globalConfig.getSettings(settings);
    StringMap config;
    for (auto & [name, info] : settings)
        config.insert_or_assign(name, info.value);
    StringSink spec;
    writeStringMap(spec, config);
    spec << std::to_underlying(verbosity);
    spec.s.append(state);

    std::optional<BuildChildServer> own;
    if (!currentBuildChildServer)
        own.emplace();
    auto & server = *currentBuildChildServer;
    for (bool retry = true;; retry = false) {
        if (!server.pid)
            startBuildChildServer(server);
        /* The child's stdin, which gets the spec only once we hold the
           child's Pid. A child that a server started but did not report
           (it went away first) reads nothing: it sends back its pid, so
           that we reap it (it is our child, by CLONE_PARENT), and exits
           without building. */
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == -1)
            throw SysError("creating socket pair");
        AutoCloseFD input = sv[0], theirs = sv[1];
        std::vector<int> targets{STDIN_FILENO}, sources{theirs.get()};
        for (auto & fd : fds) {
            targets.push_back(fd.to);
            sources.push_back(fd.from);
        }
        pid_t pid;
        ssize_t n = 0;
        /* A server is asked again only once its reply was read: the next
           recv would take a reply left unread for its own. Any other way
           out of here ends it (these close and kill, and do not throw). */
        Finally retire([&] {
            if (n != sizeof pid) {
                Pid process = std::move(server.pid);
                AutoCloseFD socket = std::move(server.socket);
            }
        });
        try {
            unix::sendMessageWithFds(server.socket.get(), std::as_bytes(std::span(targets)), sources);
            theirs.close();
            auto onInterrupt = createInterruptCallback([&] { ::shutdown(server.socket.get(), SHUT_RDWR); });
            checkInterrupt();
            while ((n = recv(server.socket.get(), &pid, sizeof pid, 0)) == -1 && errno == EINTR)
                ;
            if (n == -1 && errno != ECONNRESET)
                throw SysError("receiving from the build child server");
        } catch (SysError & e) {
            /* Only a server that went away is tried again. */
            if (e.errNo != EPIPE && e.errNo != ECONNRESET)
                throw;
        }
        if (n == sizeof pid) {
            if (pid <= 0)
                throw SysError(-pid, "starting the build child");
            Pid child(pid);
            writeFull(input.get(), spec.s);
            return child;
        }
        /* It went away: reap it, and any child it started but did not
           report, and try once more with another. Once the server is gone,
           only such a child still has the other end of `input`. */
        server.socket.close();
        server.pid.kill();
        theirs.close();
        ::shutdown(input.get(), SHUT_WR);
        auto onInterrupt = createInterruptCallback([&] { ::shutdown(input.get(), SHUT_RDWR); });
        checkInterrupt();
        pid_t unreported;
        ssize_t r;
        while ((r = ::read(input.get(), &unreported, sizeof unreported)) == sizeof unreported
               || (r == -1 && errno == EINTR))
            if (r == sizeof unreported)
                Pid(unreported).wait();
        checkInterrupt();
        if (!retry)
            throw Error("the build child server exited before it started the build child");
    }
}

Pid LinuxDerivationBuilder::spawnBuildChild(std::string_view mode, std::vector<FdRedirection> fds)
{
    StringSink spec;
    spec << mode << store->storeDir << drv.name;
    derivation::write(spec, *store, drv);
    spec << drvOptions.requiredSystemFeatures << systemFeatures;
    writeChildState(spec);
#if NIX_WITH_AWS_AUTH
    Strings aws;
    if (auto creds = preResolveAwsCredentials()) {
        aws = {creds->accessKeyId, creds->secretAccessKey};
        if (creds->sessionToken)
            aws.push_back(*creds->sessionToken);
    }
    spec << aws;
#endif
    /* Opened here, before the child can enter a user namespace. */
    auto slave = openRawSlave();
    fds.insert(fds.begin(), {{.from = slave.get(), .to = STDOUT_FILENO}, {.from = slave.get(), .to = STDERR_FILENO}});
    return nix::spawnBuildChild(spec.s, std::move(fds));
}

void LinuxDerivationBuilder::startChild()
{
    pid = spawnBuildChild("unix");
}

namespace {

/**
 * The part of the store that a builder uses in the build child.
 */
struct ChildStore : BuildingStore
{
    using BuildingStore::BuildingStore;

    std::filesystem::path getRealStoreDir() const override
    {
        unreachable();
    }

    std::filesystem::path getBuildDir() const override
    {
        unreachable();
    }

    const LocalSettings & getLocalSettings() const override
    {
        return settings.getLocalSettings();
    }

    ref<Store> makeRecursiveNixStore(RestrictionContext &) override
    {
        unreachable();
    }
};

} // namespace

static void bindInSandbox(Source & spec);

void LinuxDerivationBuilder::runBuildChild()
{
    /* Serve the socket on stdin: first reply to the version with ours, and
       stop if it differs; then for each request, start a child with the
       fds it sent, as our parent's child (CLONE_PARENT), and reply with
       its pid, or minus an errno. This process has no threads, so the
       child may run any code. */
    try {
        char buf[256];
        auto n = ::read(STDIN_FILENO, buf, sizeof buf);
        if (n == -1)
            throw SysError("receiving the version");
        writeFull(STDIN_FILENO, buildChildVersion);
        if (std::string_view version(buf, n); version != buildChildVersion)
            throw Error(
                "the build child server %s is from a different Nix build (%s) than the program that started it (%s)",
                PathFmt(getSelfExe().value_or("/proc/self/exe")),
                buildChildVersion,
                version);
        initLibStore(false);
        while (true) {
            int targets[8];
            auto received = unix::receiveMessageWithFds(STDIN_FILENO, std::as_writable_bytes(std::span(targets)));
            pid_t pid = -EINVAL;
            if (received.bytesReceived == received.fds.size() * sizeof(int)) {
                std::vector<FdRedirection> fds;
                for (size_t i = 0; i < received.fds.size(); ++i)
                    fds.push_back({.from = received.fds[i].get(), .to = targets[i]});
                try {
                    pid = startProcess(
                        [&] {
                            auto moved = moveAboveTargets(fds);
                            for (auto & fd : fds)
                                if (dup2(fd.from, fd.to) == -1)
                                    _exit(1);
                            runBuildChildOnce();
                        },
                        {.cloneFlags = CLONE_PARENT});
                } catch (SysError & e) {
                    pid = -e.errNo;
                }
            }
            writeFull(STDIN_FILENO, {reinterpret_cast<char *>(&pid), sizeof pid});
        }
    } catch (EndOfFile &) {
        _exit(0);
    } catch (...) {
        handleChildException(false);
    }
    _exit(1);
}

void LinuxDerivationBuilder::runBuildChildOnce()
{
    bool bind = false;
    try {
        auto bytes = drainFD(STDIN_FILENO);
        /* Nix did not get our pid (see spawnBuildChild()): send it, so that
           Nix reaps us, and don't build, nor report anything on the build's
           stdout. */
        if (bytes.empty()) {
            pid_t self = getpid();
            if (::write(STDIN_FILENO, &self, sizeof self) == -1) {
            }
            _exit(1);
        }
        StringSource spec(bytes);
        auto config = readStringMap(spec);
        /* First the experimental features: a setting that needs one is
           ignored while it is not enabled. */
        if (auto xp = config.extract("experimental-features"))
            globalConfig.set(xp.key(), xp.mapped());
        for (auto & [name, value] : config)
            globalConfig.set(name, value);
        verbosity = (Verbosity) readNum<unsigned>(spec);
        auto mode = readString(spec);
        if ((bind = mode == "bind"))
            bindInSandbox(spec);

        /* A builder made from what the parent's builder sent. It is
           never destroyed, which would delete the build's directories. */
        auto storeDir = readString(spec);
        auto store = std::make_shared<ChildStore>(storeDir);
        BasicDerivation drv;
        auto name = readString(spec);
        derivation::read(spec, *store, drv, name);
        if (loadPlugins && drv.isBuiltin() && !get(RegisterBuiltinBuilder::builtinBuilders(), drv.builder.substr(8)))
            loadPlugins();
        DerivationOptions<StorePath> drvOptions;
        drvOptions.requiredSystemFeatures = readStrings<StringSet>(spec);
        BuildResult buildResult;
        StorePathSet inputPaths;
        BuildMode buildMode = bmNormal;
        DerivationBuilderParams params{
            .drvPath = StorePath::dummy,
            .buildResult = buildResult,
            .drv = drv,
            .drvOptions = drvOptions,
            .inputPaths = inputPaths,
            .buildMode = buildMode,
            .systemFeatures = readStrings<StringSet>(spec),
        };
        auto builder = mode == "chroot" ? new ChrootLinuxDerivationBuilder(store, nullptr, params)
                                        : new LinuxDerivationBuilder(store, nullptr, params);
        builder->readChildState(spec);
        RunChildArgs args;
#if NIX_WITH_AWS_AUTH
        if (auto aws = readStrings<Strings>(spec); !aws.empty())
            args.awsCredentials.emplace(
                aws.front(), *std::next(aws.begin()), aws.size() > 2 ? std::optional{aws.back()} : std::nullopt);
#endif
        if (auto chroot = dynamic_cast<ChrootLinuxDerivationBuilder *>(builder))
            chroot->startBuilder(std::move(args));
        builder->runChild(std::move(args));
    } catch (...) {
        handleChildException(!bind);
    }
    _exit(1);
}

uid_t ChrootLinuxDerivationBuilder::sandboxUid()
{
    return usingUserNamespace ? (!buildUser || buildUser->getUIDCount() == 1 ? 1000 : 0) : buildUser->getUID();
}

gid_t ChrootLinuxDerivationBuilder::sandboxGid()
{
    return usingUserNamespace ? (!buildUser || buildUser->getUIDCount() == 1 ? 100 : 0)
                              : ChrootDerivationBuilder::sandboxGid();
}

std::unique_ptr<UserLock> ChrootLinuxDerivationBuilder::getBuildUser()
{
    return acquireUserLock(
        settings.nixStateDir, store->getLocalSettings(), drvOptions.useUidRange(drv) ? 65536 : 1, true);
}

void ChrootLinuxDerivationBuilder::prepareUser()
{
    using namespace linux;

    if ((buildUser && buildUser->getUIDCount() != 1) || store->getLocalSettings().useCgroups) {
        experimentalFeatureSettings.require(Xp::Cgroups);

        /* If we're running from the daemon, then this will return the
           root cgroup of the service. Otherwise, it will return the
           current cgroup. */
        auto cgroupFS = getCgroupFS();
        if (!cgroupFS)
            throw Error("cannot determine the cgroups file system");
        auto rootCgroupPath = *cgroupFS / getRootCgroup().rel();
        if (!pathExists(rootCgroupPath))
            throw Error("expected cgroup directory %s", PathFmt(rootCgroupPath));

        auto owner = buildUser ? std::to_string(buildUser->getUID()) : std::to_string(getpid());
        cgroup = rootCgroupPath / fmt("nix-build@%s-%s", drvPath.hashPart(), owner);

        debug("using cgroup %s", PathFmt(*cgroup));

        /* When using a build user, record the cgroup we used for that
           user so that if we got interrupted previously, we can kill
           any left-over cgroup first. */
        if (buildUser) {
            auto cgroupsDir = std::filesystem::path{settings.nixStateDir} / "cgroups";
            createDirs(cgroupsDir);

            auto cgroupFile = cgroupsDir / std::to_string(buildUser->getUID());

            if (pathExists(cgroupFile)) {
                auto prevCgroup = readFile(cgroupFile);
                destroyCgroup(prevCgroup);
            }

            writeFile(cgroupFile, cgroup->native());
        }
    }

    // Kill any processes left in the cgroup or build user.
    UnixDerivationBuilderImpl::prepareUser();
}

void ChrootLinuxDerivationBuilder::prepareSandbox()
{
    ChrootDerivationBuilder::prepareSandbox();

    if (cgroup) {
        if (mkdir(cgroup->c_str(), 0755) != 0)
            throw SysError("creating cgroup %s", PathFmt(*cgroup));
        chownToBuilder(*cgroup);
        chownToBuilder(*cgroup / "cgroup.procs");
        chownToBuilder(*cgroup / "cgroup.threads");
        // chownToBuilder(*cgroup / "cgroup.subtree_control");
    }
}

void ChrootLinuxDerivationBuilder::startChild()
{
    /* Set up private namespaces for the build:

        - The PID namespace causes the build to start as PID 1.
          Processes outside of the chroot are not visible to those
          on the inside, but processes inside the chroot are
          visible from the outside (though with different PIDs).

        - The private mount namespace ensures that all the bind
          mounts we do will only show up in this process and its
          children, and will disappear automatically when we're
          done.

        - The private network namespace ensures that the builder
          cannot talk to the outside world (or vice versa).  It
          only has a private loopback interface. (Fixed-output
          derivations are not run in a private network namespace
          to allow functions like fetchurl to work.)

        - The IPC namespace prevents the builder from communicating
          with outside processes using SysV IPC mechanisms (shared
          memory, message queues, semaphores).  It also ensures
          that all IPC objects are destroyed when the builder
          exits.

        - The UTS namespace ensures that builders see a hostname of
          localhost rather than the actual hostname.

       We use a helper process, a fresh exec of Nix, to do the clone()
       to work around clone() being broken in multi-threaded programs
       due to at-fork handlers not being run. Note that we use
       CLONE_PARENT to ensure that the real builder is parented to
       us.
    */

    userNamespaceSync.create();

    usingUserNamespace = userNamespacesSupported();

    Pipe sendPid;
    sendPid.create();

    Pid helper = spawnBuildChild(
        "chroot", {{.from = userNamespaceSync.readSide.get(), .to = 3}, {.from = sendPid.writeSide.get(), .to = 4}});

    sendPid.writeSide.close();

    /* A helper that failed sent its error on the builder's output; the
       caller finds it there with `processSetupOutput`. */
    if (!statusOk(helper.wait()))
        return;

    userNamespaceSync.readSide = -1;

    /* Make sure that we write *something* to the child in case of
       an exception. Note that merely closing
       `userNamespaceSync.writeSide` doesn't work in
       multi-threaded Nix, since several child processes may have
       inherited `writeSide` (and O_CLOEXEC doesn't help because
       the children may not do an execve). */
    bool userNamespaceSyncDone = false;
    Finally cleanup([&]() {
        try {
            if (!userNamespaceSyncDone)
                writeFull(userNamespaceSync.writeSide.get(), "0\n");
        } catch (...) {
        }
        userNamespaceSync.writeSide = -1;
    });

    FdSource sendPidSource(sendPid.readSide.get());
    auto ss = tokenizeString<std::vector<std::string>>(sendPidSource.readLine());
    assert(ss.size() == 1);
    pid = string2Int<pid_t>(ss[0]).value();
    auto thisProcPath = procPath / std::to_string(static_cast<pid_t>(pid));

    if (usingUserNamespace) {
        /* Set the UID/GID mapping of the builder's user namespace
           such that the sandbox user maps to the build user, or to
           the calling user (if build users are disabled). */
        uid_t hostUid = buildUser ? buildUser->getUID() : getuid();
        uid_t hostGid = buildUser ? buildUser->getGID() : getgid();
        uid_t nrIds = buildUser ? buildUser->getUIDCount() : 1;

        writeFile(thisProcPath / "uid_map", fmt("%d %d %d", sandboxUid(), hostUid, nrIds));

        if (!buildUser || buildUser->getUIDCount() == 1)
            writeFile(thisProcPath / "setgroups", "deny");

        writeFile(thisProcPath / "gid_map", fmt("%d %d %d", sandboxGid(), hostGid, nrIds));
    } else {
        debug("note: not using a user namespace");
        if (!buildUser)
            throw Error(
                "cannot perform a sandboxed build because user namespaces are not enabled; check /proc/sys/user/max_user_namespaces");
    }

    /* Now that we know the sandbox uid/gid, we can write
       /etc/passwd and /etc/group. */
    writeFile(
        chrootRootDir / "etc" / "passwd",
        fmt("root:x:0:0:Nix build user:%3%:/noshell\n"
            "nixbld:x:%1%:%2%:Nix build user:%3%:/noshell\n"
            "nobody:x:65534:65534:Nobody:/:/noshell\n",
            sandboxUid(),
            sandboxGid(),
            store->getLocalSettings().sandboxBuildDir.get().native()));

    writeFile(
        chrootRootDir / "etc" / "group",
        fmt("root:x:0:\n"
            "nixbld:!:%1%:\n"
            "nogroup:x:65534:\n",
            sandboxGid()));

    /* Save the mount- and user namespace of the child. We have to do this
     * *before* the child does a chroot. */
    auto sandboxPath = thisProcPath / "ns";
    sandboxMountNamespace = open((sandboxPath / "mnt").c_str(), O_RDONLY | O_CLOEXEC);
    if (sandboxMountNamespace.get() == -1)
        throw SysError("getting sandbox mount namespace");

    if (usingUserNamespace) {
        sandboxUserNamespace = open((sandboxPath / "user").c_str(), O_RDONLY | O_CLOEXEC);
        if (sandboxUserNamespace.get() == -1)
            throw SysError("getting sandbox user namespace");
    }

    /* Move the child into its own cgroup. */
    if (cgroup)
        writeFile(*cgroup / "cgroup.procs", fmt("%d", (pid_t) pid));

    /* Signal the builder that we've updated its user namespace. */
    writeFull(userNamespaceSync.writeSide.get(), "1\n");
    userNamespaceSyncDone = true;
}

void ChrootLinuxDerivationBuilder::startBuilder(RunChildArgs args)
{
    userNamespaceSync.readSide = 3;

    /* Drop additional groups here because we can't do it
       after we've created the new user namespace. */
    if (setgroups(0, 0) == -1) {
        if (errno != EPERM)
            throw SysError("setgroups failed");
        if (store->getLocalSettings().requireDropSupplementaryGroups)
            throw Error(
                "setgroups failed. Set the require-drop-supplementary-groups option to false to skip this step.");
    }

    ProcessOptions options;
    options.cloneFlags = CLONE_NEWPID | CLONE_NEWNS | CLONE_NEWIPC | CLONE_NEWUTS | CLONE_PARENT | SIGCHLD;
    if (derivationType.isSandboxed())
        options.cloneFlags |= CLONE_NEWNET;
    if (usingUserNamespace)
        options.cloneFlags |= CLONE_NEWUSER;

    pid_t child = startProcess([this, args = std::move(args)]() { runChild(std::move(args)); }, options);

    writeFull(4, fmt("%d\n", child));
    _exit(0);
}

void ChrootLinuxDerivationBuilder::writeChildState(Sink & sink)
{
    UnixDerivationBuilderImpl::writeChildState(sink);
    sink << chrootRootDir.native() << pathsInChroot.size();
    for (auto & [target, path] : pathsInChroot)
        sink << target.native() << path.source.native() << path.optional;
    sink << usingUserNamespace << (cgroup ? cgroup->native() : "");
}

void ChrootLinuxDerivationBuilder::readChildState(Source & source)
{
    UnixDerivationBuilderImpl::readChildState(source);
    chrootRootDir = readString(source);
    for (auto n = readNum<size_t>(source); n--;) {
        std::filesystem::path target = readString(source), path = readString(source);
        pathsInChroot.insert_or_assign(target, ChrootPath{.source = path, .optional = readNum<bool>(source)});
    }
    usingUserNamespace = readNum<bool>(source);
    if (auto path = readString(source); !path.empty())
        cgroup = path;
}

void ChrootLinuxDerivationBuilder::enterChroot()
{
    userNamespaceSync.writeSide = -1;

    if (readLine(userNamespaceSync.readSide.get()) != "1")
        throw Error("user namespace initialisation failed");

    userNamespaceSync.readSide = -1;

    if (derivationType.isSandboxed()) {

        /* Initialise the loopback interface. */
        AutoCloseFD fd(socket(PF_INET, SOCK_DGRAM, IPPROTO_IP));
        if (!fd)
            throw SysError("cannot open IP socket");

        using namespace std::string_view_literals;
        struct ifreq ifr = {};
        std::ranges::copy("lo"sv, ifr.ifr_name);
        ifr.ifr_flags = IFF_UP | IFF_LOOPBACK | IFF_RUNNING;
        if (ioctl(fd.get(), SIOCSIFFLAGS, &ifr) == -1)
            throw SysError("cannot set loopback interface flags");
    }

    /* Set the hostname etc. to fixed values. */
    char hostname[] = "localhost";
    if (sethostname(hostname, sizeof(hostname)) == -1)
        throw SysError("cannot set host name");
    char domainname[] = "(none)"; // kernel default
    if (setdomainname(domainname, sizeof(domainname)) == -1)
        throw SysError("cannot set domain name");

    /* Make all filesystems private.  This is necessary
       because subtrees may have been mounted as "shared"
       (MS_SHARED).  (Systemd does this, for instance.)  Even
       though we have a private mount namespace, mounting
       filesystems on top of a shared subtree still propagates
       outside of the namespace.  Making a subtree private is
       local to the namespace, though, so setting MS_PRIVATE
       does not affect the outside world. */
    if (mount(0, "/", 0, MS_PRIVATE | MS_REC, 0) == -1)
        throw SysError("unable to make '/' private");

    /* Bind-mount chroot directory to itself, to treat it as a
       different filesystem from /, as needed for pivot_root. */
    if (mount(chrootRootDir.c_str(), chrootRootDir.c_str(), 0, MS_BIND, 0) == -1)
        throw SysError("unable to bind mount %1%", PathFmt(chrootRootDir));

    /* Bind-mount the sandbox's Nix store onto itself so that
       we can mark it as a "shared" subtree, allowing bind
       mounts made in *this* mount namespace to be propagated
       into the child namespace created by the
       unshare(CLONE_NEWNS) call below.

       Marking chrootRootDir as MS_SHARED causes pivot_root()
       to fail with EINVAL. Don't know why. */
    std::filesystem::path chrootStoreDir = chrootRootDir / std::filesystem::path(store->storeDir).relative_path();

    if (mount(chrootStoreDir.c_str(), chrootStoreDir.c_str(), 0, MS_BIND, 0) == -1)
        throw SysError("unable to bind mount the Nix store at %1%", PathFmt(chrootStoreDir));

    if (mount(0, chrootStoreDir.c_str(), 0, MS_SHARED, 0) == -1)
        throw SysError("unable to make %s shared", PathFmt(chrootStoreDir));

    /* Set up a nearly empty /dev, unless the user asked to
       bind-mount the host /dev. */
    Strings ss;
    if (pathsInChroot.find("/dev") == pathsInChroot.end()) {
        createDirs(chrootRootDir / "dev" / "shm");
        createDirs(chrootRootDir / "dev" / "pts");
        ss.push_back("/dev/full");
        if (systemFeatures.count("kvm")) {
            if (pathExists("/dev/kvm")) {
                ss.push_back("/dev/kvm");
            } else {
                warn(
                    "KVM is enabled in system-features but /dev/kvm is not available. "
                    "QEMU builds may fall back to slow emulation. "
                    "Consider removing 'kvm' from system-features in nix.conf if KVM is not supported on this system.");
            }
        }
        ss.push_back("/dev/null");
        ss.push_back("/dev/random");
        ss.push_back("/dev/tty");
        ss.push_back("/dev/urandom");
        ss.push_back("/dev/zero");
        createSymlink("/proc/self/fd", chrootRootDir / "dev" / "fd");
        createSymlink("/proc/self/fd/0", chrootRootDir / "dev" / "stdin");
        createSymlink("/proc/self/fd/1", chrootRootDir / "dev" / "stdout");
        createSymlink("/proc/self/fd/2", chrootRootDir / "dev" / "stderr");
    }

    /* Fixed-output derivations typically need to access the
       network, so give them access to /etc/resolv.conf and so
       on. */
    if (!derivationType.isSandboxed()) {
        // Only use nss functions to resolve hosts and
        // services. Don’t use it for anything else that may
        // be configured for this system. This limits the
        // potential impurities introduced in fixed-outputs.
        writeFile(chrootRootDir / "etc" / "nsswitch.conf", "hosts: files dns\nservices: files\n");

        /* N.B. it is realistic that these paths might not exist. It
           happens when testing Nix building fixed-output derivations
           within a pure derivation. */
        for (auto & path : {"/etc/resolv.conf", "/etc/services", "/etc/hosts"})
            if (pathExists(path))
                ss.push_back(path);

        if (auto & caFile = fileTransferSettings.caFile.get()) {
            if (pathExists(*caFile))
                pathsInChroot.try_emplace(
                    "/etc/ssl/certs/ca-certificates.crt", canonPath(caFile->native(), true), true);
        }
    }

    for (auto & i : ss) {
        // For backwards-compatibility, resolve all the symlinks in the
        // chroot paths.
        auto canonicalPath = canonPath(i, true);
        pathsInChroot.emplace(i, canonicalPath);
    }

    /* We really do have to reopen the dirfd in the child, otherwise move_mount dies with EINVAL. */
    auto chrootRootDirFd = valueOr(
        openDirectory(chrootRootDir, FinalSymlink::DontFollow),
        NIX_THROW_NATIVE_SYS_ERROR_HANDLER("opening directory %s", PathFmt(chrootRootDir)));

    /* Bind-mount all the directories from the "host"
       filesystem that we want in the chroot
       environment. */
    for (auto & i : pathsInChroot) {
        if (i.second.source == "/proc")
            continue; // backwards compatibility
#if HAVE_EMBEDDED_SANDBOX_SHELL
        if (i.second.source == "__embedded_sandbox_shell__") {
            static constexpr unsigned char sh[] = {
#  embed EMBEDDED_SANDBOX_SHELL_PATH
            };
            auto dst = chrootRootDir / i.first.relative_path();
            createDirs(dst.parent_path());
            writeFile(dst, std::string_view((const char *) sh, sizeof(sh)));
            chmod(dst, 0555);
        } else
#endif
        {
            doBind(i.second.source, chrootRootDirFd.get(), i.first.relative_path(), chrootRootDir, i.second.optional);
        }
    }

    /* Bind a new instance of procfs on /proc. */
    createDirs(chrootRootDir / "proc");
    if (mount("none", (chrootRootDir / "proc").c_str(), "proc", 0, 0) == -1)
        throw SysError("mounting /proc");

    /* Mount sysfs on /sys. */
    if (buildUser && buildUser->getUIDCount() != 1) {
        createDirs(chrootRootDir / "sys");
        if (mount("none", (chrootRootDir / "sys").c_str(), "sysfs", 0, 0) == -1)
            throw SysError("mounting /sys");
    }

    /* Mount a new tmpfs on /dev/shm to ensure that whatever
       the builder puts in /dev/shm is cleaned up automatically. */
    if (pathExists("/dev/shm")
        && mount(
               "none",
               (chrootRootDir / "dev" / "shm").c_str(),
               "tmpfs",
               0,
               fmt("size=%s", store->getLocalSettings().sandboxShmSize).c_str())
               == -1)
        throw SysError("mounting /dev/shm");

    /* Mount a new devpts on /dev/pts.  Note that this
       requires the kernel to be compiled with
       CONFIG_DEVPTS_MULTIPLE_INSTANCES=y (which is the case
       if /dev/ptx/ptmx exists). */
    if (pathExists("/dev/pts/ptmx") && !pathExists(chrootRootDir / "dev" / "ptmx")
        && !pathsInChroot.count("/dev/pts")) {
        if (mount("none", (chrootRootDir / "dev" / "pts").c_str(), "devpts", 0, "newinstance,mode=0620") == 0) {
            createSymlink("/dev/pts/ptmx", chrootRootDir / "dev" / "ptmx");

            /* Make sure /dev/pts/ptmx is world-writable.  With some
                Linux versions, it is created with permissions 0.  */
            chmod(chrootRootDir / "dev" / "pts" / "ptmx", 0666);
        } else {
            if (errno != EINVAL)
                throw SysError("mounting /dev/pts");
            doBind("/dev/pts", chrootRootDirFd.get(), "dev/pts", chrootRootDir);
            doBind("/dev/ptmx", chrootRootDirFd.get(), "dev/ptmx", chrootRootDir);
        }
    }

    /* Make /etc unwritable */
    if (!drvOptions.useUidRange(drv))
        chmod(chrootRootDir / "etc", 0555);

    /* Unshare this mount namespace. This is necessary because
       pivot_root() below changes the root of the mount
       namespace. This means that the call to setns() in
       addDependency() would hide the host's filesystem,
       making it impossible to bind-mount paths from the host
       Nix store into the sandbox. Therefore, we save the
       pre-pivot_root namespace in
       sandboxMountNamespace. Since we made /nix/store a
       shared subtree above, this allows addDependency() to
       make paths appear in the sandbox. */
    if (unshare(CLONE_NEWNS) == -1)
        throw SysError("unsharing mount namespace");

    /* Unshare the cgroup namespace. This means
       /proc/self/cgroup will show the child's cgroup as '/'
       rather than whatever it is in the parent. */
    if (cgroup && unshare(CLONE_NEWCGROUP) == -1)
        throw SysError("unsharing cgroup namespace");

    /* Do the chroot(). */
    if (chdir(chrootRootDir.c_str()) == -1)
        throw SysError("cannot change directory to %1%", PathFmt(chrootRootDir));

    if (mkdir("real-root", 0500) == -1)
        throw SysError("cannot create real-root directory");

    if (pivot_root(".", "real-root") == -1)
        throw SysError("cannot pivot old root directory onto %1%", PathFmt(chrootRootDir / "real-root"));

    if (chroot(".") == -1)
        throw SysError("cannot change root directory to %1%", PathFmt(chrootRootDir));

    if (umount2("real-root", MNT_DETACH) == -1)
        throw SysError("cannot unmount real root filesystem");

    if (rmdir("real-root") == -1)
        throw SysError("cannot remove real-root directory");

    LinuxDerivationBuilder::enterChroot();
}

void ChrootLinuxDerivationBuilder::setUser()
{
    preserveDeathSignal([this]() {
        /* Switch to the sandbox uid/gid in the user namespace,
           which corresponds to the build user or calling user in
           the parent namespace. */
        if (setgid(sandboxGid()) == -1)
            throw SysError("setgid failed");
        if (setuid(sandboxUid()) == -1)
            throw SysError("setuid failed");
    });
}

BuilderExit ChrootLinuxDerivationBuilder::unprepareBuild()
{
    sandboxMountNamespace = -1;
    sandboxUserNamespace = -1;

    return UnixDerivationBuilderImpl::unprepareBuild();
}

void ChrootLinuxDerivationBuilder::killSandbox(bool getStats)
{
    using namespace linux;

    if (cgroup) {
        auto stats = destroyCgroup(*cgroup);
        if (getStats) {
            buildResult.cpuUser = stats.cpuUser;
            buildResult.cpuSystem = stats.cpuSystem;
        }
        return;
    }

    UnixDerivationBuilderImpl::killSandbox(getStats);
}

void ChrootLinuxDerivationBuilder::addDependencyImpl(const StorePath & path)
{
    /* The build's own outputs are not put into its sandbox: the builder writes them there itself. */
    if (std::ranges::any_of(scratchOutputs, [&](auto & output) { return output.second == path; }))
        return;

    auto [source, targetRelPath] = ChrootDerivationBuilder::addDependencyPrep(path);
    assert(targetRelPath.is_relative()); /* The path is relative to the chroot. */

    /* Bind-mount the path into the sandbox. This requires
       entering its mount namespace, which is not possible
       in multithreaded programs. So we do this in a
       build child (see bindInSandbox()). */
    StringSink spec;
    spec << "bind" << usingUserNamespace << chrootRootDir.native() << source.native() << targetRelPath.native();
    std::vector<FdRedirection> fds{{.from = sandboxMountNamespace.get(), .to = 3}};
    if (usingUserNamespace)
        fds.push_back({.from = sandboxUserNamespace.get(), .to = 4});
    Pid child = nix::spawnBuildChild(spec.s, std::move(fds));

    int status = child.wait();
    if (!statusOk(status))
        throw Error("could not add path '%s' to sandbox: %s", store->printStorePath(path), statusToString(status));
}

/**
 * In the build child: bind-mount a path into the sandbox whose mount and
 * user namespaces are fds 3 and 4.
 */
static void bindInSandbox(Source & spec)
{
    auto usingUserNamespace = readNum<bool>(spec);
    std::filesystem::path chrootRootDir = readString(spec), source = readString(spec), target = readString(spec);

    if (usingUserNamespace && (setns(4, CLONE_NEWUSER) == -1))
        throw SysError("entering sandbox user namespace");

    if (setns(3, CLONE_NEWNS) == -1)
        throw SysError("entering sandbox mount namespace");

    /* We really do have to reopen the dirfd in the child, otherwise move_mount dies with EINVAL. */
    auto chrootRootDirFd = valueOr(
        openDirectory(chrootRootDir, FinalSymlink::DontFollow),
        NIX_THROW_NATIVE_SYS_ERROR_HANDLER("opening directory %s", PathFmt(chrootRootDir)));
    doBind(source, chrootRootDirFd.get(), target, chrootRootDir);

    _exit(0);
}

} // namespace nix
