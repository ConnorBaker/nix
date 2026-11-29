#pragma once
///@file

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>

#include "nix/util/file-descriptor.hh"

namespace nix {

/**
 * The output locks held by the builds that enclose the current thread's
 * store connection, each with the derivation of the build that holds it.
 * Such a build keeps its locks until this thread's work is done, so
 * waiting for one of them would never end. A thread that does part of
 * this thread's work must be given them, in a scope of its own.
 */
using EnclosingLocks = std::shared_ptr<const std::map<std::filesystem::path, std::string>>;

EnclosingLocks getEnclosingLocks();

struct EnclosingLocksScope
{
    explicit EnclosingLocksScope(EnclosingLocks locks);
    ~EnclosingLocksScope();
    EnclosingLocksScope(const EnclosingLocksScope &) = delete;
private:
    EnclosingLocks previous;
};

/**
 * The holder of the lock on `path`, if it is one of the enclosing locks.
 */
const std::string * enclosingLockHolder(const std::filesystem::path & path);

/**
 * Throws a `BuildError` if one of `paths` has an enclosing lock. For a
 * wait for locks, before the first of them is taken.
 */
void refuseEnclosingLocks(const std::set<std::filesystem::path> & paths);

/**
 * Store paths whose lock the caller already holds, so must not take again.
 * Each one's mutex serialises the caller's own threads instead.
 */
using HeldLocks = std::map<std::string, std::mutex>;

/**
 * Open (possibly create) a lock file and return the file descriptor.
 * -1 is returned if create is false and the lock could not be opened
 * because it doesn't exist.  Any other error throws an exception.
 */
AutoCloseFD openLockFile(const std::filesystem::path & path, bool create);

/**
 * Delete an open lock file.
 */
void deleteLockFile(const std::filesystem::path & path, Descriptor desc);

enum LockType { ltRead, ltWrite, ltNone };

bool lockFile(Descriptor desc, LockType lockType, bool wait);

class PathLocks
{
private:
    typedef std::pair<Descriptor, std::filesystem::path> FDPair;
    std::list<FDPair> fds;
    bool deletePaths;

public:
    PathLocks();
    PathLocks(const std::set<std::filesystem::path> & paths, const std::string & waitMsg = "");

    PathLocks(PathLocks && other) noexcept
        : fds(std::exchange(other.fds, {}))
        , deletePaths(other.deletePaths)
    {
    }

    PathLocks & operator=(PathLocks && other) noexcept
    {
        fds = std::exchange(other.fds, {});
        deletePaths = other.deletePaths;
        return *this;
    }

    PathLocks(const PathLocks &) = delete;
    PathLocks & operator=(const PathLocks &) = delete;
    bool lockPaths(const std::set<std::filesystem::path> & _paths, const std::string & waitMsg = "", bool wait = true);
    ~PathLocks();
    void unlock();
    void setDeletion(bool deletePaths);
};

struct FdLock
{
    Descriptor desc;
    bool acquired = false;

    FdLock(Descriptor desc, LockType lockType, bool wait, std::string_view waitMsg);
    FdLock(const FdLock &) = delete;
    FdLock & operator=(const FdLock &) = delete;
    FdLock(FdLock &&) = delete;
    FdLock & operator=(FdLock &&) = delete;

    ~FdLock()
    {
        if (acquired)
            lockFile(desc, ltNone, false);
    }
};

} // namespace nix
