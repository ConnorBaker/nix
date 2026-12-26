#include "unix-derivation-builder-impl.hh"
#include "nix/util/system-error.hh"

namespace nix {

namespace {

struct ExternalDerivationBuilder : UnixDerivationBuilderImpl
{
    ExternalBuilder externalBuilder;

    bool canBuildLocally;

    ExternalDerivationBuilder(
        std::shared_ptr<BuildingStore> store,
        std::shared_ptr<DerivationBuilderCallbacks> miscMethods,
        DerivationBuilderParams params,
        ExternalBuilder externalBuilder,
        bool canBuildLocally)
        : UnixDerivationBuilderImpl(store, miscMethods, std::move(params))
        , externalBuilder(std::move(externalBuilder))
        , canBuildLocally(canBuildLocally)
    {
        experimentalFeatureSettings.require(Xp::ExternalBuilders);
    }

    /**
     * Where `fallbackOutputsUnderOwnRoot()`: the directory
     * `<drv>.chroot` in the store directory. Only this derivation's
     * build uses it, and the program leaves the outputs under it (see
     * `realPathInHost`). Unset otherwise.
     */
    std::optional<AutoDelete> ownRoot;

    bool fallbackOutputsUnderOwnRoot() override
    {
        /* Only a floating derivation (`isFloating`) gets a root, and
           `prepareSandbox()` makes it exactly where this is true: a
           path without the derivation is never told without a root.

           A builder for a Darwin system cannot be given a view of the
           store of its own, so a program that runs it has it write at
           the path it is told. There that path stays the derivation's
           alone. This is a guard on the name of the system; what binds
           a program is in the documentation of `external-builders`. */
        return isFloating() && !drv.platform.ends_with("-darwin");
    }

    std::filesystem::path realPathInHost(const StorePath & p) override
    {
        return ownRoot ? ownRoot->path() / "outputs" / p.to_string() : UnixDerivationBuilderImpl::realPathInHost(p);
    }

    void prepareSandbox() override
    {
        /* Sandboxing (including uid-range support) is the external
           builder's responsibility; don't reject derivations the
           local platform could not sandbox itself. */

        if (fallbackOutputsUnderOwnRoot()) {
            /* The root has the name of a chroot builder's, which the
               garbage collector leaves alone while the derivation is
               being built. The goal holds this derivation's output
               locks, so nothing else is using it.

               The directory itself stays ours, as a chroot builder's
               does: the store directory is writable by the build
               users' group, and a build user that owned an entry of it
               could replace the entry while we resolve paths through
               it. The program gets a subdirectory. It reaches that by
               path, as the build user, so unlike a chroot builder's
               this directory has to be searchable. */
            std::filesystem::path dir = store->toRealPath(drvPath) + ".chroot";
            deletePath(dir);
            ownRoot.emplace(dir);
            createDir(dir, 0711);
            createDir(dir / "outputs", 0700);
            chownToBuilder(dir / "outputs");
        }
    }

    std::filesystem::path tmpDirInSandbox() override
    {
        /* In a sandbox, for determinism, always use the same temporary
           directory. */
        return "/build";
    }

    void setBuildTmpDir() override
    {
        tmpDir = topTmpDir / "build";
        createDir(tmpDir, 0700);
    }

