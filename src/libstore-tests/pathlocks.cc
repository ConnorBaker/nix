#include <gtest/gtest.h>

#include "nix/store/pathlocks.hh"
#include "nix/util/file-system.hh"
#include "nix/util/tests/result.hh"

#ifndef _WIN32
#  include "nix/util/file-system-at.hh"
#  include "nix/util/processes.hh"
#  include "nix/util/system-error.hh"

#  include <sys/resource.h>
#endif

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

#ifndef _WIN32 /* A child process has no copy of a lock file's handle on Windows. */

namespace {

/**
 * A child process that has a copy of every descriptor this process had
 * open when the child was made, and keeps them: what a child forked by
 * another thread is until it closes them or execs. It ends when this
 * object is destroyed, or when this process dies.
 */
struct ChildWithCopies
{
    Pipe pipe;
    Pid pid;

    ChildWithCopies()
    {
        pipe.create();
        pid = startProcess([&] {
            pipe.writeSide.close();
            char c;
            /* Until every write side is closed. */
            [[maybe_unused]] auto n = ::read(pipe.readSide.get(), &c, 1);
        });
    }
};

/**
 * No take in these tests waits: one that does not succeed at once has
 * failed.
 */
class PathLocksTest : public LockFileTest
{
protected:
    std::filesystem::path path;

    void SetUp() override
    {
        LockFileTest::SetUp();
        path = tmpDir / "path";
        /* So that `open()` opens the file `PathLocks` locks for `path`. */
        lockPath = tmpDir / "path.lock";
    }

    /**
     * Whether the lock on `path` can be taken (it is released again).
     */
    bool isFree()
    {
        return PathLocks().lockPaths({path}, "", false);
    }

    bool isFreeForAnotherProcess()
    {
        Pid pid = startProcess([&] { _exit(isFree() ? 0 : 1); });
        return statusOk(pid.wait());
    }
};

} // namespace

/**
 * Closing its descriptor does not release a lock while a child process
 * has a copy of the descriptor. `unlock()` must.
 */
TEST_F(PathLocksTest, unlockReleasesDespiteCopies)
{
    PathLocks locks;
    ASSERT_TRUE(locks.lockPaths({path}, "", false));
    ChildWithCopies child;

    locks.unlock();

    ASSERT_TRUE(isFree());
    ASSERT_TRUE(isFreeForAnotherProcess());
}

/**
 * The same when the lock file is deleted. Whoever waited for the lock
 * has the deleted file open: it gets the lock on that file, sees that the
 * file is stale, and takes the lock on a new file.
 */
TEST_F(PathLocksTest, deletedLockIsReleasedAndStaleDespiteCopies)
{
    PathLocks locks;
    ASSERT_TRUE(locks.lockPaths({path}, "", false));
    auto waiter = open();
    ChildWithCopies child;

    locks.setDeletion(true);
    locks.unlock();

    ASSERT_TRUE(lockFile(waiter.get(), ltWrite, false));
    ASSERT_NE(getFileSize(waiter.get()), 0u);
    ASSERT_FALSE(pathExists(lockPath));
    PathLocks retry;
    ASSERT_TRUE(retry.lockPaths({path}, "", false));
}

/**
 * A deleted lock file is marked as stale before its lock is released:
 * otherwise a waiter could take it for the live one. To see the order,
 * make the mark fail. The lock must then still be held.
 */
TEST_F(PathLocksTest, deletedLockIsNotReleasedBeforeItIsStale)
{
    PathLocks locks;
    ASSERT_TRUE(locks.lockPaths({path}, "", false));
    auto waiter = open();
    locks.setDeletion(true);

    /* In a child, to not affect the test runner process. The child's
       descriptor is a copy of ours, so what it releases is released. */
    Pid pid = startProcess([&] {
        struct rlimit noFileSize = {0, 0};
        if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR || setrlimit(RLIMIT_FSIZE, &noFileSize) == -1)
            _exit(2);
        try {
            locks.unlock();
        } catch (SystemError & e) {
            _exit(e.is(std::errc::file_too_large) ? 0 : 3);
        }
        _exit(1);
    });
    ASSERT_TRUE(statusOk(pid.wait()));

    ASSERT_FALSE(lockFile(waiter.get(), ltWrite, false));
}

/**
 * A lock that is not released stays held, whatever becomes of a child
 * process with a copy of its descriptor.
 */
TEST_F(PathLocksTest, lockStaysHeldDespiteCopies)
{
    PathLocks locks;
    ASSERT_TRUE(locks.lockPaths({path}, "", false));
    {
        ChildWithCopies child;
        ASSERT_FALSE(isFree());
        ASSERT_FALSE(isFreeForAnotherProcess());
    }
    ASSERT_FALSE(isFree());
}

/**
 * When releasing a lock fails, `unlock()` goes on to close the
 * descriptor, which is all it did before: it does not throw, and it is
 * done with the lock.
 */
TEST_F(PathLocksTest, failedReleaseIsIgnored)
{
    /* The descriptor that `lockPaths()` is about to open: the lowest
       free one. */
    int fd = open().release();
    ASSERT_EQ(::close(fd), 0);
    PathLocks locks;
    ASSERT_TRUE(locks.lockPaths({path}, "", false));
    ASSERT_EQ(fstat(fd).st_ino, lstat(lockPath).st_ino);

    /* Releasing a closed descriptor fails, and so does closing it. */
    ASSERT_EQ(::close(fd), 0);
    ASSERT_NO_THROW(locks.unlock());

    /* It is done with the lock all the same, and can take it again. */
    ASSERT_TRUE(locks.lockPaths({path}, "", false));
}

#endif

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

} // namespace nix
