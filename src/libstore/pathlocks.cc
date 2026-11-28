#include "nix/store/pathlocks.hh"
#include "nix/store/build-result.hh"
#include "nix/util/util.hh"

#include <cerrno>
#include <cstdlib>

namespace nix {

static thread_local EnclosingLocks enclosingLocks;

EnclosingLocks getEnclosingLocks()
{
    return enclosingLocks;
}

EnclosingLocksScope::EnclosingLocksScope(EnclosingLocks locks)
    : previous(std::exchange(enclosingLocks, std::move(locks)))
{
}

EnclosingLocksScope::~EnclosingLocksScope()
{
    enclosingLocks = std::move(previous);
}

const std::string * enclosingLockHolder(const std::filesystem::path & path)
{
    return enclosingLocks ? get(*enclosingLocks, path) : nullptr;
}

void refuseEnclosingLocks(const std::set<std::filesystem::path> & paths)
{
    for (auto & path : paths)
        if (auto * holder = enclosingLockHolder(path))
            throw BuildError(
                BuildResult::Failure::InputRejected,
                "cannot wait for the lock on '%s': it is held by the build of '%s', "
                "and this request was made from inside that build",
                path.string(),
                *holder);
}

PathLocks::PathLocks()
    : deletePaths(false)
{
}

PathLocks::PathLocks(const std::set<std::filesystem::path> & paths, const std::string & waitMsg)
    : deletePaths(false)
{
    lockPaths(paths, waitMsg);
}

PathLocks::~PathLocks()
{
    try {
        unlock();
    } catch (...) {
        ignoreExceptionInDestructor();
    }
}

void PathLocks::setDeletion(bool deletePaths)
{
    this->deletePaths = deletePaths;
}

} // namespace nix
