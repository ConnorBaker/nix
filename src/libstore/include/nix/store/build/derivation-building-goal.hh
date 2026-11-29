#pragma once
///@file

#include "nix/store/derivations.hh"
#include "nix/store/local-store.hh"
#include "nix/store/derivation/structured-attrs.hh"
#include "nix/store/derivation/options.hh"
#include "nix/store/build/derivation-building-misc.hh"
#include "nix/store/store-api.hh"
#include "nix/store/pathlocks.hh"
#include "nix/store/build/goal.hh"
#include "nix/store/build/build-log.hh"

namespace nix {

using std::map;

struct BuilderFailureError;
struct ExternalBuilder;
#ifndef _WIN32 // TODO enable build hook on Windows
struct HookInstance;
struct DerivationBuilder;
#endif

typedef enum { rpAccept, rpDecline, rpPostpone } HookReply;

/**
 * A goal for building a derivation. Substitution, (or any other method of
 * obtaining the outputs) will not be attempted, so it is the calling goal's
 * responsibility to try to substitute first.
 */
struct DerivationBuildingGoal : public Goal
{
    friend class Worker;

    /**
     * @param drv The derivation to build, with the outputs of its input
     * derivations already added to its input sources.
     */
    DerivationBuildingGoal(
        const StorePath & drvPath, ref<const BasicDerivation> drv, Worker & worker, BuildMode buildMode);
    ~DerivationBuildingGoal();

private:

    /** The path of the derivation. */
    const StorePath drvPath;

    /**
     * The derivation to build.
     */
    const ref<const BasicDerivation> drv;

    /**
     * The remainder is state held during the build.
     */

    const BuildMode buildMode;

    std::unique_ptr<MaintainCount<uint64_t>> mcRunningBuilds;

    std::string key() override;

    struct LocalBuildCapability
    {
        LocalStore & localStore;
        const ExternalBuilder * externalBuilder;
    };

    /**
     * The states.
     */
    using Result = decltype(BuildResult::inner);

    struct NeedsSlot
    {};

    using LocalBuildOutcome = std::variant<Result, NeedsSlot>;

    Co<ExitCode> init();
    Co<void> realiseInputs();
    Co<Result> tryToBuild();
    /**
     * The build hook that this goal has taken from the worker: one that
     * has accepted the build, or that is connecting to a machine.
     */
    struct AcceptedHook;

    Co<Result> buildWithHook(
        AcceptedHook & accepted,
        const StorePathSet & inputPaths,
        std::map<std::string, InitialOutput> & initialOutputs,
        PathLocks outputLocks);
    Co<LocalBuildOutcome> buildLocally(
        LocalBuildCapability localBuildCap,
        const StorePathSet & inputPaths,
        std::map<std::string, InitialOutput> & initialOutputs,
        const DerivationOptions<StorePath> & drvOptions,
        const std::set<std::filesystem::path> & lockFiles,
        PathLocks outputLocks);

    /**
     * Would this Nix build the derivation itself? Its platform must be
     * this system's (or an extra platform, or builtin), this store must
     * have every system feature it requires, and max-jobs must be
     * nonzero. Nix falls back to a local build when an external builder
     * declines exactly when this holds, and tells the external builder
     * its value in build.json.
     */
    bool canBuildLocally(const DerivationOptions<StorePath> & drvOptions);

    /**
     * Is the build hook willing to perform the build? If so, `accepted`
     * is that hook.
     */
    Co<HookReply> tryBuildHook(const DerivationOptions<StorePath> & drvOptions, AcceptedHook & accepted);

    BuildError logLimitExceeded();

    /**
     * Wrappers around the corresponding Store methods that first consult the
     * derivation.  This is currently needed because when there is no drv file
     * there also is no DB entry.
     */
    std::map<std::string, std::optional<StorePath>> queryPartialDerivationOutputMap();

    /**
     * Update 'initialOutputs' to determine the current status of the
     * outputs of the derivation. Also returns a Boolean denoting
     * whether all outputs are valid and non-corrupt, and a
     * 'SingleDrvOutputs' structure containing the valid outputs.
     */
    std::pair<bool, SingleDrvOutputs> checkPathValidity(std::map<std::string, InitialOutput> & initialOutputs);

    BuildError fixupBuilderFailureErrorMessage(BuilderFailureError msg, BuildLog & buildLog);

    JobCategory jobCategory() const override
    {
        return JobCategory::Build;
    };
};

} // namespace nix
