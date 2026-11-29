#include "nix/store/build/derivation-building-goal.hh"
#include "nix/store/build/derivation-env-desugar.hh"
#include "nix/store/restricted-store.hh"
#include "nix/store/daemon.hh"
#include "nix/util/system-error.hh"
#ifndef _WIN32 // TODO enable build hook on Windows
#  include "nix/store/build/hook-instance.hh"
#  include "nix/store/build/derivation-builder.hh"
#endif
#include "nix/util/finally.hh"
#include "nix/util/fun.hh"
#include "nix/util/processes.hh"
#include "nix/util/environment-variables.hh"
#include "nix/util/config-global.hh"
#include "nix/store/build/worker.hh"
#include "nix/util/util.hh"
#include "nix/util/compression.hh"
#include "nix/store/common-protocol.hh"
#include "nix/store/common-protocol-impl.hh"
#include "nix/store/local-store.hh" // TODO remove, along with remaining downcasts
#include "nix/store/outputs-query.hh"
#include "nix/store/globals.hh"

#include <chrono>
#include <algorithm>
#include <array>

#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#ifndef _WIN32
#  include <sys/wait.h>
#endif

#include <nlohmann/json.hpp>

#include "nix/util/strings.hh"

namespace nix {

DerivationBuildingGoal::DerivationBuildingGoal(
    const StorePath & drvPath, ref<const BasicDerivation> drv, Worker & worker, BuildMode buildMode)
    : Goal(worker, init())
    , drvPath(drvPath)
    , drv{std::move(drv)}
    , buildMode(buildMode)
{
    name = fmt("building derivation '%s'", worker.store.printStorePath(drvPath));
    trace("created");

    /* Prevent the .chroot directory from being
       garbage-collected. (See isActiveTempFile() in gc.cc.) */
    worker.store.addTempRoot(this->drvPath);
}

DerivationBuildingGoal::~DerivationBuildingGoal() = default;

struct DerivationBuildingGoal::AcceptedHook
{
#ifndef _WIN32 // TODO enable build hook on Windows
    std::unique_ptr<HookInstance> hook;
#endif
    std::string machineName;
    /** What we have read from the hook and not used yet. */
    std::string unread;
};

std::string DerivationBuildingGoal::key()
{
    return "dd$" + std::string(drvPath.name()) + "$" + worker.store.printStorePath(drvPath);
}

template<typename InputsType>
std::string
showKnownOutputs(const StoreDirConfig & store, const derivation::Derivation<InputsType, derivation::Output> & drv)
{
    std::string msg;
    StorePathSet expectedOutputPaths;
    for (auto & i : outputsAndOptPaths(drv, store))
        if (i.second.second)
            expectedOutputPaths.insert(*i.second.second);
    if (!expectedOutputPaths.empty()) {
        msg += "\nOutput paths:";
        for (auto & p : expectedOutputPaths)
            msg += fmt("\n  %s", Magenta(store.printStorePath(p)));
    }
    return msg;
}

template std::string showKnownOutputs(const StoreDirConfig & store, const Derivation & drv);
template std::string showKnownOutputs(const StoreDirConfig & store, const BasicDerivation & drv);

namespace {

struct LogSink : Sink
{
    Activity & act;
    std::string currentLine;

    LogSink(Activity & act)
        : act(act)
    {
    }

    void operator()(std::string_view data) override
    {
        for (auto c : data) {
            if (c == '\n') {
                flushLine();
            } else {
                currentLine += c;
            }
        }
    }

    void flushLine()
    {
        act.result(resPostBuildLogLine, currentLine);
        currentLine.clear();
    }

    ~LogSink()
    {
        if (currentLine != "") {
            currentLine += '\n';
            flushLine();
        }
    }
};

} // namespace

struct PostBuildHookState
{
    const std::string hook;
    Activity act;
    std::unique_ptr<LogSink> sink;
    std::unique_ptr<Pipe> out;
    Pid pid;

    PostBuildHookState(Logger & logger, const std::string hook, const std::string drvPath)
        : hook(hook)
        , act(logger,
              lvlTalkative,
              actPostBuildHook,
              fmt("running post-build-hook '%s'", hook),
              std::to_array<Logger::Field>({drvPath}))
        , out(std::make_unique<Pipe>())
    {
        out->create();
        sink = std::make_unique<LogSink>(act);
    }

    void complete()
    {
        if (int ret = pid.wait()) {
            throw Error("program \"%s\" %s", hook, statusToString(ret));
        }
    }
};

static std::unique_ptr<PostBuildHookState> runPostBuildHook(
    const WorkerSettings & workerSettings,
    const StoreDirConfig & store,
    Logger & logger,
    const StorePath & drvPath,
    const StorePathSet & outputPaths)
{
    auto state =
        std::make_unique<PostBuildHookState>(logger, workerSettings.postBuildHook.get(), store.printStorePath(drvPath));

    auto hook = workerSettings.postBuildHook.get();

    OsStringMap hookEnvironment = getEnvOs();

    hookEnvironment[OS_STR("DRV_PATH")] = string_to_os_string(store.printStorePath(drvPath));
    hookEnvironment[OS_STR("OUT_PATHS")] =
        string_to_os_string(chomp(concatStringsSep(" ", store.printStorePathSet(outputPaths))));
    hookEnvironment[OS_STR("NIX_CONFIG")] = string_to_os_string(globalConfig.toKeyValue());

    AutoCloseFD nullFD = openNullFD();
#ifdef _WIN32
    windows::setHandleInheritability(nullFD.get(), true);
#endif

    state->pid = spawnProgram(
        {
            .program = std::filesystem::path(hook),
            .lookupPath = true,
            .environment = hookEnvironment,
        },
        std::to_array<FdRedirection>({
            {.from = nullFD.get(), .to = FdRedirection::stdInput},
            {.from = state->out->writeSide.get(), .to = FdRedirection::stdOut},
            {.from = FdRedirection::stdOut, .to = FdRedirection::stdError},
        }));

    state->out->writeSide.close();

    return state;
}

Goal::Co<Goal::ExitCode> DerivationBuildingGoal::init()
{
    auto result = co_await tryToBuild();

    mcRunningBuilds.reset();

    auto exitCode = std::visit(
        overloaded{
            [&](const BuildResult::Success & success) {
                if (success.status == BuildResult::Success::Built)
                    worker.doneBuilds++;
                return ecSuccess;
            },
            [&](const BuildResult::Failure & failure) {
                worker.exitStatusFlags.updateFromStatus(failure.status);
                if (failure.status != BuildResult::Failure::DependencyFailed)
                    worker.failedBuilds++;
                return ecFailed;
            },
        },
        result);

    buildResult.inner = std::move(result);
    worker.updateProgress();
    co_return exitCode;
}

/**
 * RAII wrapper for build log file.
 * Constructor opens the log file, destructor closes it.
 */
struct LogFile
{
    AutoCloseFD fd;
    std::shared_ptr<BufferedSink> fileSink, sink;

    LogFile(Store & store, const StorePath & drvPath, const LogFileSettings & logSettings);
    ~LogFile();
};

struct LocalBuildRejection
{
    bool maxJobsZero = false;

