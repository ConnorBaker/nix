#include <gtest/gtest.h>

#include <array>
#include <latch>
#include <thread>

#include "nix/store/build-result.hh"
#include "nix/store/dummy-store-impl.hh"
#include "nix/store/globals.hh"
#include "nix/store/pathlocks.hh"
#include "nix/util/archive.hh"
#include "nix/util/file-system.hh"
#include "nix/util/serialise.hh"
#include "nix/util/tests/result.hh"

namespace nix {

namespace {

/**
 * Lock tests use two separately opened handles to the same file, since
 * locks belong to an open file (description), so those conflict even
 * within one process, on Unix (`flock`) and Windows (`LockFileEx`)
 * alike.
 */
class LockFileTest : public ::testing::Test
{
protected:
    std::filesystem::path tmpDir;
    std::unique_ptr<AutoDelete> delTmpDir;
    std::filesystem::path lockPath;

    void SetUp() override
    {
        tmpDir = createTempDir();
        delTmpDir = std::make_unique<AutoDelete>(tmpDir, true);
        lockPath = tmpDir / "lock";
    }

    AutoCloseFD open()
    {
        auto fd = openLockFile(lockPath, true);
        EXPECT_TRUE(fd);
        return fd;
    }
};

} // namespace

TEST_F(LockFileTest, exclusiveConflictsWithExclusive)
{
    auto a = open();
    auto b = open();
    ASSERT_TRUE(lockFile(a.get(), ltWrite, false));
    ASSERT_FALSE(lockFile(b.get(), ltWrite, false));
}

TEST_F(LockFileTest, sharedLocksCoexist)
{
    auto a = open();
    auto b = open();
    ASSERT_TRUE(lockFile(a.get(), ltRead, false));
    ASSERT_TRUE(lockFile(b.get(), ltRead, false));
}

TEST_F(LockFileTest, sharedConflictsWithExclusive)
{
    auto a = open();
    auto b = open();
    ASSERT_TRUE(lockFile(a.get(), ltRead, false));
    ASSERT_FALSE(lockFile(b.get(), ltWrite, false));
}

TEST_F(LockFileTest, exclusiveConflictsWithShared)
{
    auto a = open();
    auto b = open();
    ASSERT_TRUE(lockFile(a.get(), ltWrite, false));
    ASSERT_FALSE(lockFile(b.get(), ltRead, false));
}

TEST_F(LockFileTest, unlockReleases)
{
    auto a = open();
    auto b = open();
    ASSERT_TRUE(lockFile(a.get(), ltWrite, false));
    ASSERT_FALSE(lockFile(b.get(), ltWrite, false));
    ASSERT_TRUE(lockFile(a.get(), ltNone, false));
    ASSERT_TRUE(lockFile(b.get(), ltWrite, false));
}

TEST_F(LockFileTest, closingReleases)
{
    auto b = open();
    {
        auto a = open();
        ASSERT_TRUE(lockFile(a.get(), ltWrite, false));
        ASSERT_FALSE(lockFile(b.get(), ltWrite, false));
    }
    ASSERT_TRUE(lockFile(b.get(), ltWrite, false));
}

TEST_F(LockFileTest, downgradeAllowsShared)
{
    auto a = open();
    auto b = open();
    ASSERT_TRUE(lockFile(a.get(), ltWrite, false));
    ASSERT_TRUE(lockFile(a.get(), ltRead, false));
    ASSERT_TRUE(lockFile(b.get(), ltRead, false));
    ASSERT_FALSE(lockFile(b.get(), ltWrite, false));
}

/**
 * The garbage collector locks temporary directories in the store this
 * way (see `LocalStore::createTempDirInStore()`).
 */
TEST_F(LockFileTest, directory)
{
#ifdef _WIN32
    /* TODO: Byte-range locks are for files; Wine rejects them on a
       directory handle (`ERROR_INVALID_HANDLE`), and we believe Windows
       does too. So temporary directories in the store need some other way
       of being locked on Windows. */
    GTEST_SKIP() << "can't lock directories on Windows";
#endif
    auto dir = tmpDir / "dir";
    createDir(dir);
    auto a = testing::valueOrFail(openDirectory(dir, FinalSymlink::DontFollow));
    auto b = testing::valueOrFail(openDirectory(dir, FinalSymlink::DontFollow));
    ASSERT_TRUE(lockFile(a.get(), ltWrite, false));
    ASSERT_FALSE(lockFile(b.get(), ltWrite, false));
}

/**
 * Enclosing locks that hold `path`. Nothing locks it: a request that may
 * wait is refused before it tries, so the tests below cannot wait for it.
 */
static EnclosingLocks enclosing(const std::filesystem::path & path)
{
    std::map<std::filesystem::path, std::string> locks{{path, "holder.drv"}};
    return std::make_shared<decltype(locks)>(std::move(locks));
}

TEST_F(LockFileTest, enclosingLockRefusedWhenWaiting)
{
    auto p = tmpDir / "p";
    auto other = tmpDir / "other";
    {
        EnclosingLocksScope scope(enclosing(p));
        /* Refused before any lock is taken, also as one of a set. */
        ASSERT_THROW(PathLocks().lockPaths({other, p}), BuildError);
        ASSERT_TRUE(PathLocks().lockPaths({other}));
        {
            EnclosingLocksScope inner(enclosing(other));
            ASSERT_EQ(enclosingLockHolder(p), nullptr);
        }
        /* The end of a scope restores the former value. */
        ASSERT_NE(enclosingLockHolder(p), nullptr);
        ASSERT_EQ(*enclosingLockHolder(p), "holder.drv");
    }
    ASSERT_TRUE(PathLocks().lockPaths({p}));
}

TEST_F(LockFileTest, enclosingLockNotRefusedWithoutWaiting)
{
    auto p = tmpDir / "p";
    EnclosingLocksScope scope(enclosing(p));
    /* Such a request gets its answer from the lock itself. */
    ASSERT_TRUE(PathLocks().lockPaths({p}, "", false));
}

TEST_F(LockFileTest, enclosingLocksArePerThread)
{
    auto p = tmpDir / "p";
    auto other = tmpDir / "other";
    EnclosingLocksScope scope(enclosing(p));
    std::latch otherInScope(1), checked(1);
    /* A thread that does not do this thread's work gets the lock, and its
       scope is its own. */
    std::thread thread([&] {
        EXPECT_NO_THROW(PathLocks().lockPaths({p}));
        EnclosingLocksScope own(enclosing(other));
        otherInScope.count_down();
        checked.wait();
    });
    otherInScope.wait();
    EXPECT_NE(enclosingLockHolder(p), nullptr);
    EXPECT_EQ(enclosingLockHolder(other), nullptr);
    checked.count_down();
    thread.join();
}

/**
 * `Store::addMultipleToStore` adds paths on the threads of a pool. They do
 * the calling thread's work, so they have its enclosing locks.
 */
TEST(EnclosingLocks, reachThePoolOfAddMultipleToStore)
{
    /* The pool has a thread besides the caller's only with two hardware
       threads. Without one the two sources below would wait for each
       other for ever. */
    if (std::thread::hardware_concurrency() < 2)
        GTEST_SKIP() << "needs two hardware threads";

    initLibStore(false);
    auto config = make_ref<DummyStoreConfig>(DummyStoreConfig::Params{});
    config->readOnly = false;
    auto store = config->openDummyStore();

    std::filesystem::path p = "/enclosing-locks-test/p";
    std::latch bothReading(2);
    std::array<std::string, 2> nars;
    std::array<bool, 2> sawHolder{};

    /* Two paths that do not refer to each other, so that the pool has both
       in hand at once. Each source keeps its first reader, which is inside
       `addToStore`, until the other source is being read as well: the two
       calls are then on two threads, and one of those is not this one. */
    Store::PathsSource paths;
    for (size_t n = 0; n < nars.size(); n++) {
        StringSink nar;
        dumpString(fmt("contents %d", n), nar);
        nars[n] = std::move(nar.s);
        auto narHash = hashString(HashAlgorithm::SHA256, nars[n]);
        auto info = ValidPathInfo::makeFromCA(
            *store,
            fmt("object-%d", n),
            FixedOutputInfo{.method = FileIngestionMethod::NixArchive, .hash = narHash, .references = {}},
            narHash);
        info.narSize = nars[n].size();
        paths.emplace_back(
            std::move(info),
            std::make_unique<LambdaSource>([&, n, source = StringSource(nars[n])](char * data, size_t len) mutable {
                if (source.pos == 0) {
                    sawHolder[n] = enclosingLockHolder(p) != nullptr;
                    bothReading.count_down();
                    bothReading.wait();
                }
                return source.read(data, len);
            }));
    }

    EnclosingLocksScope scope(enclosing(p));
    Activity act(*logger, lvlDebug, actUnknown);
    store->addMultipleToStore(std::move(paths), act, NoRepair, NoCheckSigs);

    ASSERT_TRUE(sawHolder[0]);
    ASSERT_TRUE(sawHolder[1]);
}

} // namespace nix