    void startChild() override
    {
        auto json = nlohmann::json::object();

        /* Version 2: the program must leave an output at its
           `hostOutputs` path, which is not where `outputs`, the path
           the builder must see, is in the store directory. Only such
           builds are version 2, so that a program that knows version 1
           keeps running what it runs today and refuses the rest. */
        json.emplace("version", ownRoot ? 2 : 1);
        json.emplace("builder", drv.builder);
        json.emplace("drvPath", store->printStorePath(drvPath));
        {
            auto l = nlohmann::json::array();
            for (auto & i : drv.args)
                l.push_back(rewriteStrings(i, inputRewrites));
            json.emplace("args", std::move(l));
        }
        {
            auto j = nlohmann::json::object();
            for (auto & [name, value] : env)
                j.emplace(name, rewriteStrings(value, inputRewrites));
            json.emplace("env", std::move(j));
        }
        json.emplace("topTmpDir", topTmpDir.native());
        json.emplace("tmpDir", tmpDir.native());
        json.emplace("tmpDirInSandbox", tmpDirInSandbox().native());
        json.emplace("storeDir", store->storeDir);
        json.emplace("realStoreDir", store->getRealStoreDir().native());
        json.emplace("system", drv.platform);
        json.emplace("timeout", settings.getWorkerSettings().buildTimeout.get());
        json.emplace("maxSilentTime", settings.getWorkerSettings().maxSilentTime.get());
        /* Whether Nix builds the derivation itself if this builder
           declines it (exits with `externalBuilderDeclinedExitCode`). */
        json.emplace("canBuildLocally", canBuildLocally);
        if (auto & client = settings.getLocalSettings().buildClient.get(); !client.empty())
            json.emplace("client", client);
        json.emplace("sandboxed", derivationType.isSandboxed());
        {
            auto l = nlohmann::json::array();
            for (auto & i : inputPaths)
                l.push_back(store->printStorePath(i));
            json.emplace("inputPaths", std::move(l));
        }
        {
            auto l = nlohmann::json::object();
            for (auto & i : scratchOutputs)
                l.emplace(i.first, store->printStorePath(i.second));
            json.emplace("outputs", std::move(l));
        }
        {
            auto l = nlohmann::json::object();
            for (auto & i : scratchOutputs)
                l.emplace(i.first, realPathInHost(i.second).native());
            json.emplace("hostOutputs", std::move(l));
        }

        // TODO(cole-h): writing this to stdin is too much effort right now, if we want to revisit
        // that, see this comment by Eelco about how to make it not suck:
        // https://github.com/DeterminateSystems/nix-src/pull/141#discussion_r2205493257
        auto jsonFile = std::filesystem::path{topTmpDir} / "build.json";
        writeFile(jsonFile, json.dump());

        /* What `openSlave`, `commonChildInit` and `setUser` did in a forked
           child, prepared here: a fork of this process must not allocate. */
        SpawnOptions options{
            .program = externalBuilder.program,
            .lookupPath = false,
            .args = OsStrings(externalBuilder.args.begin(), externalBuilder.args.end()),
            .chdir = tmpDir,
            .setSid = true,
            .restoreMounts = false,
        };
        options.args.push_back(jsonFile.native());
        if (buildUser) {
            options.uid = buildUser->getUID();
            options.gid = buildUser->getGID();
            options.supplementaryGroups = buildUser->getSupplementaryGIDs();
        }

        chownToBuilder(topTmpDir);

        auto slave = openRawSlave();
        auto devNull = openNullFD();

        auto fds = std::to_array<FdRedirection>({
            {.from = devNull.get(), .to = STDIN_FILENO},
            {.from = slave.get(), .to = STDOUT_FILENO},
            {.from = slave.get(), .to = STDERR_FILENO},
        });

        debug("executing external builder: %s %s", PathFmt(options.program), concatStringsSep(" ", options.args));
        pid = spawnProgram(options, fds);
    }

    SingleDrvOutputs registerOutputs(LocalStore & localStore) override
    {
        auto resultJsonPath = topTmpDir / "result.json";
        if (pathExists(resultJsonPath)) {
            auto result = nlohmann::json::parse(readFile(resultJsonPath));
            auto added = result.find("addedPaths");
            if (added != result.end() && added->is_array()) {
                std::promise<void> done;
                done.set_value();
                auto ready = done.get_future().share();
                auto state = state_.lock();
                for (auto & p : *added)
                    state->addedPaths.emplace(store->parseStorePath(p.get<std::string>()), ready);
            }
        }
        return DerivationBuilderImpl::registerOutputs(localStore);
    }
};

} // namespace

DerivationBuilderUnique makeExternalDerivationBuilder(
    std::shared_ptr<BuildingStore> store,
    std::shared_ptr<DerivationBuilderCallbacks> miscMethods,
    DerivationBuilderParams params,
    const ExternalBuilder & handler,
    bool canBuildLocally)
{
    return DerivationBuilderUnique(
        new ExternalDerivationBuilder(store, miscMethods, std::move(params), handler, canBuildLocally));
}

} // namespace nix