    struct NoLocalStore
    {};

    /**
     * We have a local store, but we don't have an external derivation builder (which is fine), if we did, it'd be
     * fine because we would not care about platforms and features then. Since we don't, we either have the wrong
     * platform, or we are missing some system features.
     */
    struct WrongLocalStore
    {
        template<typename T>
        struct Pair
        {
            T derivation;
            T localStore;
        };

        std::optional<Pair<std::string>> badPlatform;
        std::optional<Pair<StringSet>> missingFeatures;
    };

    std::variant<NoLocalStore, WrongLocalStore> rejection;
};

static BuildError reject(const LocalBuildRejection & rejection, std::string_view thingCannotBuild)
{
    if (std::get_if<LocalBuildRejection::NoLocalStore>(&rejection.rejection))
        return BuildError(
            BuildResult::Failure::InputRejected,
            "Unable to build with a primary store that isn't a local store; "
            "either pass a different '--store' or enable remote builds.\n\n"
            "For more information check 'man nix.conf' and search for '/machines'.");

    auto & wrongStore = std::get<LocalBuildRejection::WrongLocalStore>(rejection.rejection);

    std::string msg = fmt("Cannot build '%s'.", Magenta(thingCannotBuild));

    if (rejection.maxJobsZero)
        msg += "\nReason: " ANSI_RED "local builds are disabled" ANSI_NORMAL
               " (max-jobs = 0)"
               "\nHint: set 'max-jobs' to a non-zero value to enable local builds, "
               "or configure remote builders via 'builders'";

    if (wrongStore.badPlatform)
        msg +=
            fmt("\nReason: " ANSI_RED "platform mismatch" ANSI_NORMAL
                "\nRequired system: '%s'"
                "\nCurrent system: '%s'",
                Magenta(wrongStore.badPlatform->derivation),
                Magenta(wrongStore.badPlatform->localStore));

    if (wrongStore.missingFeatures)
        msg +=
            fmt("\nReason: " ANSI_RED "missing system features" ANSI_NORMAL
                "\nRequired features: {%s}"
                "\nAvailable features: {%s}",
                concatStringsSep(", ", wrongStore.missingFeatures->derivation),
                concatStringsSep<StringSet>(", ", wrongStore.missingFeatures->localStore));

    if (wrongStore.badPlatform || wrongStore.missingFeatures) {
        // since aarch64-darwin has Rosetta 2, this user can actually run x86_64-darwin on their
        // hardware - we should tell them to run the command to install Rosetta
        if (wrongStore.badPlatform && wrongStore.badPlatform->derivation == "x86_64-darwin"
            && wrongStore.badPlatform->localStore == "aarch64-darwin")
            msg +=
                fmt("\nNote: run `%s` to run programs for x86_64-darwin",
                    Magenta("/usr/sbin/softwareupdate --install-rosetta && launchctl stop org.nixos.nix-daemon"));
    }

    return BuildError(BuildResult::Failure::InputRejected, std::move(msg));
}

Goal::Co<void> DerivationBuildingGoal::realiseInputs()
{
    Goals waitees;

    /* Copy the input sources from the eval store to the build
       store.

       Note that some inputs might not be in the eval store because they
       are (resolved) derivation outputs in a resolved derivation. */
    if (&worker.evalStore != &worker.store) {
        RealisedPath::Set inputSrcs;
        for (auto & i : drv->inputs)
            if (worker.evalStore.isValidPath(i))
                inputSrcs.insert(i);
        copyClosure(worker.evalStore, worker.store, inputSrcs);
    }

    for (auto & i : drv->inputs) {
        if (worker.store.isValidPath(i))
            continue;
        if (!worker.settings.useSubstitutes)
            throw Error(
                "dependency '%s' of '%s' does not exist, and substitution is disabled",
                worker.store.printStorePath(i),
                worker.store.printStorePath(drvPath));
        waitees.insert(upcast_goal(worker.makePathSubstitutionGoal(i)));
    }

    co_await await(std::move(waitees));

    trace("all inputs realised");
}

/* At least one of the output paths could not be
   produced using a substitute.  So we have to build instead. */
Goal::Co<DerivationBuildingGoal::Result> DerivationBuildingGoal::tryToBuild()
{
    co_await realiseInputs();

    if (nrFailed != 0) {
        auto msg =
            fmt("Cannot build '%s'.\n"
                "Reason: " ANSI_RED "%d %s failed" ANSI_NORMAL ".",
                Magenta(worker.store.printStorePath(drvPath)),
                nrFailed,
                nrFailed == 1 ? "dependency" : "dependencies");
        msg += showKnownOutputs(worker.store, *drv);
        co_return BuildError(BuildResult::Failure::DependencyFailed, msg);
    }

    /* Gather information necessary for computing the closure and/or
       running the build hook. */

    /* Determine the full set of input paths. */

    StorePathSet inputPaths;
    worker.store.computeFSClosure(drv->inputs, inputPaths);

    debug("added input paths %s", concatMapStringsSep(", ", inputPaths, [&](auto & p) {
              return "'" + worker.store.printStorePath(p) + "'";
          }));

    /* Okay, try to build.  Note that here we don't wait for a build
       slot to become available, since we don't need one if there is a
       build hook. */
    co_await yield();

    auto drvOptions = [&] {
        try {
            return derivation::optionsFromStructuredAttrs(worker.store, drv->env, get(drv->structuredAttrs));
        } catch (Error & e) {
            e.addTrace({}, "while parsing derivation '%s'", worker.store.printStorePath(drvPath));
            throw;
        }
    }();

    std::map<std::string, InitialOutput> initialOutputs;

    /* Recheck at this point. In particular, whereas before we were
       given this information by the downstream goal, that cannot happen
       anymore if the downstream goal only cares about one output, but
       we care about all outputs. */
    for (auto & [outputName, _] : drv->outputs) {
        InitialOutput v;

        /* TODO we might want to also allow randomizing the paths
           for regular CA derivations, e.g. for sake of checking
           determinism. */
        if (type(*drv).isImpure()) {
            v.known = InitialOutputStatus{
                .path = StorePath::random(outputPathName(drv->name, outputName)),
                .status = PathStatus::Absent,
            };
        }

        initialOutputs.insert({
            outputName,
            std::move(v),
        });
    }
    checkPathValidity(initialOutputs);

    auto localBuildResult = [&]() -> std::variant<LocalBuildCapability, LocalBuildRejection> {
        bool maxJobsZero = worker.settings.maxBuildJobs.get() == 0;

        auto * localStoreP = dynamic_cast<LocalStore *>(&worker.store);
        if (!localStoreP)
            return LocalBuildRejection{.maxJobsZero = maxJobsZero, .rejection = LocalBuildRejection::NoLocalStore{}};

        /**
         * Now that we've decided we can't / won't do a remote build, check
         * that we can in fact build locally. First see if there is an
         * external builder for a "semi-local build". If there is, prefer to
         * use that. If there is not, then check if we can do a "true" local
         * build.
         */
        auto * ext = settings.getLocalSettings().findExternalDerivationBuilderIfSupported(*drv);

        if (ext)
            return LocalBuildCapability{*localStoreP, ext};

        using WrongLocalStore = LocalBuildRejection::WrongLocalStore;

        WrongLocalStore wrongStore;

        if (drv->platform != settings.thisSystem.get() && !settings.extraPlatforms.get().count(drv->platform)
            && !drv->isBuiltin())
            wrongStore.badPlatform = WrongLocalStore::Pair<std::string>{drv->platform, settings.thisSystem.get()};

        {
            auto required = drvOptions.getRequiredSystemFeatures(*drv);
            auto & available = worker.store.config.systemFeatures.get();
            if (std::ranges::any_of(required, [&](const std::string & f) { return !available.count(f); }))
                wrongStore.missingFeatures = WrongLocalStore::Pair<StringSet>{required, available};
        }

        if (maxJobsZero || wrongStore.badPlatform || wrongStore.missingFeatures)
            return LocalBuildRejection{.maxJobsZero = maxJobsZero, .rejection = std::move(wrongStore)};

        return LocalBuildCapability{*localStoreP, ext};
    }();

    auto lockFiles = [&] {
        /**
         * Output paths to acquire locks on, if known a priori.
         *
         * The locks are automatically released when the caller's `PathLocks` goes
         * out of scope, including on exception unwinding.  If we can't acquire the lock, then
         * continue; hopefully some other goal can start a build, and if not, the
         * main loop will sleep a few seconds and then retry this goal.
         */
        std::set<std::filesystem::path> lockFiles;
        /* FIXME: Should lock something like the drv itself so we don't build same
           CA drv concurrently */
        if (auto * localStore = dynamic_cast<LocalStore *>(&worker.store)) {
            /* If we aren't a local store, we might need to use the local store as
               a build remote, but that would cause a deadlock. */
            /* FIXME: Make it so we can use ourselves as a build remote even if we
               are the local store (separate locking for building vs scheduling? */
            /* FIXME: find some way to lock for scheduling for the other stores so
               a forking daemon with --store still won't farm out redundant builds.
               */
            for (auto & i : outputsAndOptPaths(*drv, worker.store)) {
                if (i.second.second)
                    lockFiles.insert(localStore->toRealPath(*i.second.second));
                else {
                    auto lockPath = localStore->toRealPath(drvPath);
                    lockPath += "." + i.first;
                    lockFiles.insert(std::move(lockPath));
                }
            }
        }
        return lockFiles;
    }();

    /* A build that encloses this request's store connection keeps its
       output locks until this goal is done: never wait for one. */
    for (auto & lockFile : lockFiles)
        if (auto * holder = enclosingLockHolder(lockFile))
            co_return BuildError(
                BuildResult::Failure::InputRejected,
                "cannot build '%s': it needs the lock on '%s', which is held by the build of '%s', "
                "and this request was made from inside that build",
                worker.store.printStorePath(drvPath),
                lockFile.string(),
                *holder);

    auto acquireResources = [&](PathLocks & outputLocks) -> Goal::Co<bool> {
        trace("trying to build");

        if (!outputLocks.lockPaths(lockFiles, "", false)) {
            Activity act(
                *logger,
                lvlWarn,
                actBuildWaiting,
                fmt("waiting for lock on %s",
                    Magenta(concatMapStringsSep(", ", lockFiles, [](auto & p) { return "'" + p.string() + "'"; }))));

            /* Wait then try locking again, repeat until success (returned
               boolean is true). */
            do {
                co_await waitForAWhile();
            } while (!outputLocks.lockPaths(lockFiles, "", false));
        }

        /* Now check again whether the outputs are valid.  This is because
           another process may have started building in parallel.  After
           it has finished and released the locks, we can (and should)
           reuse its results.  (Strictly speaking the first check can be
           omitted, but that would be less efficient.)  Note that since we
           now hold the locks on the output paths, no other process can
           build this derivation, so no further checks are necessary. */
        auto [allValid, validOutputs] = checkPathValidity(initialOutputs);

        if (buildMode != bmCheck && allValid) {
            debug("skipping build of derivation '%s', someone beat us to it", worker.store.printStorePath(drvPath));
            outputLocks.setDeletion(true);
            outputLocks.unlock();
            co_return true;
        }

        /* If any of the outputs already exist but are not valid, delete
           them. */
        if (auto * localStore = dynamic_cast<LocalFSStore *>(&worker.store)) {
            for (auto & [_, status] : initialOutputs) {
                if (!status.known || status.known->isValid())
                    continue;
                auto storePath = status.known->path;
                debug("removing invalid path '%s'", worker.store.printStorePath(status.known->path));
                deletePath(localStore->toRealPath(storePath));
            }
        }

        co_return false;
    };

    auto tryHookLoop = [&]() -> Goal::Co<std::optional<Result>> {
        /* Don't take the locks only to hear the hook decline; building
           locally takes them next. Where no local build is possible,
           this round is what waits for another process's build. */
        bool hookDeclines =
#ifdef _WIN32
            true;
#else
            worker.settings.buildHook.get().empty() || !worker.tryBuildHook;
#endif
        if (hookDeclines && std::holds_alternative<LocalBuildCapability>(localBuildResult))
            co_return std::nullopt;

        AcceptedHook accepted;
        {
            PathLocks outputLocks;
            if (co_await acquireResources(outputLocks))
                co_return Result{BuildResult::Success{
                    .status = BuildResult::Success::AlreadyValid,
                    .builtOutputs = checkPathValidity(initialOutputs).second,
                }};

            switch (co_await tryBuildHook(drvOptions, accepted)) {
            case rpAccept:
                /* Yes, it has started doing so.  Wait until we get
                   EOF from the hook. */
                co_return co_await buildWithHook(accepted, inputPaths, initialOutputs, std::move(outputLocks));
            case rpDecline:
                // We should do it ourselves.
                co_return std::nullopt;
            case rpPostpone:
                /* Not now; wait until at least one child finishes or
                   the wake-up timeout expires. */
                break;
            }
        }

        PathLocks outputLocks;
        bool valid = false;
        {
            // First attempt was postponed. Retry in a loop with an activity
            // that lives until accept or decline.
            Activity act(
                *logger,
                lvlWarn,
                actBuildWaiting,
                fmt("waiting for a machine to build '%s'", Magenta(worker.store.printStorePath(drvPath))));

            while (true) {
                co_await waitForAWhile();
                valid = co_await acquireResources(outputLocks);
                if (valid)
                    break;

                switch (co_await tryBuildHook(drvOptions, accepted)) {
                case rpAccept:
                    /* Yes, it has started doing so.  Wait until we get
                       EOF from the hook. */
                    break;
                case rpPostpone:
                    /* Not now; wait until at least one child finishes or
                       the wake-up timeout expires. */
                    outputLocks.unlock();
                    continue;
                case rpDecline:
                    // We should do it ourselves.
                    co_return std::nullopt;
                }

                break;
            }
        }

        if (valid) {
            co_return Result{BuildResult::Success{
                .status = BuildResult::Success::AlreadyValid,
                .builtOutputs = checkPathValidity(initialOutputs).second,
            }};
        } else {
            co_return co_await buildWithHook(accepted, inputPaths, initialOutputs, std::move(outputLocks));
        }
    };

    auto tryBuildLocally = [&]() -> Goal::Co<std::optional<LocalBuildOutcome>> {
        if (auto * cap = std::get_if<LocalBuildCapability>(&localBuildResult)) {
            /* Wait for a build slot before taking the locks, so goals
               woken together don't all take their locks only to find
               the slots gone. `buildLocally` checks again: the slot may
               go while this goal waits for a contended lock or a free
               build user. With `max-jobs = 0` no slot ever frees up, so
               take the locks: another process may be building this. */
            if (worker.settings.maxBuildJobs.get() != 0 && worker.getNrLocalBuilds() >= worker.settings.maxBuildJobs) {
                co_await waitForBuildSlot();
                co_return NeedsSlot{};
            }

            PathLocks outputLocks;
            if (co_await acquireResources(outputLocks))
                co_return Result{BuildResult::Success{
                    .status = BuildResult::Success::AlreadyValid,
                    .builtOutputs = checkPathValidity(initialOutputs).second,
                }};

            co_return co_await buildLocally(
                *cap, inputPaths, initialOutputs, drvOptions, lockFiles, std::move(outputLocks));
        }

        co_return std::nullopt;
    };

    while (true) {
        std::optional<LocalBuildOutcome> local;

        if (buildMode != bmNormal) {
            // Check and repair modes operate on the state of this store specifically,
            // so they must always build locally.
            local = co_await tryBuildLocally();
        } else if (drvOptions.preferLocalBuild) {
            // Local is preferred, so try it first. If it's not available, fall back to the hook.
            local = co_await tryBuildLocally();
            if (!local)
                if (auto result = co_await tryHookLoop())
                    co_return std::move(*result);
        } else {
            // Default preference is a remote build: they tend to be faster and preserve local
            // resources for other tasks. Fall back to local if no remote is available.
            if (auto result = co_await tryHookLoop())
                co_return std::move(*result);
            local = co_await tryBuildLocally();
        }

        if (!local)
            break;
        if (auto * result = std::get_if<Result>(&*local))
            co_return std::move(*result);
    }

    std::string storePath = worker.store.printStorePath(drvPath);
    auto * rejection = std::get_if<LocalBuildRejection>(&localBuildResult);
    assert(rejection);
    co_return reject(*rejection, storePath);
}

Goal::Co<DerivationBuildingGoal::Result> DerivationBuildingGoal::buildWithHook(
    AcceptedHook & accepted,
    const StorePathSet & inputPaths,
    std::map<std::string, InitialOutput> & initialOutputs,
    PathLocks outputLocks)
{
#ifdef _WIN32 // TODO enable build hook on Windows
    unreachable();
#else
    std::unique_ptr<HookInstance> hook = std::move(accepted.hook);

    /* Set up callback so childTerminated is called if the hook is
       destroyed (e.g., during failure cascades). */
    hook->onKillChild = [this]() { worker.childTerminated(this, JobCategory::Build, true); };

    std::string machineName = std::move(accepted.machineName);

    CommonProto::WriteConn conn{hook->sink};

    /* Tell the hook all the inputs that have to be copied to the
       remote system. */
    CommonProto::write(worker.store, conn, inputPaths);

    /* Tell the hooks the missing outputs that have to be copied back
       from the remote system. */
    {
        StringSet missingOutputs;
        for (auto & [outputName, status] : initialOutputs) {
            // XXX: Does this include known CA outputs?
            if (buildMode != bmCheck && status.known && status.known->isValid())
                continue;
            missingOutputs.insert(outputName);
        }
        CommonProto::write(worker.store, conn, missingOutputs);
    }

    hook->sink = FdSink();
    hook->toHook.writeSide.close();

    /* Create the log file and pipe. */
    std::unique_ptr<LogFile> logFile = std::make_unique<LogFile>(worker.store, drvPath, settings.getLogFileSettings());

    std::set<MuxablePipePollState::CommChannel> fds;
    fds.insert(hook->fromHook.readSide.get());
    fds.insert(hook->builderOut.readSide.get());
    worker.childStarted(shared_from_this(), fds, false, false);

    buildResult.startTime = time(nullptr); // inexact

    auto msg =
        fmt(buildMode == bmRepair  ? "repairing outputs of '%s'"
            : buildMode == bmCheck ? "checking outputs of '%s'"
                                   : "building '%s'",
            worker.store.printStorePath(drvPath));
    msg += fmt(" on '%s'", machineName);

    std::unique_ptr<BuildLog> buildLog = std::make_unique<BuildLog>(
        worker.settings.logLines,
        std::make_unique<Activity>(
            *logger,
            lvlInfo,
            actBuild,
            msg,
            std::to_array<Logger::Field>({worker.store.printStorePath(drvPath), machineName, 1, 1})));
    mcRunningBuilds = std::make_unique<MaintainCount<uint64_t>>(worker.runningBuilds);
    worker.updateProgress();

    std::string currentHookLine;
    uint64_t logSize = 0;

    /* First what we have read from the hook already. */
    for (ChildEvent event = ChildOutput{hook->fromHook.readSide.get(), std::move(accepted.unread)};;
         event = co_await WaitForChildEvent{}) {
        if (auto * output = std::get_if<ChildOutput>(&event)) {
            auto & fd = output->fd;
            auto & data = output->data;
            if (fd == hook->builderOut.readSide.get()) {
                logSize += data.size();
                if (worker.settings.maxLogSize && logSize > worker.settings.maxLogSize) {
                    hook.reset();
                    co_return logLimitExceeded();
                }
                (*buildLog)(data);
                if (logFile->sink)
                    (*logFile->sink)(data);
            } else if (fd == hook->fromHook.readSide.get()) {
                for (auto c : data)
                    if (c == '\n') {
                        auto json = parseJSONMessage(currentHookLine, "the derivation builder");
                        if (json) {
                            auto s = handleJSONLogMessage(
                                *json, worker.act, hook->activities, "the derivation builder", true);
                            // ensure that logs from a builder using `ssh-ng://` as protocol
                            // are also available to `nix log`.
                            if (s && logFile->sink) {
                                const auto type = (*json)["type"];
                                const auto fields = (*json)["fields"];
                                if (type == resBuildLogLine) {
                                    (*logFile->sink)((fields.size() > 0 ? fields[0].get<std::string>() : "") + "\n");
                                } else if (type == resSetPhase && !fields.is_null()) {
                                    const auto phase = fields[0];
                                    if (!phase.is_null()) {
                                        // nixpkgs' stdenv produces lines in the log to signal
                                        // phase changes.
                                        // We want to get the same lines in case of remote builds.
                                        // The format is:
                                        //   @nix { "action": "setPhase", "phase": "$curPhase" }
                                        const auto logLine =
                                            nlohmann::json::object({{"action", "setPhase"}, {"phase", phase}});
                                        (*logFile->sink)(
                                            "@nix "
                                            + logLine.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
                                            + "\n");
                                    }
                                }
                            }
                        }
                        currentHookLine.clear();
                    } else
                        currentHookLine += c;
            }
        } else if (std::get_if<ChildEOF>(&event)) {
            buildLog->flush();
            break;
        } else if (auto * timeout = std::get_if<std::unique_ptr<TimedOut>>(&event)) {
            hook.reset();
            co_return std::move(**timeout);
        }
    }

    trace("hook build done");

    /* Since we got an EOF on the logger pipe, the builder is presumed
       to have terminated.  In fact, the builder could also have
       simply have closed its end of the pipe, so just to be sure,
       kill it. */
    int status = hook->pid.kill();

    debug("build hook for '%s' finished", worker.store.printStorePath(drvPath));

    buildResult.timesBuilt++;
    buildResult.stopTime = time(nullptr);

    /* So the child is gone now. */
    worker.childTerminated(this, JobCategory::Build, true);

    /* Close the read side of the logger pipe. */
    hook->builderOut.readSide.close();
    hook->fromHook.readSide.close();

    /* Close the log file. */
    logFile.reset();

    /* Check the exit status. */
    if (!statusOk(status)) {
        auto e = fixupBuilderFailureErrorMessage({BuildResult::Failure::MiscFailure, status, ""}, *buildLog);

        outputLocks.unlock();

        /* TODO (once again) support fine-grained error codes, see issue #12641. */

        co_return std::move(e);
    }

    /* Compute the FS closure of the outputs and register them as
       being valid. */
    auto builtOutputs =
        /* When using a build hook, the build hook can register the output
           as valid (by doing `nix-store --import').  If so we don't have
           to do anything here.

           We can only early return when the outputs are known a priori. For
           floating content-addressing derivations this isn't the case.

           Aborts if any output is not valid or corrupt, and otherwise
           returns a 'SingleDrvOutputs' structure containing all outputs.
         */
        [&] {
            auto [allValid, validOutputs] = checkPathValidity(initialOutputs);
            if (!allValid)
                throw Error("some outputs are unexpectedly invalid");
            return validOutputs;
        }();

    StorePathSet outputPaths;
    for (auto & [_, output] : builtOutputs)
        outputPaths.insert(output.outPath);

    if (worker.settings.postBuildHook.get() != "") {
        auto hookState = runPostBuildHook(worker.settings, worker.store, *logger, drvPath, outputPaths);
        worker.childStarted(shared_from_this(), {hookState->out->readSide.get()}, false, false);
        while (true) {
            auto event = co_await WaitForChildEvent{};
            if (auto * output = std::get_if<ChildOutput>(&event)) {
                (*hookState->sink)(output->data);
            } else if (std::get_if<ChildEOF>(&event)) {
                hookState->complete();
                worker.childTerminated(this);
                break;
            }
        }
    }

    /* It is now safe to delete the lock files, since all future
       lockers will see that the output paths are valid; they will
       not create new lock files with the same names as the old
       (unlinked) lock files. */
    outputLocks.setDeletion(true);
    outputLocks.unlock();

    co_return BuildResult::Success{
        .status = BuildResult::Success::Built,
        .builtOutputs = std::move(builtOutputs),
    };
#endif
}

bool DerivationBuildingGoal::canBuildLocally(const DerivationOptions<StorePath> & drvOptions)
{
    bool platformOk = drv->platform == settings.thisSystem.get() || settings.extraPlatforms.get().count(drv->platform)
                      || drv->isBuiltin();
    auto required = drvOptions.getRequiredSystemFeatures(*drv);
    auto & available = worker.store.config.systemFeatures.get();
    bool featuresOk = std::ranges::all_of(required, [&](const std::string & f) { return available.count(f); });
    return worker.settings.maxBuildJobs.get() != 0 && platformOk && featuresOk;
}

Goal::Co<DerivationBuildingGoal::LocalBuildOutcome> DerivationBuildingGoal::buildLocally(
    LocalBuildCapability localBuildCap,
    const StorePathSet & inputPaths,
    std::map<std::string, InitialOutput> & initialOutputs,
    const DerivationOptions<StorePath> & drvOptions,
    const std::set<std::filesystem::path> & lockFiles,
    PathLocks outputLocks)
{
    /* Computed once, so an external builder is told exactly what Nix
       will do if it declines. */
    const bool canBuildHere = canBuildLocally(drvOptions);

    std::unique_ptr<BuildLog> buildLog;
    std::unique_ptr<LogFile> logFile;

    auto openLogFile = [&]() {
        logFile = std::make_unique<LogFile>(worker.store, drvPath, settings.getLogFileSettings());
    };

    auto closeLogFile = [&]() { logFile.reset(); };

    auto started = [&]() {
        auto msg =
            fmt(buildMode == bmRepair  ? "repairing outputs of '%s'"
                : buildMode == bmCheck ? "checking outputs of '%s'"
                                       : "building '%s'",
                worker.store.printStorePath(drvPath));
        buildLog = std::make_unique<BuildLog>(
            worker.settings.logLines,
            std::make_unique<Activity>(
                *logger,
                lvlInfo,
                actBuild,
                msg,
                std::to_array<Logger::Field>({worker.store.printStorePath(drvPath), "", 1, 1})));
        mcRunningBuilds = std::make_unique<MaintainCount<uint64_t>>(worker.runningBuilds);
        worker.updateProgress();
    };

    std::unique_ptr<Activity> actLock;
    DerivationBuilderUnique builder;

    // Will continue here while waiting for a build user below
    while (true) {

        unsigned int curBuilds = worker.getNrLocalBuilds();
        if (curBuilds >= worker.settings.maxBuildJobs) {
            outputLocks.unlock();
            co_await waitForBuildSlot();
            co_return NeedsSlot{};
        }

        if (!builder) {
            /**
             * Local implementation of these virtual methods, consider
             * this just a record of lambdas.
             */
            struct DerivationBuildingGoalCallbacks : DerivationBuilderCallbacks
            {
                DerivationBuildingGoal & goal;
                fun<void()> openLogFileFn;
                fun<void()> closeLogFileFn;
                EnclosingLocks enclosingLocks;

                DerivationBuildingGoalCallbacks(
                    DerivationBuildingGoal & goal, fun<void()> openLogFileFn, fun<void()> closeLogFileFn)
                    : goal{goal}
                    , openLogFileFn{std::move(openLogFileFn)}
                    , closeLogFileFn{std::move(closeLogFileFn)}
                {
                }

                ~DerivationBuildingGoalCallbacks() override = default;

                void childTerminated() override
                {
                    goal.worker.childTerminated(&goal, JobCategory::Build);
                }

                void openLogFile() override
                {
                    openLogFileFn();
                }

                void closeLogFile() override
                {
                    closeLogFileFn();
                }

                void processDaemonConnection(
                    ref<Store> store,
                    FdSource && from,
                    FdSink && to,
                    RestrictionContext & context,
                    daemon::RecursiveFlag recursiveFlag) override
                {
                    /**
                     * TODO: We create a fresh Worker here because the
                     * parent Worker is blocked waiting for the current
                     * build to finish, so we can't reuse it from a
                     * daemon thread. Ideally we should reuse the same
                     * Worker to share scheduling state.
                     */
                    EnclosingLocksScope scope(enclosingLocks);
                    Worker freshWorker{goal.worker.store, goal.worker.evalStore};
                    freshWorker.enclosingScratchPaths = context.enclosingScratchPaths;
                    auto builder = makeRestrictedBuilder(freshWorker, context);
#ifdef __linux__
                    /* The paths that this connection adds are put into the
                       sandbox through one build child server, not one each. */
                    BuildChildServer buildChildServer;
#endif
                    daemon::processConnection(
                        store, std::move(from), std::move(to), NotTrusted, recursiveFlag, builder.get_ptr());
                }
            };

            decltype(DerivationBuilderParams::defaultPathsInChroot) defaultPathsInChroot =
                localBuildCap.localStore.config->getLocalSettings().sandboxPaths.get();
            DesugaredEnv desugaredEnv;

            /* Add the closure of store paths to the chroot. */
            StorePathSet closure;
            for (auto & i : defaultPathsInChroot)
                try {
                    if (worker.store.isInStore(i.second.source.string()))
                        worker.store.computeFSClosure(
                            worker.store.toStorePath(i.second.source.string()).first, closure);
                } catch (InvalidPath & e) {
                } catch (Error & e) {
                    e.addTrace({}, "while processing sandbox path %s", PathFmt(i.second.source));
                    throw;
                }
            for (auto & i : closure) {
                auto p = worker.store.printStorePath(i);
                defaultPathsInChroot.insert_or_assign(p, ChrootPath{.source = p});
            }

            try {
                desugaredEnv = DesugaredEnv::create(worker.store, *drv, drvOptions, inputPaths);
            } catch (BuildError & e) {
                outputLocks.unlock();
                co_return std::move(e);
            }

            DerivationBuilderParams params{
                .drvPath = drvPath,
                .buildResult = buildResult,
                .drv = *drv,
                .drvOptions = drvOptions,
                .inputPaths = inputPaths,
                .initialOutputs = initialOutputs,
                .buildMode = buildMode,
                .defaultPathsInChroot = std::move(defaultPathsInChroot),
                .systemFeatures = worker.store.config.systemFeatures.get(),
                .desugaredEnv = std::move(desugaredEnv),
            };

            /* Work for the builder's store connections must not wait for
               this build's output locks, nor for those of the builds that
               enclose this one. */
            auto callbacks = std::make_shared<DerivationBuildingGoalCallbacks>(*this, openLogFile, closeLogFile);
            auto locks = getEnclosingLocks() ? *getEnclosingLocks() : std::map<std::filesystem::path, std::string>{};
            for (auto & lockFile : lockFiles)
                locks.insert_or_assign(lockFile, worker.store.printStorePath(drvPath));
            callbacks->enclosingLocks = std::make_shared<decltype(locks)>(std::move(locks));

            /* If we have to wait and retry (see below), then `builder` will
               already be created, so we don't need to create it again. */
            builder = localBuildCap.externalBuilder
                          ?
#ifdef _WIN32
                          /* No external-builder support on Windows yet. */
                          throw UnimplementedError("external builders are not yet supported on Windows")
#else
                          makeExternalDerivationBuilder(
                              makeBuildingStoreFromLocalStore(localBuildCap.localStore),
                              callbacks,
                              std::move(params),
                              *localBuildCap.externalBuilder,
                              canBuildHere)
#endif
                          : makeDerivationBuilder(
                                makeBuildingStoreFromLocalStore(localBuildCap.localStore),
                                callbacks,
                                std::move(params)
#ifdef _WIN32
                                    ,
                                /* The Windows builder needs the worker's I/O completion port. */
                                worker.ioport.get()
#endif
                            );
            builder->enclosingScratchPaths = worker.enclosingScratchPaths;
        }

        bool started;
        try {
            started = builder->startBuild().has_value();
        } catch (BuildError & e) {
            /* This build cannot be run as asked for. That fails this
               goal, as when its outputs cannot be registered, and not
               the whole run of the worker. The builder and the output
               locks are released as this coroutine ends. */
            co_return std::move(e);
        }
        if (!started) {
            if (!actLock)
                actLock = std::make_unique<Activity>(
                    *logger,
                    lvlWarn,
                    actBuildWaiting,
                    fmt("waiting for a free build user ID for '%s'", Magenta(worker.store.printStorePath(drvPath))));
            co_await waitForAWhile();
            continue;
        }

        break;
    }

    actLock.reset();

    /* The builder may still be setting up its environment (e.g. the
       sandbox). Wait for that like for its output, so that other goals
       can run meanwhile, and apply timeouts only once it is done. Its
       exit is waited for from then on too: until the setup is done,
       only its output says how the setup went.

       An external builder gets the build's timeouts in build.json and
       enforces them itself, as a remote builder does. */
    bool settingUp = !builder->processSetupOutput("");
    auto exitChannel = builder->exitChannel();
    auto registerChild = [&]() {
        worker.childStarted(
            shared_from_this(),
            {builder->logChannel()},
            true,
            !settingUp && !localBuildCap.externalBuilder,
            settingUp ? std::nullopt : exitChannel);
    };
    registerChild();
    if (!settingUp)
        started();

    /* Returns the build log output that follows the end of the setup. */
    auto processSetupOutput = [&](std::optional<std::string_view> data) {
        auto rest = builder->processSetupOutput(data);
        if (rest) {
            settingUp = false;
            worker.childTerminated(this);
            registerChild();
            started();
        }
        return rest;
    };

    uint64_t logSize = 0;

    /* The build is over once the builder has closed its log (and so
       has everything it left running) and the builder process itself
       has exited. A builder can close its log and keep working, or
       exit after closing its log (e.g. coreutils, which closes stdout
       and stderr at exit), so the log's EOF alone doesn't mean it is
       done. If we can't wait for the builder's exit, only the log's
       EOF counts, and `unprepareBuild` kills the builder if it is
       still running. Either way, `max-silent-time` and `timeout`
       keep applying, here for a local builder and in the builder
       itself for an external one (see above). */
    bool logClosed = false;
    bool builderExited = !exitChannel;

    while (true) {
        auto event = co_await WaitForChildEvent{};
        if (auto * output = std::get_if<ChildOutput>(&event)) {
            if (output->fd == builder->logDescriptor()) {
                std::optional<std::string> rest;
                if (settingUp && !(rest = processSetupOutput(output->data)))
                    continue;
                std::string_view data = rest ? *rest : output->data;
                logSize += data.size();
                if (worker.settings.maxLogSize && logSize > worker.settings.maxLogSize) {
                    builder->killChild();
                    co_return logLimitExceeded();
                }
                (*buildLog)(data);
                if (logFile->sink)
                    (*logFile->sink)(data);
            }
        } else if (std::get_if<ChildEOF>(&event)) {
            if (settingUp)
                processSetupOutput(std::nullopt);
            buildLog->flush();
            logClosed = true;
            if (builderExited)
                break;
        } else if (std::get_if<ChildExited>(&event)) {
            builderExited = true;
            if (logClosed)
                break;
        } else if (auto * timeout = std::get_if<std::unique_ptr<TimedOut>>(&event)) {
            builder->killChild();
            co_return std::move(**timeout);
        }
    }

    trace("build done");

    auto [status, diskFull] = builder->unprepareBuild();

    /* Check the exit status. */
    if (!statusOk(status)) {
        builder->cleanupBuild(false);
        builder.reset();
        if (localBuildCap.externalBuilder && WIFEXITED(status) && WEXITSTATUS(status) == externalBuilderDeclinedExitCode
            && canBuildHere) {
            localBuildCap.externalBuilder = nullptr;
            co_return co_await buildLocally(
                std::move(localBuildCap), inputPaths, initialOutputs, drvOptions, lockFiles, std::move(outputLocks));
        }
        outputLocks.unlock();
        co_return fixupBuilderFailureErrorMessage(
            {
                !derivation::type(*drv).isSandboxed() || diskFull ? BuildResult::Failure::TransientFailure
                                                                  : BuildResult::Failure::PermanentFailure,
                status,
                diskFull ? "\nnote: build failure may have been caused by lack of free disk space" : "",
            },
            *buildLog);
    }

    SingleDrvOutputs builtOutputs;
    try {
        /* Compute the FS closure of the outputs and register them as
           being valid. With builder-rpc-v0 the builder already submitted
           the outputs, so check those instead. */
        builtOutputs = drvOptions.getRequiredSystemFeatures(*drv).count(std::string{drvFeatureBuilderRpcV0})
                           ? builder->checkSubmittedOutputs(localBuildCap.localStore)
                           : builder->registerOutputs(localBuildCap.localStore);
        if (experimentalFeatureSettings.isEnabled(Xp::CaDerivations) && !type(*drv).isImpure())
            localBuildCap.localStore.registerBuildTraces(drvPath, builtOutputs, LocalStore::TracesOf::WholeBuild);
        builder->cleanupBuild(true);
    } catch (BuilderFailureError & e) {
        builder.reset();
        outputLocks.unlock();
        co_return fixupBuilderFailureErrorMessage(std::move(e), *buildLog);
    } catch (BuildError & e) {
        builder.reset();
        outputLocks.unlock();
        co_return std::move(e);
    }
    {
        builder.reset();
        StorePathSet outputPaths;
        /* In the check case we install no store objects, and so
           `builtOutputs` is empty. However, per issue #14287, there is
           an expectation that the post-build hook is still executed.
           (This is useful for e.g. logging successful deterministic rebuilds.)

           In order to make that work, in the check case just load the
           (preexisting) infos from scratch, rather than relying on what
           `DerivationBuilder` returned to us. */
        for (auto & [_, output] : buildMode == bmCheck ? checkPathValidity(initialOutputs).second : builtOutputs) {
            // for sake of `bmRepair`
            worker.markContentsGood(output.outPath);
            outputPaths.insert(output.outPath);
        }

        if (worker.settings.postBuildHook.get() != "") {
#ifdef _WIN32
            /* Nothing here needs `fork`: the child only sets the environment,
               redirects stdout/stderr and execs, which `spawnProgram` already
               does. What is missing is that `spawnProgram` is not exported,
               and that the worker needs an `AsyncPipe` tied to the completion
               port rather than the plain `Pipe` this produces. Throw rather
               than silently skip the hook. */
            throw UnimplementedError("the post-build hook is not yet supported on Windows");
#else
            auto hookState = runPostBuildHook(worker.settings, worker.store, *logger, drvPath, outputPaths);
            worker.childStarted(shared_from_this(), {hookState->out->readSide.get()}, false, false);
            while (true) {
                auto event = co_await WaitForChildEvent{};
                if (auto * output = std::get_if<ChildOutput>(&event)) {
                    (*hookState->sink)(output->data);
                } else if (std::get_if<ChildEOF>(&event)) {
                    hookState->complete();
                    worker.childTerminated(this);
                    break;
                }
            }
#endif
        }

        /* It is now safe to delete the lock files, since all future
           lockers will see that the output paths are valid; they will
           not create new lock files with the same names as the old
           (unlinked) lock files. */
        outputLocks.setDeletion(true);
        outputLocks.unlock();
        co_return BuildResult::Success{
            .status = BuildResult::Success::Built,
            .builtOutputs = std::move(builtOutputs),
            /* All outputs of a floating CA derivation were registered together above. */
            .tracesTogether = buildMode != bmCheck && !type(*drv).hasKnownOutputPaths() && !type(*drv).isImpure(),
        };
    }
}

BuildError DerivationBuildingGoal::fixupBuilderFailureErrorMessage(BuilderFailureError e, BuildLog & buildLog)
{
    auto msg =
        fmt("Cannot build '%s'.\n"
            "Reason: " ANSI_RED "builder %s" ANSI_NORMAL ".",
            Magenta(worker.store.printStorePath(drvPath)),
            statusToString(e.builderStatus));

    msg += showKnownOutputs(worker.store, *drv);

    auto & logTail = buildLog.getTail();
    if (!logger->isVerbose() && !logTail.empty()) {
        msg += fmt("\nLast %d log lines:\n", logTail.size());
        for (auto & line : logTail) {
            msg += "> ";
            msg += line;
            msg += "\n";
        }
        auto nixLogCommand = experimentalFeatureSettings.isEnabled(Xp::NixCommand) ? "nix log" : "nix-store -l";
        // The command is on a separate line for easy copying, such as with triple click.
        // This message will be indented elsewhere, so removing the indentation before the
        // command will not put it at the start of the line unfortunately.
        msg +=
            fmt("For full logs, run:\n  " ANSI_BOLD "%s %s" ANSI_NORMAL,
                nixLogCommand,
                worker.store.printStorePath(drvPath));
    }

    msg += e.extraMsgAfter;

    return BuildError{e.status, msg};
}

Goal::Co<HookReply>
DerivationBuildingGoal::tryBuildHook(const DerivationOptions<StorePath> & drvOptions, AcceptedHook & accepted)
{
#ifdef _WIN32 // TODO enable build hook on Windows
    co_return rpDecline;
#else
    if (worker.settings.buildHook.get().empty() || !worker.tryBuildHook)
        co_return rpDecline;

    // The subprocess hook reads the derivation from the build store, not
    // the evaluation store. In-memory remote BuildDerivation requests may
    // have neither copy.
    bool drvInBuildStore = worker.store.isValidPath(drvPath);
    if (!drvInBuildStore && !worker.evalStore.isValidPath(drvPath))
        co_return rpDecline;

    if (!worker.hook)
        worker.hook = std::make_unique<HookInstance>(
            worker.settings.buildHook, std::chrono::milliseconds(worker.settings.buildHookKillTimeout));

    /* We block on what the worker's hook says until it says that it is
       connecting to a machine, which can take long. From then on the hook
       is ours and we wait for it as for any child, until we leave. */
    auto & hook = accepted.hook;
    Finally stopWaiting([&] { worker.childTerminated(this, JobCategory::Build); });

    auto readHookLine = [&](std::string_view what) -> Goal::Co<std::string> {
        try {
            if (!hook)
                co_return readLine(worker.hook->fromHook.readSide.get());
            size_t eol;
            while ((eol = accepted.unread.find('\n')) == std::string::npos) {
                auto event = co_await WaitForChildEvent{};
                auto * output = std::get_if<ChildOutput>(&event);
                if (!output)
                    throw EndOfFile("unexpected EOF reading a line");
                accepted.unread += output->data;
            }
            auto line = accepted.unread.substr(0, eol);
            accepted.unread.erase(0, eol + 1);
            co_return line;
        } catch (Error & e) {
            e.addTrace({}, what);
            throw;
        }
    };

    try {

        /* Send the request to the hook. */
        worker.hook->sink << "try" << (worker.getNrLocalBuilds() < worker.settings.maxBuildJobs ? 1 : 0)
                          << drv->platform << worker.store.printStorePath(drvPath)
                          << drvOptions.getRequiredSystemFeatures(*drv);
        worker.hook->sink.flush();

        /* Read the first line of input, which should be a word indicating
           whether the hook wishes to perform the build. */
        std::string reply;
        while (true) {
            auto s = co_await readHookLine("while reading the response from the build hook");
            auto json = parseJSONMessage(s, "the build hook");
            auto & activities = (hook ? hook : worker.hook)->activities;
            if (json && handleJSONLogMessage(*json, worker.act, activities, "the build hook", true)) {
                /* A log message that a Nix that does not know it ignores. */
                if (!hook && json->at("action") == "connecting") {
                    accepted = {.hook = std::move(worker.hook)};
                    worker.childStarted(shared_from_this(), {hook->fromHook.readSide.get()}, false, false);
                }
            } else if (s.substr(0, 2) == "# ") {
                reply = s.substr(2);
                break;
            } else {
                s += "\n";
                writeToStderr(s);
            }
        }

        debug("hook reply is '%1%'", reply);

        if (reply == "accept") {
            auto name = co_await readHookLine("while reading the machine name from the build hook");
            if (!hook)
                accepted = {.hook = std::move(worker.hook)};
            accepted.machineName = std::move(name);
        } else if (hook)
            /* A hook that could not connect is the worker's again. It
               knows not to try that machine a second time. */
            worker.hook = std::move(hook);

        if (reply == "decline")
            co_return rpDecline;
        else if (reply == "decline-permanently") {
            worker.tryBuildHook = false;
            worker.hook = 0;
            co_return rpDecline;
        } else if (reply == "postpone")
            co_return rpPostpone;
        else if (reply != "accept")
            throw Error("bad hook reply '%s'", reply);

    } catch (SystemError & e) {
        if (e.is(std::errc::broken_pipe) && !hook) {
            printError("build hook died unexpectedly: %s", chomp(drainFD(worker.hook->fromHook.readSide.get())));
            worker.hook = 0;
            co_return rpDecline;
        } else
            throw;
    }

    // Copy the derivation only once the hook has taken the build, before
    // it reads the derivation: a build that stays local must leave the
    // build store without it.
    if (!drvInBuildStore)
        copyClosure(worker.evalStore, worker.store, StorePathSet{drvPath}, NoRepair, NoCheckSigs);

    co_return rpAccept;
#endif
}

LogFile::LogFile(Store & store, const StorePath & drvPath, const LogFileSettings & logSettings)
{
    if (!logSettings.keepLog)
        return;

    auto baseName = std::string(baseNameOf(store.printStorePath(drvPath)));

    auto dir = store.config.getLogDir() / LocalFSStore::drvsLogDir / baseName.substr(0, 2);
    createDirs(dir);

    auto logFileName = dir / (baseName.substr(2) + (logSettings.compressLog ? ".bz2" : ""));

    fd = valueOr(
        openNewFileForWrite(
            logFileName,
            0666,
            {
                .truncateExisting = true,
                .followSymlinksOnTruncate = true, /* FIXME: Probably shouldn't follow symlinks. */
            }),
        NIX_THROW_NATIVE_SYS_ERROR_HANDLER("creating log file %1%", PathFmt(logFileName)));

    fileSink = std::make_shared<FdSink>(fd.get());

    if (logSettings.compressLog)
        sink = std::shared_ptr<CompressionSink>(makeCompressionSink(CompressionAlgo::bzip2, *fileSink));
    else
        sink = fileSink;
}

LogFile::~LogFile()
{
    try {
        auto sink2 = std::dynamic_pointer_cast<CompressionSink>(sink);
        if (sink2)
            sink2->finish();
        if (fileSink)
            fileSink->flush();
    } catch (...) {
        ignoreExceptionInDestructor();
    }
}

BuildError DerivationBuildingGoal::logLimitExceeded()
{
    return BuildError(
        BuildResult::Failure::LogLimitExceeded,
        "%s killed after writing more than %d bytes of log output",
        getName(),
        worker.settings.maxLogSize);
}

std::map<std::string, std::optional<StorePath>> DerivationBuildingGoal::queryPartialDerivationOutputMap()
{
    assert(!type(*drv).isImpure());

    for (auto * drvStore : {&worker.evalStore, &worker.store})
        if (drvStore->isValidPath(drvPath))
            return worker.store.queryPartialDerivationOutputMap(drvPath, drvStore);

    /* In-memory derivation will naturally fall back on this case, where
       we do best-effort with static information. */
    std::map<std::string, std::optional<StorePath>> res;
    for (auto & [name, output] : drv->outputs)
        res.insert_or_assign(name, output.path(worker.store, drv->name, name));
    return res;
}

std::pair<bool, SingleDrvOutputs>
DerivationBuildingGoal::checkPathValidity(std::map<std::string, InitialOutput> & initialOutputs)
{
    if (type(*drv).isImpure())
        return {false, {}};

    bool checkHash = buildMode == bmRepair;
    SingleDrvOutputs validOutputs;

    for (auto & i : queryPartialDerivationOutputMap()) {
        auto initialOutput = get(initialOutputs, i.first);
        if (!initialOutput)
            // this is an invalid output, gets caught with (!wantedOutputsLeft.empty())
            continue;
        auto & info = *initialOutput;
        if (i.second) {
            auto outputPath = *i.second;
            info.known = {
                .path = outputPath,
                .status = !worker.store.isValidPath(outputPath)               ? PathStatus::Absent
                          : !checkHash || worker.pathContentsGood(outputPath) ? PathStatus::Valid
                                                                              : PathStatus::Corrupt,
            };
        }
        auto drvOutput = DrvOutput{drvPath, i.first};
        if (experimentalFeatureSettings.isEnabled(Xp::CaDerivations)) {
            if (auto real = worker.store.queryRealisation(drvOutput)) {
                info.known = {
                    .path = real->outPath,
                    .status = worker.store.isValidPath(real->outPath) ? PathStatus::Valid : PathStatus::Absent,
                };
            } else if (info.known && info.known->isValid()) {
                // We know the output because it's a static output of the
                // derivation, and the output path is valid, but we don't have
                // its realisation stored (probably because it has been built
                // without the `ca-derivations` experimental flag).
                worker.store.registerDrvOutput(
                    Realisation{
                        {
                            .outPath = info.known->path,
                        },
                        drvOutput,
                    },
                    NoCheckSigs);
            }
        }
        if (info.known && info.known->isValid())
            validOutputs.emplace(
                i.first,
                Realisation{
                    {
                        .outPath = info.known->path,
                    },
                    drvOutput,
                });
    }

    bool allValid = true;
    for (auto & [_, status] : initialOutputs) {
        if (!status.known || !status.known->isValid()) {
            allValid = false;
            break;
        }
    }

    return {allValid, validOutputs};
}

} // namespace nix
