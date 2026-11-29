#include <gtest/gtest.h>

#include <functional>
#include <latch>
#include <optional>
#include <set>
#include <span>
#include <thread>

#include "nix/store/build-result.hh"
#include "nix/store/dummy-store-impl.hh"
#include "nix/store/globals.hh"
#include "nix/store/pathlocks.hh"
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
        ASSERT_THROW(PathLocks({other, p}), BuildError);
        ASSERT_TRUE(PathLocks().lockPaths({other}, "", false));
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
 * `Store::addMultipleToStore` runs its per-path function on the threads of
 * a pool, the caller's among them. A thread of the pool has no enclosing
 * locks, so the function must bring the caller's to where it adds a path.
 *
 * A path that is valid gets one progress report before the function. At
 * that report the calling thread's own enclosing locks are taken away and
 * the path is made not valid again. So the function adds it, and what the
 * source of that add sees when it is read is what the function brought.
 * One path, one thread: nothing here can wait.
 */
TEST(EnclosingLocks, broughtByThePerPathFunction)
{
    struct AtFirstProgress : Logger
    {
        std::function<void()> first;

        void log(Verbosity, std::string_view) noexcept override {}

        void logEI(const ErrorInfo &) noexcept override {}

        void result(ActivityId, ResultType type, std::span<const Field>) noexcept override
        {
            if (type != resProgress || !first)
                return;
            first();
            first = nullptr;
        }
    } progress;

    initLibStore(false);
    auto config = make_ref<DummyStoreConfig>(DummyStoreConfig::Params{});
    config->readOnly = false;
    auto store = config->openDummyStore();

    StringSource dump{std::string_view("contents")};
    auto path = store->addToStoreFromDump(dump, "object", FileSerialisationMethod::Flat);
    StringSink nar;
    store->narFromPath(path, nar);
    StringSource again{nar.s};

    std::filesystem::path p = "/enclosing-locks-test/p";
    std::set<bool> sawHolder;
    Store::PathsSource paths;
    paths.emplace_back(*store->queryPathInfo(path), std::make_unique<LambdaSource>([&](char * data, size_t len) {
        sawHolder.insert(enclosingLockHolder(p) != nullptr);
        return again.read(data, len);
    }));

    /* In this order each scope ends inside the one before it, also when the add throws. */
    EnclosingLocksScope scope(enclosing(p));
    std::optional<EnclosingLocksScope> none;
    progress.first = [&] {
        none.emplace(nullptr);
        store->contents.erase(path);
        store->clearPathInfoCache();
    };

    Activity act(progress, lvlDebug, actUnknown);
    store->addMultipleToStore(std::move(paths), act, NoRepair, NoCheckSigs);

    /* At every read, and it was read. */
    ASSERT_EQ(sawHolder, std::set<bool>{true});
}

} // namespace nix
