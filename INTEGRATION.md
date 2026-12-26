# The `integration` branch

This branch is upstream `master` with a set of fix and feature branches
merged into it, one `git merge --no-ff` per branch, in the order below. It
is what we build and run; it is not meant to go upstream as a whole. Each
merged branch is its own unit and goes upstream (or not) on its own.

Until 2026-11-21, when a source branch or `master` moved, this branch was
rebuilt from scratch (a fresh `master`, then the same merges with the new
heads) and force-pushed. Since 2026-11-23 the existing merges are kept,
because deployed and pinned revisions contain them: a newer `master` comes
in as a "Merge upstream master <sha>" merge, and a new branch, or a newer
head of a merged branch, as one more `--no-ff` merge after it, so the
branch only moves forward. Every conflict a merge resolved is described in
that merge commit's message.

Base `master` commit: `6965392507e19998de706aa15e514f81e9b7ce11`

Merged `master` commit: `db565067731f12222be32699b46450c43d104cf6`

## Merged branches

| Merge order | Branch | Head sha merged | Description | Upstream PR/issue | Stacked on |
| --- | --- | --- | --- | --- | --- |
| 1 | `nix-fix/ldso-self-exe` | `7aac5e3f3c2ec55b8e7145b4ec7898d1c1c9a34e` | Find and re-run the program, not the dynamic loader, when Nix is started through `ld.so` |  |  |
| 2 | `nix-fix/fork-safety` | `ca173f4d611e98f3053a55289d69da0f4ba88082` | Start build children, the external builder, the pager and the recursive-Nix bind helper without allocating after `fork` (`spawnProgram`, fresh exec of Nix); Linux build children are forked by one fresh exec of Nix (the former `nix-fix/fork-safety-server`, folded in). Also: `spawnProgram` sets supplementary groups before the gid, sets `PR_SET_PDEATHSIG` after the uid/gid change and exits if the parent already died; `killUser`'s child reports failure with `_exit(errno)`; killing a build child also kills its pid; the build spec reaches the child over a socket only once Nix holds its pid, and a child the server started but did not report sends its pid back and is reaped; only EPIPE/ECONNRESET count as the server going away (once retried); the server's stdout is `/dev/null`; interrupts stop the reply wait and the reap; the external builder gets only stdin, stdout and stderr (other fds are closed); with `$PAGER` set only `sh -c $PAGER` is tried; tests: `build-child-faults.sh` (LD_PRELOAD shim), unit tests, VM test `spawn-program-root`; release note `build-child.md` |  | `nix-fix/ldso-self-exe` |
| 3 | `nix-fix/builddrv-repair` | `8c7aa713d4dcb6c95af9261a5227b57fb4c1bd9e` | Daemon: disallow unprivileged repair in `BuildDerivation` |  |  |
| 4 | `nix-fix/h1-build-traces` | `4b4aa8bcc25ed147ba43e7bf7ebc657dda27bae5` | Register the build traces of a whole build together, a rebuild's replacing the recorded ones; build-remote copies back the wanted outputs and registers all of them. Also: a remote result not known to be one whole build is registered as `TracesOf::MaybeMixed` (refused when it would mix builds); a consumer realises each input derivation's wanted outputs with one goal; `--check` of builder-rpc-v0 submitted outputs compares with the recorded trace instead of registering; the local-overlay store copies a lower trace up only when the upper store has none; the delete hint names a user that may write the store | Fixes NixOS/nix#15649; an alternative to NixOS/nix#16476 and NixOS/nix#16477 (same issue; those replace stale traces one at a time) | `nix-fix/builddrv-repair` |
| 5 | `nix-fix/replace-valid-path` | `2cae7e43048e3e87d9191c61181fc43fd375e1c4` | Put `replaceValidPath()`'s temporary path next to the path (also in h1-build-traces; adds `tests/functional/ca/repair.sh`) |  |  |
| 6 | `nix-fix/overlay-store-reference` | `4b81373c8eb490ecb49ccfdf78370f3bf7d939cd` | Keep the settings in a local-overlay store's reference (also in h1-build-traces) |  |  |
| 7 | `nix-fix/bt-star` | `f7346c2ce116396881e1e4a8ca8005957f7976ae` | `nix store build-trace delete` accepts `<drv>^<output>,<output>` |  |  |
| 8 | `nix-fix/extbuilder` | `e16c42b44c2dd43548a69818741115ace889dbfc` | Reject invalid submitted output paths; check a fixed output's content-addressing method |  |  |
| 9 | `nix-fix/u98-storepath` | `20102598ebe4eba95c93ec2c8beb51a92e21074b` | Copy store paths the eval store lacks from the build store; tests that a substituter is tried first, an unsigned copy is refused, and an input-addressed path's closure is copied |  |  |
| 10 | `nix-fix/append-plugin-files` | `cd3b47cac839676321f3fede51377cbb61e85317` | Make path list and set settings appendable; since upstream a098d2f678 (in the merged `master` a347df065a) upstream declares these specialisations itself, so the branch's declarations of them are superseded (see the merge of that `master` below) |  |  |
| 11 | `nix-fix/kv-newline` | `002134995e1eb0b98f8b64ca2d7f986860d02ee4` | Write the `builders` setting on one line; report a setting value with a newline instead of asserting | Fixes a regression from NixOS/nix#16659 |  |
| 12 | `nix-fix/findfile-restricted` | `2e5224e855da3a223299ace73a1fba8aa7143171` | Check `findFile` URLs before downloading; restrict `flake:` lookup path entries from Nix code |  |  |
| 13 | `integ/eval-store` | `6b7a52a4d932507c64002568114eb138cbbd59ce` | Separate evaluation store: `eval-store` setting; read derivations from it; build from it (repl, bundle, flake check, build hook) | Build hook part fixes NixOS/nix#13179 | `nix-fix/u98-storepath` |
| 14 | `integ/build-remote-closure` | `b14e11c99a7a4d9c8afe16e65e09108f9395f6a4` | build-remote copies output closures back, for recursive-Nix builds |  |  |
| 15 | `integ/external-builders` | `a1567615fff688c2ac43bf7006b83bfd260fb58b` | External builders (for Tribuchet): decline fallback and `canBuildLocally`, uid-range, recursive Nix, timeouts; a `build-client` setting, written into an external build's `build.json` as `client` (set by a trusted daemon client; an untrusted client's override is refused) |  |  |
| 16 | `nix-fix/build-remote-upload-lock` | `326f70eaa9448df61704ad1dccd5afd62c133dba` | build-remote locks uploads per (machine, path) instead of per machine; the validity query (and substitution on the remote) runs unlocked, so hooks uploading different paths, or nothing, do not wait for each other |  |  |
| 17 | `nix-fix/query-missing-eval-store` | `d448fa946657980ca8207ee53fa300df6042a383` | queryMissing asks about validity in batches, one request per level against a daemon without CA derivations; printMissing sorts in the evaluation store when that has all the derivations |  | `integ/eval-store` |
| 18 | `nix-fix/dyn-drv-ia-nested` | `c5d2375a8c9051630e6ab118df8c7bb49283b8ea` | resolveDerivedPath reports a derivation that is itself an output and not valid as missing before reading it (an input-addressed producer not built yet, or a .drv collected while its realisation was kept); with the unit test of the upstream fix (df5461aa17) and functional tests for the input-addressed case and for collected .drv files (two and three layers, a CA consumer, getContext) | Same bug as NixOS/nix#16459 (open), whose check on the resolved output breaks getContext after collection |  |
| 19 | `derived-path-legacy-separators` | `4aa6ddd2defe315f92329f1cbb1cb6bebf653d40` | Print every layer of a derived path's legacy (worker protocol) form with `!`, and also parse the older form with `^` after the innermost derivation, so paths with two or more dynamic layers reach the daemon and come back, also with older daemons; separately, `build-built-drv.sh` compares real output paths | Draft NixOS/nix#16856; re-enables the property test disabled in NixOS/nix#12619 |  |
| 20 | `nix-fix/output-name-check` | `ec7add763abf7c1a4e1cb0690383670103af2437` | Check output names as store path names in derivations, the inner layers of deriving paths, `derivationStrict`, `builtins.outputOf` and `builtins.appendContext` (on bada5b254b) |  |  |
| 21 | `nix-fix/extbuilder-drvpath` | `ff7f82428a81bf606feb60126be24438a1e64642` | External builders: `drvPath` in `build.json`, naming the derivation being built (restored; see below) |  |  |
| 22 | `nix-fix/ca-drv-foreign-path` | `78e934a36b2f5c43c0070af5852438f7f905967a` | Build a derivation read from a foreign path under its own path, after obtaining its inputs (on bada5b254b) |  |  |
| 23 | `inputs-from-after-all-flags` | `6710deaf2651b9e351bd875af4d0424782d3270f` | `--inputs-from` takes effect after all flags are parsed and the plugins are loaded, so flags after it (such as `--eval-store`) apply and a plugin's store types can be used | Draft NixOS/nix#16857 |  |
| 24 | `nix-fix/release-evaluator` | `636063591c3a24cc127f47aa3b74b7d4ec25d0df` | `nix build` lets the evaluator go before it waits on builds: it drops its installables and `EvalState`, zeroes 64 KiB of dead stack below the caller, then collects and unmaps free GC pages until two collections in a row change neither count; tests `build-release-evaluator.sh` and unit tests (`collectUntilStable`, stale stack pointers) |  |  |
| 25 | `nix-fix/build-remote-substitutes` | `de424e280b47900ae2458d9cb7682cfa89acb61c` | Test only: with `builders-use-substitutes` a machine substitutes a build's inputs from its own substituters, over ssh:// and ssh-ng://, whether or not its daemon trusts the machine's user; an upload of the input is made to fail, so substitution is what passes |  |  |
| 26 | `nix-fix/client-store-setting` | `4cf9353caeedce82d6fa666c6583951da786f611` | A client does not send its `store` setting to the daemon, whose build hook otherwise opened it and, with `--store daemon`, waited forever for the output lock its own build held; test `build-remote-store-setting.sh` |  |  |
| 27 | `nix-fix/client-store-setting` | `121bf01f5c54b4f2ff678b6a34c74af10e433eb2` | The branch's next commit (its parent is 4cf9353cae, merged as row 26; in this branch's history it is merged after the merge of upstream `master` 96084b82ab): the daemon ignores a `store` setting sent by any client (older clients still send it), as it ignores a client's experimental features; the test speaks the protocol as such a client |  |  |
| 28 | `nix-fix/release-evaluator` | `77253d340c5cc13927962fd932fa67e224ed4f8e` | The branch's next commit (its parent is 636063591c, merged as row 24): `build-release-evaluator.sh` is skipped on NixOS (`TODO_NixOS`), where its `clearStore` aborts and the test daemon's sandbox hides the `$TEST_ROOT` files its builder signals through |  |  |
| 29 | `nix-fix/builddrv-repair` | `82ce79f89f3fd780a4ee5342d986083fd56986fd` | The branch's next commit (its parent is 8c7aa713d4, merged as row 3): its `daemon.cc` test names gtest's matchers `::testing::…`, since a test including `nix/util/tests/gmock-matchers.hh` (which declares `nix::testing`) ahead of it in libstore-tests' unity translation unit, as upstream's `buildenv.cc` does from a347df065a, makes `testing::` name that namespace |  |  |
| 30 | `builder-exit-ends-build` | `f840f97c988c079e307afee8190d1f7f052fa2ed` | Wait for the builder to exit instead of killing it when its log reaches EOF (a builder that closes stdout/stderr and then exits, e.g. a script ending in a coreutils program, no longer fails with signal 9); Linux only, through a pidfd the worker polls with the log (`ChildExited`); without `pidfd_open()` the build still ends at log EOF; `nix -v --version` lists `wait-for-builder-exit`; tests `builder-exit.sh`, `external-builders.sh` (an external builder that closes its output and keeps working), `timeout.sh` (`closeLog` now times out under `--max-silent-time`), `nix-functional-tests-run-without-pidfd` (`builder-exit.sh`, `external-builders.sh` and `timeout.sh` without `pidfd_open()`), `openExitDescriptor` unit tests; release note `builder-exit.md`. Based on upstream `master` a347df065a, hence the merge of that `master` before it | Upstream issue 2176 of NixOS/nix (open); PR not yet opened |  |
| 31 | `nix-fix/mimalloc-thp-advice` | `36b7c88f026378ac0f0dfdf494b218be8c5cfbbe` | Build mimalloc with the C define `MI_NO_THP`, so it no longer advises its arenas with `madvise(MADV_HUGEPAGE)`, whose page faults compact and reclaim memory synchronously where `transparent_hugepage/defrag` is `madvise`; `allow_thp` keeps its default, so no `prctl(PR_SET_THP_DISABLE)` reaches the processes Nix starts; NixOS test `mimalloc-thp-advice` (a guest with `transparent_hugepage=madvise`) |  |  |
| 32 | `nix-fix/fod-own-output-lock` | `b331d8f1531f0f74533ef46b8c85ebd28bde7a6d` | A fixed-output derivation whose builder adds its own output path through recursive Nix or builder-rpc-v0 no longer waits forever for the output lock its build goal holds: the builder records the outputs the goal locked, the restricted store passes them to `LocalStore::addToStore`, `addToStoreFromDump` and the scanning add, and for those paths `LocalStore` takes a mutex of that build instead of the file lock (`HeldLocks`; the build hook's `locksHeld` uses the same mechanism). This removed the hang only: with this row alone, under build users such an output was rejected for its ownership, and in a Linux sandbox without them the build failed with a misleading hash mismatch. Row 54 changes both, the first by reading only (see "Merge 54, not run by anyone" under Known state). Test `fixed-add-own-output.sh` (on 3705f35ddc) |  |  |
| 33 | `eval-store-copy-from-build-store` | `2e385bdf570fe903b6e293334b1c4edd3683e119` | The newer head of the change row 9 merged (`nix-fix/u98-storepath` 20102598eb), rewritten on upstream 4e458b037a as the head of its upstream pull request: `EvalState::ensurePath` registers the temporary root in the build store and checks that the build store has the path whenever substituting into the eval store failed (no early return when the eval store is the build store), and throws a failing copy's error instead of adding it to the substitution error as a trace; `eval-store.sh` also covers `builtins.fetchTarball`, checks that a path neither store has fails without an attempt to copy it, and that the refused unsigned copy's error is the one shown below several stack frames without `--show-trace`; release note `eval-store-copy-from-build-store.md` | Draft pull request 16855 of NixOS/nix |  |
| 34 | `nix-fix/query-missing-realisations` | `e19cec45d0275ad8ceca1f0e7852b08e0e293799` | `queryMissing` asks the substituters for the realisation of an output whose path is not known in advance (e.g. of a floating content-addressed derivation) with the callback form of `queryRealisation`, awaited, instead of the blocking one, so the lookups of different derivations overlap instead of running one after the other; a derivation wanted with two sets of outputs now sends two requests for the same realisation, and when several lookups fail the error is that of the first to fail. Test `query-missing-realisations.cc` in libstore-tests, a network test: an HTTP binary cache that answers no lookup until four wait at once. On upstream `master` 6fa1defb4d |  |  |
| 35 | `nix-fix/locks-after-build-slot` | `3a048b37c9df19d8098a5ef1ae5b5e59babc8610` | A build goal takes its output locks only once a build slot is free: `tryHookLoop` returns at once when the hook can only decline and a local build is possible, `tryBuildLocally` waits for a slot before it locks unless `max-jobs` is 0, and `buildLocally` no longer yields on entry. Outcomes are unchanged; three derivations built one at a time take their locks 4 times instead of 12. Tests in `build.sh` and `external-builders.sh` count the "trying to build" rounds. On upstream `master` 6fa1defb4d |  |  |
| 36 | `nix-fix/builder-setup-in-worker-loop` | `f015f7b15f4331cd374c15cf1dbf49e12e279995` | The worker no longer blocks while a builder sets up its environment (e.g. the sandbox): `startBuild` returns at once and the build goal passes the builder's output to `processSetupOutput` until the `\2` line, so other goals run meanwhile; the build gets its timeouts and is shown as started only once the setup is done, and a failed sandbox helper's error is read from the builder's output. Tests in `external-builders.sh`: two builders that each finish starting only when the other has started, a builder that cannot be started, a setup error longer than one read, a builder that exits before `\2`. On upstream `master` 6fa1defb4d |  |  |
| 37 | `nix-fix/fork-safety` | `48c26b6fbf2431d40cb9f30673ff3c57938cd818` | The branch's next two commits (their parent is ca173f4d61, merged as row 2): `spawnBuildChild` checks for an interrupt once the callback that ends its wait for the build child server's reply is registered, where an interrupt taken between the request and the registration was lost (a fault in the test's shim puts one there); and `build-child-faults.sh` loses its `timeout`s and poll counts, starts nix-build through `setpriv --pdeathsig KILL`, so that a Nix that hangs dies with the test's shell, and requires an interrupted Nix to exit with status 1 |  |  |
| 38 | `nix-fix/build-hook-handshake` | `70390d8cbe857f8c76e00ca047d72fcf2c95239f` | Nix no longer waits, on the one thread that runs every goal, while a build hook connects to its machine: `nix __build-remote` writes the log message `@nix {"action":"connecting"}` once it holds a build slot and before it connects; on that message the goal takes the hook from the worker, which starts the next goal's hook, and waits for the rest of the answer as child events (`tryBuildHook` is a coroutine and hands the hook, the machine's name and what it read past the name to `buildWithHook` in an `AcceptedHook`). A hook that then cannot connect goes back to the worker, so the next goal asks a hook that knows the machine. The hook does not say it when a machine it may connect to for the derivation is an ssh one (`ssh://`, `ssh-ng://`, `mounted-ssh-ng://`, a bare host name), because sshd refuses connections while too many are unauthenticated (`MaxStartups`): for such machines, and for a hook that never says it (an older or a custom one), the goal blocks up to the answer and the machine's name as before. A goal of an older Nix ignores the message. And: a goal whose hook has finished a build on another machine, or whose accepted hook is destroyed, wakes one of the goals that wait for a while (the first in the set's order), so a goal the hook postponed asks again when a slot frees up and not only after `build-poll-interval`. Test `build-hook-waiting.sh`. On upstream `master` 6fa1defb4d | Upstream issue 3651 of NixOS/nix (closed as stale; its reporter's machine is an ssh one, a kind this change leaves as it was); no pull request |  |
| 39 | `nix-fix/filename-literal-ubsan` | `f3882b79f68ef76d399db95517d0a9f37cd67dcb` | With GCC and `-fsanitize=undefined`, `nix-util-tests` did not compile: the check of a `"..."_filename` literal looked for `/` and NUL with `std::string_view::contains`, which tests a pointer against null, and for a literal that has one of them GCC does not take that test as a constant expression there, so the two `static_assert`s of `src/libutil-tests/filename.cc` on such literals were errors. At compile time the check now looks for the character with a loop; at run time nothing changes. The VM test of row 2, `tests/nixos/spawn-program-root.nix`, builds those unit tests with ASan and UBSan and needs this |  |  |
| 40 | `nix-fix/build-hook-handshake` | `6142a7ee6fe2112ffcb9f49166fb4358189b36dc` | The branch's next commit (its parent is 70390d8cbe, merged as row 38), test only: `build-hook-waiting.sh` gives its case of a machine that cannot be connected to a second such machine, so that a hook says twice that it is connecting and the goal that holds it has to ignore the second time (without that Nix crashes at the second time, which is how the test fails); and it checks that a goal waiting for its hook holds no build slot by counting the goals that wait for one, as merge 38 already made it do here |  |  |
| 41 | `nix-fix/builder-setup-in-worker-loop` | `ec4ef44fe6054bf0fd8c70f76dd7a2611f75d493` | The branch's next commit (its parent is f015f7b15f, merged as row 36), test only: `timeout.sh` holds a stock builder in its setup (a `builtin:fetchurl` whose build child reads a FIFO as `netrc-file`) until Nix has reported that another build was timed out by `max-silent-time`, and requires that it then still gets through its setup: the timeouts do not apply to a stock builder that is still setting up. On this branch an external builder gets no worker timeouts at any time (merge 15), so the first sentence of the commit's message is true here of a stock builder only |  |  |
| 42 | `nix-fix/filename-literal-ubsan` | `448fcd00a0020f631b180c3e61061a484fc60216` | The branch's next commit (its parent is f3882b79f6, merged as row 39), test only: `src/libutil-tests/filename.cc` asserts at compile time that the literal with `/` alone is refused. In a name of one character that character is the first and the last at once, so a compile-time loop that left out either end of the name no longer passes; it passed upstream's two assertions on such literals, which have the character in the middle |  |  |
| 43 | `nix-fix/disk-cache-store-identity` | `c6cb937f48496dca125fcfe24a9be67fa2ead099` | The on-disk cache of binary cache lookups files a store's answers under the URL that the store's requests are made to. Its key was the store URL without its parameters, and for an S3 store the endpoint, region, scheme, profile and addressing style are parameters: stores of one bucket name that differed in them were handed each other's answers, and a store marked `trusted=1` so accepted an unsigned path that another endpoint had supplied. The database gets another file name, so that nothing filed under the old key is read; on this branch that name is `binary-cache-v9-integration.sqlite`, not the branch's `binary-cache-v9.sqlite` (see the resolutions) |  |  |
| 44 | `nix-fix/trusted-substituter-realisations` | `ee8399b87d2d74fbc2a56773ad55ee932939114d` | A substituter marked `trusted=true` can supply a build trace entry that no trusted key has signed, as it can a store path: the goal that substitutes the entry records whether it needs a signature by a trusted key, with the test by which it accepts the entry, and the entry is registered accordingly; it was registered with the check always, and so refused after the output had been downloaded. A goal whose substituter failed to answer no longer keeps the entry that an earlier substituter supplied and that was ignored. Merged after row 43 on purpose (see the resolutions) |  |  |
| 45 | `nix-fix/release-evaluator` | `32f4fcc2e2ffb2d09d1aa6b5283eccad6123bd8c` | The branch's next commit (its parent is 77253d340c, merged as row 28), test only: the data of `build-release-evaluator.nix` are laid out in pieces, the 3 million strings in 100 lists with an array each and the list of the pieces in a `let` of its own, so that no object leads to more than a hundredth of the strings. On aarch64 the test failed now and then although the release had done its work: `nix build` keeps a word on its stack that can pass for a heap address, and with the old layout such a word kept the whole list in more than one case in three. The strings, the two cases, the threshold and the script's commands are unchanged |  |  |
| 46 | `nix-fix/floating-scratch-path` | `f82b2e182b9b0b979d0e2106cf492bba206ac4c9` | While a floating content-addressed derivation is built, its builder is told a provisional path for each output. That path is now the same for a first build, a rebuild and `--check`: a rebuild was told the path the output had been given before, or one derived from it, so an output that keeps its own path in a form that cannot be rewritten (an ELF build ID, for example) came out different. Where the build writes under a root of its own, as a sandboxed build on Linux or FreeBSD does and as an external builder's build now does (except for a Darwin system), the path depends only on the store directory, the derivation's name and the output's name, so it no longer changes with the inputs; a build started through recursive Nix from inside a build of the same name and output would be told the same path, and fails with "is being built from inside a build with the same name and output". Without a sandbox and on macOS the path still depends on the derivation, and is removed before a build and after a build that succeeded, so the files of a failed attempt no longer end up in the next one's output. An impure derivation is told a random path at every build, as before. An external builder's `build.json` has a new field `hostOutputs`, the place where each output must be left, and is of version 2 when that is not where `outputs` says (see the Known-state entry on merge 46 and Tribuchet). Outputs that keep their provisional path in a form that cannot be rewritten change once. Release note `floating-scratch-path.md`. Twenty-three commits, made on this branch at 78e3105524 (rows 1 to 33) |  |  |
| 47 | `nix-fix/build-inside-own-build` | `4801dac0f2014c956e3223167f83d50d932fe2b7` | A builder with recursive Nix can ask its store connection for work that needs an output lock held by the build that runs it, or by a build that one runs inside: a build of its own derivation or of something that depends on it, the registration of a floating output, a substitution, a copy from an evaluation store, a direct add. The holder keeps the lock until that work is done, so the work never ended. Such work now fails at once and names the lock and the build that holds it: the building goal ends with "cannot build …: it needs the lock on …, which is held by the build of …, and this request was made from inside that build", and a request for locks that may wait throws "cannot wait for the lock on …: it is held by the build of …" before the first of them is taken. A request that does not wait is never refused, no lock is skipped, and a wait for any other lock, a sibling's included, waits as before; there is no timeout and no setting. A builder that adds its own output is still let through, by merge 32 (see the resolutions). Test `recursive-enclosing-lock.sh`, unit tests in `src/libstore-tests/pathlocks.cc` and `worker-substitution.cc`. Three commits, the last two of tests only. On upstream `master` 6fa1defb4d |  |  |
| 48 | `nix-fix/floating-scratch-path` | `4a26c1b3cdc3a15215f9dafc2cc8d55ac6f0e7cf` | The branch's next commit (its parent is f82b2e182b, merged as row 46), test only. The external builder program of `external-builders-floating.sh` gives a builder the test's `NIX_CONF_DIR` besides the build document's environment, so that a `nix` that a builder starts (the rows about builds from inside a build) no longer reads the configuration of the machine the test runs on, where a file that names a missing plugin, another store or `restrict-eval` failed those rows; the test's last build fails unless its builder has it. And that script and `linux-sandbox-floating.sh` set `errtrace`, so that the harness names a command that fails inside one of their own functions (the check for a builder's missing line, a build that fails in a row that calls `build` by itself), where such a test ended without the "test failed at" lines |  |  |
| 49 | `nix-fix/build-registers-record-one-commit-2` | `de68ec94a418b2342724a0abe3db448b03f23456` | A derivation whose builder is the string `record-only` has no builder: the derivation goal refuses to build one at the point where it would turn from build trace entries and substitutes to building (before the inputs are built, and before a lock, the build hook, an external builder or a child), whatever its system; an entry that the store holds or that a substituter offers answers the request as before. And a build that uses recursive Nix may register the build trace entry of such a derivation through its socket, where the derivation's system is `record-only` as well, it has no input derivations and one output, floating content-addressed, and the path is valid, is not a derivation by its name, is known to the build with its closure, and passes what a builder's output of that derivation passes; the entry is stored without signatures. Before, the restricted store refused every registration. Builds of one store can leave state for each other this way: that is the purpose, and it is acceptable only where the builds of one store are trusted alike |  |  |
| 50 | `nix-fix/unlock-before-close` | `7b916b78c085a7cc646fa1e7183f04f7bd433405` | `PathLocks::unlock()` releases a lock before it closes the lock's descriptor, and after the lock file is deleted where it is deleted. Closing alone gives an flock up only once every copy of the descriptor is closed, and a child process that another thread has forked has a copy until it closes it or execs: a lock that its owner had released could still be held for a while, and a non-blocking take of it failed. Where several threads build in one process (recursive Nix), a goal that had dropped its output locks after the build hook declined could fail to take them again and then waited a `build-poll-interval`, showing "waiting for lock on". Windows is unchanged |  |  |
| 51 | `nix-fix/stale-build-traces` | `f0af9aa8852a3e68ecb7b40732fa15adc100d994` | `LocalStore::registerBuildTraces()` first drops all the recorded build traces of a derivation when none of them names a path that is valid in the store, and then applies the rule it had. A local-overlay store never drops them (the lower store's traces cannot be dropped, and the upper database does not say whether a path is valid in the lower store), so there nothing changes. Before, a store that had lost every output of a derivation that does not build reproducibly refused another build's trace (one that arrives alone, or a remote builder's result that does not say that one build answers for all outputs) until someone deleted the recorded traces by hand. The question is one statement and the drop one delete by derivation; no output name is read back. Not lifted: where the other build reproduces one of the outputs that a stale trace names, the routes that bring a build's outputs before its traces (the build hook, a copy of all outputs) are still refused |  |  |
| 52 | `nix-fix/ldso-self-exe` | `535c46d34e8e37652fd7aaa4fd683dbaa54c2dad` | The branch's next two commits (their parent is 7aac5e3f3c, merged as row 1), tests only. `through-loader.sh` asks `patchelf --print-interpreter` for nix's dynamic loader. It took the name from the program's first 4096 bytes with a pattern that nothing ends on its left side; in one build of nix for x86_64-linux the build ID note before the name ended in the bytes `/u`, the pattern gave a file that does not exist, and the test failed. On Linux patchelf's status 1 is taken for a static nix, and the test skips as before; every other status but 0 fails it. (patchelf 0.15.2 also ends with status 1 for a file that is missing or is not ELF; the file here is the nix that was built.) The functional tests' package lists patchelf among its native build inputs on Linux, and the runner of the NixOS VM tests has it in its PATH |  |  |
| 53 | `nix-fix/fork-safety` | `9d1fed494bc1fc7fb86264abfd976e3c8f195505` | The branch's next two commits (their parent is 48c26b6fbf, merged as row 37), tests only: the same change for `build-child.sh` and `suites/plugins/builtin-builder.sh`, which took the loader's name with the same pattern and failed with it in the same build. For a static nix the first skips and the second leaves its loader case out, as before. Behind a daemon of the daemon compatibility runs both skip before that line; in the NixOS VM tests `build-child.sh` runs for root and for a trusted user, where it needs the patchelf that merge 52 puts on the runner's PATH (see this merge's resolution entry) |  |  |
| 54 | `nix-fix/fod-own-output-sandbox` | `058967f7ff56d3f503164c5fca0b4e5552a87603` | A fixed-output derivation whose builder adds its own output to the store through recursive Nix (merge 32), built in a sandbox. The sandbox no longer bind-mounts the paths that the builder was told to write: the path of the add was mounted over the place where the builder writes its output, so a builder could not make `$out` or had its add refused, and for a flat file a valid path could end up holding an empty file. An output of a fixed-output derivation that has become valid during a normal build is taken as the build's output, its record going through the output checks, as a submitted output is; before, a builder that only adds its output and never makes `$out` failed in a sandbox. Not in a check and not in a repair. Without a sandbox such a path is no longer hashed a second time and keeps the record that its add made. And when a sandboxed build fails, the outputs of a content-addressed derivation are no longer moved out of the build's root to their paths, where a failed builder's other bytes could land on a path that had become valid; the cost is that a failed fixed-output build leaves no partial output there, with `--keep-failed` or without |  |  |
| 55 | `nix-fix/recursive-kept-server-per-connection` | `8f0ebce896d7526a940140a74fd7f327ec647dd2` | A path that a build adds through recursive Nix is bound into the build's sandbox by a helper that a build child server forks (row 2). The thread of the build's connection had no server of its own, so every added path started one: an exec of Nix, a version exchange, a kill and a reap for each path. `processDaemonConnection()` now declares a server for the connection, as the goal loop does: the connection's first add starts it, later adds use it, and it ends with that function, in the thread that started it; a connection that adds nothing starts none. And `spawnBuildChild()` ends a server on every way out that did not read its reply, since the next call to a kept server would take the unread reply for its own; the goal loop never asked again after such a call, a connection's request loop reports the error to its client and goes on. Test `build-child-kept-server.sh`, which runs where the store is local, a sandbox can be made and the Nix under test is in the Nix store |  |  |
| 56 | `nix-fix/fork-safety` | `87790eb6c75cdfb10b9b308975f38ac5dbcaa85c` | The branch's next commit (its parent is 9d1fed494b, merged as row 53), test only. The last build of `fork-alloc.sh` is sandboxed, its builder runs the Nix under test, and its sandbox gets the Nix store alone. The test now skips before that build unless `nix` is found under /nix/store, with the line that `linux-sandbox-floating.sh` and row 55's test have. In a development build that Nix is in the build directory, so where a sandbox can be made the builder would not find it; that failure was read, not run |  |  |
| 57 | `nix-fix/substituter-without-narinfo-cache` | `fba6b58787859c3192007af0b9446b668bf2def4` | PENDING REVIEW. An HTTP or S3 binary cache store no longer fails to open when the NAR info disk cache cannot be opened, or its entry for the store cannot be read or made (say the disk is full): it warns and goes on without the disk cache. Before, `getDefaultSubstituters()` left such a store out of its list for the rest of the process, and a long-running process (a daemon worker) found no substituter for anything after the disk was freed. Test in `binary-cache.sh` (`NIX_CACHE_HOME` below a regular file). On upstream `master` db56506773 | Related: NixOS/nix PR 13965 (closed; retried failed opens instead) |  |
| 58 | `nix-fix/external-builder-sandboxed` | `02d01363b868e0b58464888bf6c1a05b4410bf02` | PENDING REVIEW. An external builder's `build.json` says whether the derivation is sandboxed (`derivationType.isSandboxed()`): `false` for a fixed-output or impure derivation, the ones Nix's sandbox gives a network. Before, a builder could only guess it from `env`, which the derivation's author writes. Test in `external-builders.sh` for an input-addressed, a fixed-output and an impure derivation. On upstream `master` db56506773; merges into `master` 0f0df1cfe9 without conflict | Related: DeterminateSystems/nix-src issue 294 |  |

Resolutions, each described in its merge commit's message. For merges 49 to 56, "measured when the merge was
made" (or "when the merges were made") means a run after the merge was committed and before the describe commit
that follows it, on the tree as it then stood: for merges 49 to 53 that of merge 53, for merge 54 its own with
the fifth integration-only commit's line, for merges 55 and 56 that of merge 56. Those merges' messages were
written before the runs, and each says that the tree was not built when the merge was made:
- merge 5 (replace-valid-path): no conflict that git flags, but h1-build-traces
  carries the same `--repair` check in `tests/functional/ca/build-trace-delete.sh`
  ("A repair rebuilds an output whose path is already valid…") that
  replace-valid-path has as `tests/functional/ca/repair.sh`; the merge drops
  h1's copy so the test runs once (as 7669042e91 did);
- merge 7 (bt-star): conflict in `build-trace-delete.sh` with h1-build-traces,
  both blocks kept (as 8bd323ab1e did);
- merge 14 (integ/build-remote-closure): no conflict, but checked together with
  h1-build-traces, since both change what build-remote copies back;
- merge 15 (integ/external-builders): conflict in `derivation-builder.hh` with
  fork-safety, both declarations kept (as 682a2ad75c did);
- merge 18 (dyn-drv-ia-nested): conflict in `tests/functional/dyn-drv/meson.build`
  with h1-build-traces, both kept;
- merge 19 (derived-path-legacy-separators): conflicts with dyn-drv-ia-nested in
  `tests/functional/dyn-drv/meson.build` and `text-hashed-output.nix`, both
  sides kept, merge 18's first;
- merge 20 (output-name-check): conflict in `src/libstore-tests/derived-path.cc`
  with derived-path-legacy, both tests kept, the branch's disabled-test TODO
  dropped;
- merge 21 (extbuilder-drvpath): no conflict;
- merge 22 (ca-drv-foreign-path): conflicts in `tests/functional/dyn-drv/meson.build`
  and `text-hashed-output.nix` with merges 18 and 19, all sides kept. It is
  merged last so that its reviewed new tip can replace it without redoing
  other merges;
- merge 23 (inputs-from-after-all-flags): conflicts in `tests/functional/eval-store.sh`
  with integ/eval-store, both kept, eval-store's tests first and this branch's
  block after its own store reset; and in `tests/functional/suites/plugins/meson.build`
  and `src/plugintest.cc` with fork-safety's builtin-builder test, both kept.
- merge 24 (release-evaluator): conflict in `tests/functional/meson.build`
  with h1-build-traces' `build-remote-ca-rebuild-after-gc.sh`, both kept in
  name order (the file as reviewed on the branch's reviewed base);
- merge 25 (build-remote-substitutes): no conflict;
- merge 26 (client-store-setting): conflict in `tests/functional/meson.build`
  with merge 25's test, both kept in name order;
- "Merge upstream master 96084b82ab" (after merge 26, the integration-only
  commit and the 2026-11-21 describe commit): no conflict. Upstream and the
  merged branches both changed `src/libexpr/eval.cc`,
  `src/libexpr-tests/eval.cc`, `src/libstore/build/derivation-builder-impl.cc`,
  `src/libstore/local-store.cc` and `tests/functional/flakes/flakes.sh`, in
  hunks git merged by itself, none within 40 lines of the other side's
  except in `src/libexpr-tests/eval.cc`, where the branches add tests after
  the `resetFileCacheReleasesValues` test that upstream changed. The functions
  and types whose declarations upstream changed (`restorePath`,
  `copyRecursive`, the `FileSystemObjectSink`, `MemorySourceAccessor` and
  `MemorySink` interfaces, `OsFilename`) occur in no line the merged branches
  add;
- merge 27 (client-store-setting at 121bf01f5c): no conflict; its change is
  exactly the branch's commit since merge 26.
- merge 28 (release-evaluator at 77253d340c): no conflict; its change is
  exactly the branch's commit since merge 24.
- merge 29 (builddrv-repair at 82ce79f89f): no conflict; its change is
  exactly the branch's commit since merge 3.
- "Merge upstream master a347df065a" (after merge 29): one conflict, in `src/libutil/include/nix/util/config-impl.hh`,
  with merge 10 (append-plugin-files): upstream now declares the appendable
  settings, the list and set of filesystem paths among them, with
  `NIX_DECLARE_APPENDABLE_SETTING`, covering what the branch declared by
  hand; both hunks take upstream's side, and the branch's
  `NIX_DECLARE_CONFIG_SERIALISER(std::list<std::filesystem::path>)` stays.
  Upstream renamed `isDerivation` (file names) to `isDerivationFileName`,
  `derivationOptionsFromStructuredAttrs` to
  `derivation::optionsFromStructuredAttrs`, moved `derivation-options.hh`
  and `parsed-derivations.hh` under `derivation/`, and removed
  `getFSSourceAccessor`; no line a merged branch adds uses an old name.
  Of the 16 files both upstream and the merged branches changed, the other
  hunks within 40 lines of each other are in `src/libstore-tests/meson.build`,
  `src/libstore/misc.cc`, `src/libexpr/primops.cc`,
  `src/libexpr/primops/context.cc`, `src/libstore/derivations.cc`,
  `derivation-builder.hh` and `src/libcmd/installables.cc`, all renames or
  include paths on upstream's side, which git merged by itself;
- merge 30 (builder-exit-ends-build): conflicts in
  `src/libstore/build/derivation-building-goal.cc` with merge 15
  (external-builders), whose `childStarted` call passes
  `!localBuildCap.externalBuilder` for `respectTimeouts`: both kept, with
  this branch's `exitChannel`, and this branch's comment that
  `max-silent-time` and `timeout` keep applying while the worker waits
  now says that an external builder applies them itself; and in
  `tests/functional/meson.build` with merge 2's `build-child.sh`: both
  kept, in name order.
- merge 31 (mimalloc-thp-advice): no conflict; nothing merged since
  6bc0ca807c touches `packaging/dependencies.nix` or `tests/nixos`.
- merge 32 (fod-own-output-lock): conflict in
  `src/nix/build-remote/build-remote.cc` with merge 14
  (build-remote-closure), where the hook copies the outputs back: this
  branch's `locksHeld.try_emplace(...)` line and, after it, merge 14's
  comment and `copyClosure(...)`, both kept. Merge 16
  (build-remote-upload-lock)'s per-(machine, path) upload locks are in
  another hunk of that file, which git merged by itself and which is
  unchanged. In the other nine files the change is the branch's commit as
  it is.
- merge 33 (eval-store-copy-from-build-store at 2e385bdf57): conflicts in
  `src/libexpr/primops.cc` (two hunks in `EvalState::ensurePath`) and
  `tests/functional/eval-store.sh` (three hunks in the change's test
  block) with merge 9, the older revision of the same change; every hunk
  takes this branch's side, so the function and the test block are the
  pull request's, line for line. Merge 13 (integ/eval-store)'s tests
  before and after that block and merge 23's block at the end are as they
  were.
- "Merge upstream master 6fa1defb4d" (after merge 33 and the describe
  commit that follows it): one conflict, in
  `src/libstore-c/nix_api_store.cc`, with merge 2 (fork-safety), which
  defines `nix_build_child_main` just before `nix_libstore_init`, whose
  definition upstream now marks `NIXC_NOEXCEPT`: both kept, the branch's
  function unmarked as it was. Of the 16 files both upstream and the
  merged branches changed, the other hunks within 40 lines of each other
  are in `src/libstore-c/nix_api_store.h`, `src/libexpr/primops.cc`,
  `src/libstore/include/nix/store/worker-settings.hh`,
  `src/libutil/include/nix/util/configuration.hh`,
  `src/libutil-tests/package.nix`, `tests/functional/package.nix` and
  `tests/functional/suites/plugins/meson.build`, which git merged by
  itself; in each of the 16 files the merge's change is upstream's own.
  Upstream gave `CanonPath` and `SourcePath` (`operator/`, `push`,
  `baseName`, iteration) the new `FilenameView` in place of a string
  view, keyed directory entries by `Filename`, changed the signatures of
  `createChild`, `insertChild` and the virtual `dumpPath`, made
  `StorePath::to_string()` of a temporary return a string, made the C
  API's functions and `nix_get_string_callback` `noexcept`, and renamed
  `plugintest_dlsym.cc`, `canon-path-algebra.cc` and the manual's
  `installing-binary.md`; no line a merged branch adds uses any of these.
- merge 34 (query-missing-realisations): conflict in
  `src/libstore-tests/meson.build` with merge 17
  (query-missing-eval-store): both add a source after `pathlocks.cc`;
  both kept, in name order. In `src/libstore/misc.cc` merges 13, 17 and
  18 changed `queryMissing` above this branch's hunk, the nearest change
  23 lines before it; git merged the file by itself, and the branch's
  lines replace the same lines as upstream.
- merge 35 (locks-after-build-slot): conflicts in
  `src/libstore/build/derivation-building-goal.cc`, at the start of
  `buildLocally`, with merge 15 (external-builders): the branch's removal
  of the yield and merge 15's `canBuildHere`, which is now the function's
  first statement, both kept; and in
  `tests/functional/external-builders.sh`, where merge 30's block and
  this branch's lock rounds both follow upstream's last line: both kept,
  merge 30's first. When an external builder declines, the stock
  builder's slot check now runs without a yield before it, so no other
  goal can take the slot the external builder gave up first.
  If the stock builder then has to wait for a build user, another goal
  can still take the slot, and the derivation goes back through
  `tryToBuild` and so through the external builder again, as before
  this merge.
- merge 36 (builder-setup-in-worker-loop): conflicts in
  `src/libstore/unix/build/unix-derivation-builder.cc` with merge 30
  (`killChild`: merge 30's `builderExit.close()` stays in the block on
  the pid, the branch's unregistration follows the block; end of
  `startBuild`: merge 30's `openExitDescriptor` stays, the blocking wait
  for the setup goes); in `derivation-building-goal.cc` with merges 15
  and 30, where `buildLocally` registers the builder: one lambda,
  `registerChild`, makes the registration during the setup (no timeouts,
  no exit channel) and the one after it (timeouts unless the builder is
  external, and the exit channel), also in place of the
  `childStarted(..., true, true)` that git merges into the branch's
  `processSetupOutput` lambda without a conflict; and in
  `tests/functional/external-builders.sh`, where this branch's block
  goes before merge 30's. The two source files are resolved as in the
  branch's own trial merge (the same patch-id in each). The test's block
  is the trial merge's with one line more, and differs from the branch's
  in two places.
  The branch has two checks of a builder that cannot be executed, a
  missing program and a name too long. Both expect the failed exec to
  arrive through the builder's output. Merge 2 starts an external
  builder with `spawnProgram`, which reports the failure to Nix itself
  (`could not start program`), so here the test fails at the first of
  them. What they pinned that still holds here stays pinned, in two
  parts. That such a build fails with an error that names the program:
  the first check is kept, with `spawnProgram`'s message (this is the
  line the trial merge does not have); a name too long fails the same
  way here, so the second check would add nothing to it. That an error
  which arrives through the builder's output in more than one read is
  passed on whole, under "while setting up the build environment": a
  builder that sends such an error in the build child's wire format
  takes the second check's place (the trial merge's replacement).
  The branch's last check, that a cancelled build's child is killed when
  it has no process group of its own yet, is left out: here it fails
  although the kill works. Its builder waits until Nix is asleep or
  gone, on the premise that Nix does not sleep before the kill. But
  `Worker::run` (merge 2) stops the build child server when it returns,
  before the cancelled goal is destroyed and its child killed, and Nix
  sleeps while it waits for the server to exit. Measured on this tree
  with the check put back, on a 20-CPU machine busy with other work: a
  builder survived in 3 of 200 tries with nothing added beside the
  test, and in 51 of 200 with the test and four busy loops held to one
  CPU; where the builder recorded Nix's children, the server was still
  one of them in 18 of 18 records. A form of the check that waits for
  that as well, until the builder is Nix's only child, left no survivor
  in 1000 tries. But with `kill(pid)` removed from `killChild`, the
  line the check is for, it left one in only 34 of 1000: here the child
  has usually called `setsid()` by the time the server has exited, so
  the kill of its process group reaches it. A check that the broken
  kill fails so seldom is not added. With that line removed,
  `build-child-faults.sh` (merge 2) was ended by its runner's time
  limit in 3 of 3 runs, at its build child that a fault stops before
  `setsid()`: Nix waits for a child it did not kill.
- merge 37 (fork-safety at 48c26b6fbf): no conflict. The merge base is
  ca173f4d61, merge 2's head, so the merge brings the branch's two newer
  commits only; the line they add to
  `src/libstore/linux/build/linux-derivation-builder.cc` is in
  `spawnBuildChild`, far from merge 36's change to `startChild`.
- merge 38 (build-hook-handshake): the merge commit is the branch's own
  trial merge on ea80f0ec99, taken after the same merge was made a
  second time without looking at it: the source files and the test list
  came out the same. Conflicts in
  `src/libstore/build/derivation-building-goal.cc`, at the start of
  `tryHookLoop`, with merge 35 (locks-after-build-slot): its early return
  when the hook can only decline and the branch's `AcceptedHook
  accepted;`, both kept, the early return first; at the start and at the
  end of `tryBuildHook` with merge 13 (integ/eval-store): its
  `drvInBuildStore` test and its copy of the derivation from the
  evaluation store before the accept stay, their `return`s being
  `co_return`s in what is now a coroutine; in
  `derivation-building-goal.hh` with merge 15 (external-builders):
  `canBuildLocally`'s declaration stays, the branch's declaration of
  `tryBuildHook` follows it; and in `tests/functional/meson.build`,
  adjacent entries of the list, all kept. Outside the test's two files
  the merge adds and removes the same 169 lines as an earlier trial of
  the branch on integration 78e3105524, which is not a merge although
  the merge's message calls it one: the branch's two commits replayed
  there. The conflict with merge 35 is new since then. The merge's
  message lists what git merged by itself next to other merges'
  changes; `buildWithHook` is changed by this branch only,
  `buildLocally` by merges 4, 15, 30, 35 and 36 only.
  What the merges mean for each other, by the branch's notes. Merge 35:
  a goal that waits for a connecting hook holds the output locks it took
  at the start of that round of `tryHookLoop`, as it did through the
  blocking read before, and takes no other; a goal the hook postpones
  lets them go; merge 35's slot wait is on the local path, where a goal
  holds no locks of a hook round. Merge 36: there are now two waits for
  a child that is not yet a build, the builder's setup (in a build slot)
  and the connecting hook (in none). A goal has one of them at a time:
  `Worker::childTerminated` finds a goal's child by the goal alone, and
  each wait is ended before the goal can start the other. Neither end
  wakes a goal that waits for a while; only the end of a remote build
  does. Merge 2: the hook is not a build child and is not started
  through the build child server; a goal destroyed after `Worker::run`
  has returned kills its connecting hook as it kills an accepted one
  (SIGTERM, then SIGKILL after `build-hook-kill-timeout`), after the
  server was stopped; new is only that several hooks can be connecting
  then. Merge 15: an external builder that declines is followed by the
  stock builder in the same step, under the slot count that connecting
  hooks do not add to; what Nix tells a hook about its own willingness
  to build counts starting builders (merge 36) and not connecting hooks.
  Merge 30: the wait for a hook has no exit channel, so no `ChildExited`
  reaches the reader of the hook's lines.
  One change is the merge's own, in `build-hook-waiting.sh` and its
  `.nix`. The branch's check that a goal waiting for its hook holds no
  build slot expects the `building '` line of a derivation built here
  before that of the one the hook accepts. With merge 36 a local build
  is shown as started only once its builder is set up, a child event
  like the hook's answer, which is already there: with the branch's
  files the test fails here at that line, the hook's build first
  (measured). The merge's test has a second derivation that prefers a
  local build, runs Nix with `-vvv` and `--max-jobs 1`, and wants
  exactly one goal to say "wait for build slot" (the trace line merge
  36's test in `external-builders.sh` matches): one of the two local
  builds waits for the other, and both would if the goal that waits for
  its hook held the slot. It pins what the branch's check pinned, the
  slot: with the waiting goal put into a build slot it finds 2 and fails
  (measured), where the branch's check fails on the branch. It does not
  show by itself that the local build starts before the hook has
  accepted; by the branch's mutants a Nix that ignores the hook's
  message fails an earlier case of the test, on this tree too. The
  test's other lines are the branch's.
- merge 39 (filename-literal-ubsan): no conflict. The branch's one
  commit changes `src/libutil/include/nix/util/filename.hh`, a file
  that came with the merge of `master` 6fa1defb4d and that no other
  merge touches. Why it is merged: see the Known-state entry on the
  gate of da34491316.
  Its two reviews (blind and pointed) were still running when the
  merge was made and described; both ended with the verdict to land
  it before the branch was pushed.
- merge 40 (build-hook-handshake, the branch's next commit): no
  conflict. Its change to the case of the build slot is the one that
  merge 38 made itself, and the case of two machines that cannot be
  connected to is new. After it both of the test's files are the
  branch's, byte for byte: the difference that the last paragraph of
  merge 38's entry describes is gone. The commit after it, the second
  integration-only one, adds a case of 8 lines to the script, so from
  there on the script is the branch's plus that case.
- merge 41 (builder-setup-in-worker-loop, the branch's next commit): no
  conflict; git merged `tests/functional/timeout.sh` by itself, merge 30
  having changed earlier lines of it. What the test is for here: the
  branch's check of a builder that exits before `\2` after more than
  `max-silent-time` uses an external builder, which has no worker
  timeouts on this branch at any time (merge 15), so until this merge
  nothing here showed that a builder which is still setting up gets
  none: with `!settingUp &&` removed from `registerChild` the whole
  local suite passed. The new test holds a stock builder in its setup;
  with the guard removed it fails here, and only that test (measured).
  For the same reason the first sentence of the commit's message, "A
  builder is registered with the worker without timeouts until it has
  reported `\2`, and with them from then on", is true here of a stock
  builder only.
  The test catches the removed guard only while the fetch that it
  holds is started before the other build's setup has ended. Both
  builders are started before the worker first waits, so it is. If a
  change to the worker made the fetch start later, the test would go
  on passing and would no longer fail without the guard (the review of
  the commit measured that, with the fetch behind a derivation that
  takes 1.5 s): after such a change the guard has to be removed once
  by hand to see that the test still fails.
  Of the gate's jobs only the VM test `functional_root` runs the new
  lines under a sandbox with build users: the package checks build
  with `sandbox = false`, the other VM tests and the daemon
  compatibility suite skip the script. In the gate of 16546f9d68 that
  job ran them and passed (`timeout` in 10.57 s).
- merge 42 (filename-literal-ubsan, the branch's next commit): no
  conflict. One `static_assert` more in
  `src/libutil-tests/filename.cc`, upstream's file, which no other
  merge touches.
- merge 43 (disk-cache-store-identity): no conflict; git merged
  `store-api.hh` and `store-api.cc` by itself, other merges having
  changed other places of them. Every call of the cache in the merged
  tree passes the new key.
  One line is the merge's own: the database is
  `binary-cache-v9-integration.sqlite` here, where the branch has
  `binary-cache-v9.sqlite`. Other trees of the repository in which
  these merges are made, none of them merged here, write a
  `binary-cache-v9.sqlite` with the old key and with schemas of their
  own. A build with the new key that found such a file under its own
  name would be handed what the old key filed there, or could not
  open any HTTP or S3 cache (measured for the branch's commit by its
  author and its reviews, with files made from those schemas; not
  rerun on this tree). The name used here is written by no other
  tree, is not of upstream's form `binary-cache-v<number>.sqlite`,
  and still matches `binary-cache-v*.sqlite*`, the pattern of the
  manual's command for wiping the cache and of the branch's
  functional test, so neither is changed. What keeps the name is not
  a test: see the Known-state entry on the database's name.
- merge 44 (trusted-substituter-realisations): no conflict; git merged
  `derivation-goal.cc` and `store-api.hh` by itself. The line of
  `derivation-goal.cc` that the commit changes is still the only
  place in the merged tree where an entry that a substituter supplied
  is registered. It comes after merge 43 on purpose: before that
  merge the lookup cache could hand a store marked `trusted` an entry
  that another server had supplied, and the check at registration,
  which this merge takes away for a trusted substituter, was what
  stopped such an entry.
- merge 45 (release-evaluator, the branch's next commit): no conflict.
  No other merge has touched
  `tests/functional/build-release-evaluator.nix` and `.sh` since merge
  28, so after this merge both are the branch's, byte for byte. On
  this tree, on aarch64, with the two expressions taken alternately
  on one build, the old one failed 2 of 52 runs and the new one none
  of 53 (measured when the merge was made). The figures in the
  commit's message were measured on builds of this branch at
  16546f9d68, which has the two test files of the commit's parent;
  nobody has run the test on a build of the branch's own tree.
  What the new layout gives up, by the commit's message: a release
  that leaves a single reference to a piece, a string or a scope of a
  call behind now passes, as a stray word does; and a stray word that
  points into the list of the pieces, or into one of the few objects
  that hold it, still keeps everything and fails the test.
- merge 46 (floating-scratch-path): no conflict; git merged
  `derivation-building-goal.cc`, `worker.hh`,
  `unix-derivation-builder.cc`, `unix-derivation-builder-impl.hh` and
  `tests/functional/meson.build` by itself, merges 35, 36 and 38
  having changed other places of them since 78e3105524, the commit of
  this branch that the series was made on. In each of the five the
  series' lines are the lines of its own diff. Since merge 36 the goal
  reads a builder's setup output after `startBuild` has returned; the
  series' refusal of a build inside a build of its name is thrown at
  the top of `startBuild`, before anything is started, so the `catch`
  that the series puts around the call still receives it: with that
  `catch` made to rethrow, `external-builders-floating.sh` fails on
  this tree at its line 188, a row about a build that starts builds of
  its own (measured when the merge was made; since merge 48 that row
  is line 189).
  The series' last three commits change its tests only. The first is
  there for this branch. The series was made on 78e3105524, before
  the merge of `master` 6fa1defb4d, with which every component and
  the development shell have structured attributes; a test's
  environment then has `NIX_ATTRS_SH_FILE`, which names a file that
  declares `outputs` as an array. The external builder program of
  `external-builders-floating.sh` handed its own environment to the
  builder, whose script sources that file, and the builder made no
  output: merged at its earlier tip 7487599ecf, the test failed at
  its first check from `nix develop` and in the package's check,
  where on the series' base it passed (measured; that merge,
  c7c389e39d, is kept with the trial merges named below). The
  program now gives the builder the document's environment and
  nothing of its own, and a last check fails if it hands its own on
  again (measured on this tree with the hand-over put back).
  `external-builders.sh`, merge 15's test, hands its program's
  environment on in the same way; its builders do not use `outputs`,
  and it passes. The other two commits are about a test that fails:
  see the entry on tests without a time limit of their own.
- merge 47 (build-inside-own-build): one conflict, in
  `src/libstore/include/nix/store/pathlocks.hh`, where merge 32
  declares `HeldLocks` and the fix declares the enclosing locks. Both
  are kept, the fix's declarations first, and the include that both
  sides added is there once.
  One line is this merge's own, and git did not ask for it. The fix
  gives `buildLocally` a sixth parameter, the goal's lock files, and
  merge 15's second call of it, the retry after an external builder
  has declined, passed five arguments: the merged tree did not
  compile. The retry keeps the same output locks and is given the same
  lock files. When the merge was made only the compiler held the
  line: with an empty set in its place the tree built, and the
  store's unit tests, `recursive-enclosing-lock.sh`,
  `external-builders-decline.sh`, `external-builders.sh` and
  `fixed-add-own-output.sh` passed (measured). The third
  integration-only commit, named below, adds the case that holds it.
  Git merged `derivation-building-goal.cc`, its header, `store-api.cc`
  and `tests/functional/meson.build` by itself. In each, and in
  `pathlocks.hh` but for the shared include, the fix's lines are the
  lines of its own diff; the other eight files are the branch's, byte
  for byte.
  Where the two changes meet, git flags nothing: an add asks merge
  32's map of held locks first and only otherwise calls `lockPaths`,
  where the fix refuses. So a builder that adds its own output is let
  through as before, and the fix refuses the other waits. Merge 32's
  test holds that order: with the refusal put before the map,
  `fixed-add-own-output.sh` fails on this tree. The fix's own test
  holds the fix here: with the goal's question taken out,
  `recursive-enclosing-lock.sh` fails at its first row (both measured
  when the merge was made).
- "Merge upstream master db56506773" (after merge 47 and the describe
  commit that follows it): no conflict. Nine commits, which are five
  changes and the four merges that brought them in; five files, 35
  lines added and 32 removed. Both sides changed one file,
  `src/libstore-c/nix_api_store.h`: upstream rewords the comment of
  `nix_store_is_valid_path`, some 80 lines below merge 2's
  declaration of `nix_build_child_main`. Git merged it by itself, and
  the merge's lines in it are upstream's own; the other four files
  are upstream's, byte for byte. Three of the five changes are
  comments in two headers of the C API and a release note of 2.34.
  The other two are "packaging: Drop LTO" and a fix of
  `tests/functional/user-envs.nix`: see the Known-state entry on this
  merge.
- merge 48 (floating-scratch-path, the branch's next commit): no
  conflict. Nothing else has changed
  `tests/functional/external-builders-floating.sh` and
  `linux-sandbox-floating.sh` since merge 46, so after this merge
  both are the branch's, byte for byte. The commit answers two
  findings of a review of f6dd2170be. With stand-ins for a host
  configuration file, three of that review's six failed the rows
  about builds from inside a build before the commit (a missing
  plugin, another store, `restrict-eval`) and none does after it; a
  stand-in that the test's own expression names still fails them
  (measured by the commit's author on the branch's tree, with the
  stand-in as what a `nix` reads when nothing names a directory:
  user namespaces were not available to replace the host's file).
  On this tree, with the program's new line taken out, the test
  fails at its last check, and the harness names the function's line
  and the row's (measured when the merge was made).
  `linux-sandbox-floating.sh` with its new line ran where it does
  not skip in the gate of 68c30509d6 and passed in the three package
  checks (see that gate's entry). Not run by anyone: a host whose
  real file is hostile. The commit's message says that a package
  build has no host configuration file; no gate's log has a line
  about that. Nix's sandbox makes `/etc` with `passwd`, `group` and
  `hosts` only (read), and a probe build on one host found exactly
  those three (measured).
  The harness is not changed: in every other test a command that
  fails inside a function of the test's own still ends the test
  without the "test failed at" lines.
- merge 49 (build-registers-record-one-commit-2): no conflict.
  Nothing on this branch has changed any of the commit's seven files
  since f6dd2170be, the commit's parent, so after this merge all
  seven are the commit's, byte for byte. Its unit tests are in
  `src/libstore-tests/local-store.cc`, and merge 47's and merge 50's
  are in `src/libstore-tests/pathlocks.cc`: one program holds them
  all on this tree, and in a development build on aarch64 889 of
  its tests pass, the six and the five new ones among them, and 6
  are skipped (five that need an HTTPS binary cache, one about
  concurrent lookups).
  `ca/record-only.sh` passes there in one run with
  `recursive-enclosing-lock.sh`, by itself and behind a daemon of
  the same build (all measured when the merges were made).
- merge 50 (unlock-before-close): no conflict. Merge 47 changed both
  of the commit's files as well, `src/libstore/unix/pathlocks.cc`
  and `src/libstore-tests/pathlocks.cc`; git merged both by itself,
  and the two merged files are, byte for byte, those of the trial
  merge that the commit's author made against 68c30509d6. The
  commit's lines are in `unlock()`; merge 47's refusal is in
  `lockPaths()`.
- merge 51 (stale-build-traces): no conflict. Nothing on this branch
  has changed any of the branch's five files since f6dd2170be, the
  parent of its two commits, so after this merge all five are the
  branch's, byte for byte. It meets merge 49 where a build registers
  an entry that differs from the recorded one: the store refuses it
  while the recorded entry's path is valid (`ca/record-only.sh`
  holds that), and by this merge's rule takes it once no recorded
  entry of the derivation names a valid path (in a local store; a
  local-overlay store never drops, so there it stays refused). The
  fourth
  integration-only commit holds that second half: see the paragraph
  on those commits. Of the branch's two tests,
  `ca/build-trace-delete.sh` passes
  on this tree in a development build;
  `build-remote-ca-rebuild-after-gc.sh` needs the sandbox and skips
  on the host these merges were made on (measured).
- merge 52 (ldso-self-exe, the branch's next two commits): no
  conflict. `tests/functional/package.nix` was changed on both
  sides, and git merged it by itself: the merge's lines in it are
  the branch's three. The other two files are the branch's, byte for
  byte. `through-loader.sh` needs the sandbox and skips in a
  development build on the host these merges were made on
  (measured): its runs are a package build's.
- merge 53 (fork-safety, the branch's next two commits): no
  conflict. The branch's change to `tests/functional/package.nix` is
  the one that merge 52 brought, line for line: git merged the file
  by itself, and this merge changes nothing in it. The two test
  scripts are the branch's, byte for byte. In a development build
  `suites/plugins/builtin-builder.sh` passes; `build-child.sh` needs
  unprivileged user namespaces and skips on the host these merges
  were made on (measured).
  This merge needs merge 52. In the NixOS VM tests `build-child.sh`
  runs for root and for a trusted user, and there it now asks
  patchelf: `meson test` gives every functional test an empty
  `NIX_REMOTE`, over the `daemon` that the VM tests' runner exports,
  so `needLocalStore` does not skip on NixOS, and the test's own
  check skips only a user whom the store does not trust (read; in
  the gate of 68c30509d6 the test passed in the root and the
  trusted-user VM tests and skipped in the other three). The
  runner's PATH has patchelf only through merge 52's line in
  `tests/nixos/functional/common.nix`; the branch of this row does
  not have that line and by itself would fail the test in those two
  VM tests (derived, not run). The branch's commit messages, and
  this merge's own, say that against a daemon the test skips before
  the line: that holds for the daemon compatibility runs, where the
  harness sets `NIX_REMOTE` itself, and not for those two VM tests.
- merge 54 (fod-own-output-sandbox): no conflict. The branch stands
  on merge 32's commit of this branch. Git merged by itself the
  three files that both sides changed
  (`linux-derivation-builder.cc`, `chroot-derivation-builder.cc`
  and `tests/functional/meson.build`), and the merged tree is the
  one that both reviewers of the branch got from their own trial
  merges. On this tree in a development build
  `fixed-add-own-output.sh` and `check.sh` pass (measured when the
  merge was made). Not run by anyone: the branch's new test,
  `fixed-add-own-output-sandbox.sh`, from a development build under
  a sandbox. Its last commit puts the directory above the Nix
  programs into the builders' sandbox for that case, and the hosts
  on which it was written and merged cannot make a sandbox, so the
  test skips there; its runs are a package build's, where Nix is in
  the store.
- merge 55 (recursive-kept-server-per-connection): no conflict. One
  commit on 68c30509d6. Git merged by itself the two files that both
  sides changed (`linux-derivation-builder.cc` and
  `tests/functional/meson.build`). In the first the branch's lines
  are in `spawnBuildChild()` and merge 54's at the start of
  `addDependencyImpl()`, which asks for the helper: an add of the
  build's own output returns there before a server is asked, so it
  starts none. On this tree in a development build
  `build-child-faults.sh`, `recursive.sh` in both suites,
  `recursive-enclosing-lock.sh`, `add-scanning.sh` and
  `fixed-add-own-output.sh` pass, the pre-commit hooks pass
  (clang-format and typos had not run over the commit before), and
  the new test skips, since no sandbox can be made there; with the
  harness's sandbox probe overridden it skips at its third
  condition, the Nix under test not being in the Nix store (all
  measured when the merges were made). Before this candidate's gate
  the test's body had run in the functional suite of a package build
  at the branch's own tip (the branch's record), and nowhere on the
  merged tree. What the branch's reviews left open: no test
  observes that a server that was retired or has ended is reaped (by
  reading it is); the commit's message names two of the three
  conditions under which its test runs, and the third is a local
  store; no run of the commit has two connections of one build
  adding at the same time. Not run by anyone: a build of it for a
  system that is not Linux (its lines in the goal are under
  `#ifdef __linux__`).
- merge 56 (fork-safety): no conflict; this branch had not changed
  `fork-alloc.sh` since merge 53, and the file is the commit's. Where
  the merge was made no sandbox can be made, and the test skips at
  its sandbox requirement, before the sandboxed build that precedes
  the new line, as it did before. That build uses a diverted store,
  for which Nix does not fall back to building without a sandbox, so
  there the test as it is does not reach the line. With the sandbox
  requirement and that build taken out of the test, the line skips
  it for the development build's Nix; with a Nix from the Nix store
  put first in `PATH` around the line, the test goes on to its last
  build; and without the line it goes on as well (all measured when
  the merges were made; the changed copies of the test were
  discarded). Not run by anyone: the test from a development build
  where a sandbox can be made, neither with the line, where its skip
  would be reached through the test's own lines, nor without it,
  where the last builder would not find `nix`. Where the Nix under
  test is in the Nix store, as in a package build, the test goes on
  past the line as before.
- merge 57 (substituter-without-narinfo-cache): one conflict, in
  `src/libstore/http-binary-cache-store.cc`, with merge 43, which
  keys the disk cache by `diskCacheKey`. The resolution keeps the
  branch's try/catch around `NarInfoDiskCache::get`, assigns
  `diskCacheKey` after it whether or not the disk cache was opened,
  and has `init()` use `diskCacheKey` where the branch computed
  upstream's key. Every other use of `diskCache` in the merged tree
  already checks it for null. Gated on the farm after the merge (see
  the branch's hand-over).
- merge 58 (external-builder-sandboxed): three conflicts, with the keys
  that earlier merges add to `build.json`. In
  `external-derivation-builder.cc` and `local-settings.hh` both sides
  are kept. In `external-builders.sh`, merge 21's builder asserted
  `.drvPath` against the plain derivation, which the branch's
  fixed-output and impure builds would fail; the builder now records
  it and the test compares it after the first build. Gated on the farm after the
  merge (see the branch's hand-over).

Rows marked PENDING REVIEW or PENDING RE-REVIEW are merged for the gate;
their reviews are not yet done, and this candidate is not pushed until
they are.
Row 33's head 2e385bdf57 was reviewed with the candidate that merged it
(78e3105524): those reviews covered its difference from row 9's revision.
The trial merges that the messages of merges 35 and 36 name by their
commit ids, the replayed trial that merge 38's names, and the merge of
row 46's branch at its earlier tip that merge 46's message and entry
name, are ancestors of no branch. In the repository where these merges
were made they are kept under `refs/archive/2026-11-28/`; they are not
in this fork.

NixOS/nix#16459 is not merged: its check,
made on the resolved output rather than on the derivation about to be read,
breaks `builtins.getContext` of a `producer^out^out` string once the inner
.drv is collected (`gc-built-drv-eval.sh`); merge 18 keeps its unit test.

Folded: `nix-fix/fork-safety-server` is now part of `nix-fix/fork-safety` (it could not land alone).

Restored: `nix-fix/extbuilder-drvpath` (merge 21) was dropped on 2026-11-18 on the
assumption that nothing reads `drvPath`. It was put back because two recorded
needs exist: a user decision on 2026-11-03 to log the derivation path (built
with the output path instead, a substitution nobody recorded the user
accepting), and a 2026-11-19 request to join a hub id to its `.drv`, which
failed for want of the field. The pushed `integration` already carries it.

Dropped: `nix-fix/legacy-derived-path` (692868cfd4), replaced by
`derived-path-legacy-separators` (merge 19; the same tree as
`nix-fix/derived-path-legacy` 862152a09e), which has the same printer fix plus
the parser change and its tests. `nix-fix/darwin-spawn-gid` and `nix-fix/clang-vtables` (upstream in
bada5b254b: a09b085f67, 95b9270ced), `nix-fix/empty-flat` (product fix
upstream in d21034932d; dropped by decision), `nix-fix/empty-flat-fork`
(local only). `nix-fix/conf-hash` is shelved and not merged.

The `integ/*` branches hold this fork's own commits that are not (yet) a
`nix-fix/*` branch of their own.

Integration-only commits (adaptations that belong to no source branch): five. One line of merge 43, the name of
the lookup cache's database, is this branch's own as well: see that merge's resolution entry. So is one line of merge 47, an
argument at the second call of `buildLocally`: see that merge's resolution entry.
The fifth, after merge 54, is "libstore-tests: read the stale entry back before a build registers over it": one
assertion more in the fourth's test. Before the build registers, the test now requires that the store holds the first
entry and that its path is not valid. Without it a store that silently dropped an entry whose path is not valid passed
the test together with a tree without merge 51's drop: a review planted the two at once, and the whole unit program
passed.
The fourth, after merge 53, is "libstore-tests: a build's entry over one whose path is not in the store": a case of
merge 49's unit tests for what merges 49 and 51 do together. A build's entry for a record-only derivation is taken by
the store as any entry that a client hands in, so one that differs from the recorded entry is refused (the store's
rule, from merge 4); since merge 51 the recorded entries are dropped first when none of them names a valid path. The
test records an entry for a path that is never added to the store, so nothing is deleted to get there; a build then
registers another path for the same output, which is taken, and a third, which is refused. It needs both merges, so it
can be a commit of neither branch. With merge 51's drop taken out the second registration is refused, and with the
store's refusal of a differing lone entry taken out the third is taken; each fails the test at its own expectations
(both measured).
The third, after the merge of `master` db56506773, is "tests/functional/recursive-enclosing-lock: a build that an
external builder declined": a case of merge 47's test in which a derivation that asks for itself is declined by an
external builder program and then built by Nix itself. It needs merge 15 (the retry after a decline) and merge 47, and
it holds merge 47's own line: with an empty set in place of the lock files at the second call of `buildLocally`, the
request from the builder that Nix starts waits and the test fails, by itself and behind a daemon; with no external
builder named, the case fails at its check that the program ran (both measured). So that a daemon has the feature,
the commit adds `external-builders` to the features the test enables: its one change to a line of the branch.
The second, after merge 40, is "tests/functional/build-hook-waiting: a connecting hook with an eval store": a case
of `build-hook-waiting.sh` in which two derivations that are in the evaluation store only are built through a
`unix://` machine. It needs merge 13 (a hook is given a derivation that is not in the build store, and Nix copies it
there once the hook has accepted) and merge 38 (the hook says that it is connecting), and two of merge 38's five
conflicts are in that code; `eval-store-remote.sh`, merge 13's own test, uses an ssh-ng machine, whose hook is
silent, and needs the sandbox. With merge 13's copy removed the case fails, and the suite without the case passes
where there is no sandbox (measured).
The first is between merge 26 and the merge of `master` 96084b82ab, "tests/functional/dyn-drv: build three-layer paths over the
daemon too": it replaces the local-store-only guard of two of merge 18's tests,
which need merge 19 to run over the daemon. The daemon must also have merge
18's fix (2.35.6 fails them), hence `requireDaemonNewerThan "2.36pre"`. Risk:
merge 18's fix is not upstream (NixOS/nix#16459 is open); once daemonCompat's
daemon is an upstream 2.36 without it, the guard passes and the two tests fail
there, so the guard must then name a version with the fix.
The same risk holds for merge 22's `tests/functional/dyn-drv/build-built-drv-foreign-path.sh`
and `build-built-drv-foreign-path-substitute.sh`, which are guarded by
`requireDaemonNewerThan "2.37pre"`. Their fix (in `DerivationTrampolineGoal`)
exists only in this fork, but an upstream `master` daemon built after "Bump
version" (3705f35ddc, 2.37.0pre) passes that guard without it, so the two tests
would fail against such a daemon. The same bump makes this branch's own daemon
pass the guard: since the merge of 96084b82ab, `daemonCompat`'s run against
this build's daemon runs `build-built-drv-foreign-path.sh`, which it skipped
before (`build-built-drv-foreign-path-substitute.sh` is still skipped there).
The same risk holds for merge 32's `tests/functional/fixed-add-own-output.sh`,
guarded by `requireDaemonNewerThan "2.37.0pre20261120"`, and for merge 35's
count of lock rounds in `tests/functional/build.sh`, guarded by
`isDaemonNewer "2.37pre"`: both fixes exist only in this fork, and
`daemonCompat` also runs against Nixpkgs' `nixVersions.latest` and `stable`
(`packaging/hydra.nix`). Both are older than 2.37 today, so the two checks are
skipped there; once one of them is a 2.37 release, it passes both guards
without the fixes, and the checks fail against it.
The same holds for merge 44's case of a trusted substituter in
`tests/functional/ca/signatures.sh`, which is guarded by
`isDaemonNewer "2.37.0pre20261128"`: a daemon of at least that version
without the fix fails it. A build of this branch has that date or a later
one in its version, so `daemonCompat`'s run against this build's own daemon
runs the case.
The same holds for merge 47's `tests/functional/recursive-enclosing-lock.sh`,
guarded by `requireDaemonNewerThan "2.37.0pre20261128"`: its fix exists only
in this fork, and a daemon of at least that version without it fails the
test (it fails at its first row on this tree with the goal's question taken
out; no such daemon was run). This build's own daemon passes the guard.
The same holds for merge 49's `tests/functional/ca/record-only.sh`,
guarded by `requireDaemonNewerThan "2.37.0pre20261129"`: its change exists
only in this fork. The guard's date is the day on which 68c30509d6, this
branch before merge 49, was committed, so a daemon built from that commit
passes the guard without the change (`builtins.compareVersions` of its
version, `2.37.0pre20261129_68c3050`, against the guard is 1; no gate runs
such a daemon). This build's own daemon passes the guard, and against the
daemon of Nixpkgs' release the test skips.
Merge 54's `tests/functional/fixed-add-own-output-sandbox.sh` has the same
guard, and the same holds for it: a daemon built from a commit of that day
without merge 54 passes the guard and does not have the change.
The `integration: describe the merged branches` commits only add or update
this file and `maintainers/integration-status.sh`.

## Known state

- Since the merge of upstream `master` 6fa1defb4d: `initPlugins()` throws
  on a second call, where it used to fail an assertion; merge 2 passes it
  to `buildChildMain`, whose build child calls it at most once, when a
  builtin builder is not registered (`builtin-builder.sh`). Upstream's
  clang-tidy configuration rejects `std::filesystem::read_symlink` in
  favour of `nix::readLink`; merge 1 (ldso-self-exe) calls it, with an
  error code, in `src/libutil/current-process.cc`. clang-tidy is not
  among this flake's checks, so nothing here fails on it.
  `nix_build_child_main` (merge 2) is not marked `NIXC_NOEXCEPT` as
  upstream's C API functions now are.
- Since the merge of upstream `master` db56506773: this branch's
  packaged components are built without link-time optimisation.
  Upstream's "packaging: Drop LTO" removed from
  `packaging/components.nix` the `preConfigure` that added
  `-Db_lto=true` to the meson flags of a component built as `release`
  or `minsize`, on every host but Windows, Cygwin and a static one.
  No merged branch changes that file or sets the flag elsewhere.
  What it does to a gate: a packaged component is built from its own
  sources, so a new tip rebuilds only the components that it changed
  and what depends on them; this merge changes the derivation of
  every component for a host that is not static, the ones no commit
  touched included, and with them everything built from them: the
  package checks, the daemon compatibility runs, the Nix of the
  NixOS VM tests. The static (musl) components were built without
  the flag before and do not change by it (evaluated for
  x86_64-linux at the commit before the merge and at the merge:
  `nix-store` loses the flag from its `preConfigure` and is another
  derivation, `nix-store-static` is one and the same derivation).
  Without the flag the components' link steps are shorter and the
  programs that the checks run are not optimised across translation
  units; neither was measured, and no check measures speed.
  The merge's other change that a check can see is upstream's "give
  user-envs programs a real interpreter", which hands `shell` to the
  builder of `tests/functional/user-envs.nix`. No merged branch
  changes that file, its builder script or `user-envs.sh`; the test
  passes on this tree in a development build (measured).
- The gate of da34491316, this branch before merge 39 (142 targets on
  x86_64-linux: this flake's checks, its default package, the static
  functional suite, 15 NixOS VM tests, and the checks, packages and
  system closures of three other projects built with this Nix): 140
  succeeded, and da34491316 was not
  pushed by itself because of one of the other two.
  `hydraJobs.tests.spawn-program-root`, the VM test of row 2
  (`tests/nixos/spawn-program-root.nix`), was not built. It builds
  libutil's unit tests a second time with ASan and UBSan, with GCC, and
  that build did not compile `src/libutil-tests/filename.cc`, which came
  with the merge of `master` 6fa1defb4d: row 39's description says why.
  Control: the same test at 78e3105524, before the merge of `master`,
  was built and passed. The unit-test derivation in question is one and
  the same at every first-parent commit from that merge of `master` to
  da34491316 and another one at 78e3105524, so no later merge changes
  it. Merge 39 is the fix: see the gate of 16546f9d68.
  The second was the `clang-tidy` check of one of the other projects,
  which rejects a line of that project's own test source as it did at
  78e3105524 and before: not a finding about this branch.
- The gate of 16546f9d68, this branch with merges 39 to 41 (the same
  142 targets, one of the other projects at a newer commit of its
  own): all 142 succeeded. `hydraJobs.tests.spawn-program-root` was
  built and passed, its unit tests compiled with ASan and UBSan.
  `functional_root` ran merge 41's lines of `timeout.sh` under a
  sandbox with build users and passed. The `clang-tidy` check of the
  other project passed: the line it rejected is gone at that
  project's newer commit, so the change is that project's, not this
  branch's.
- The gate of f6dd2170be, this branch with merges 42 to 46 (the same
  142 targets): all 142 succeeded. It was merge 46's first run on
  x86_64-linux: in the package checks, the static one included,
  `external-builders-floating.sh`, `ca/scratch-path.sh` and
  `linux-sandbox-floating.sh` passed, the last not skipped. Behind a
  daemon and in the VM functional tests the three skip. Two VM tests
  of one of the other projects built floating content-addressed
  derivations with this Nix through the daemons of NixOS machines and
  passed; that those builds had build users is NixOS's default, not
  read from a log. `hydraJobs.tests.spawn-program-root` passed with
  merge 42's assertion in it. The gate says nothing about the order
  of deployment (see merge 46 and Tribuchet below): the farm's own
  Nix ran its builds, and this branch's Nix ran only inside tests.
  aarch64-linux was not run.
- The gate of 68c30509d6, this branch with merges 47 and 48, the
  merge of `master` db56506773 and the third integration-only commit
  (the same 142 targets): all 142 succeeded. In the package checks,
  the static one included, `linux-sandbox-floating.sh` passed with
  merge 48's line in it, not skipped, and
  `recursive-enclosing-lock.sh` passed, with its case of a declined
  build. The latter also passed behind this build's own daemon in
  the daemon compatibility runs; against the daemon of Nixpkgs'
  release it skips by its guard, and it skips in the VM functional
  tests. The `local-overlay-store` suite ran in every build, but for
  `stale-file-handle.sh`, which skips there, and skipped whole in
  the VM functional tests. The components of this branch's own
  packaging were built without `-Db_lto=true`, as the entry on the
  merge of `master` says. One of the other projects builds this
  source through a packaging that still sets the flag, so its checks
  ran this Nix with it; another's profile-guided package lost
  meson's option and keeps `-flto` in compiler and linker flags of
  its own (both read from the gate's planned derivations).
  aarch64-linux was not run.
- The gate of 9dd32cf78f, this branch with merges 49 to 53 and the
  fourth integration-only commit, in a narrower scope than the gates
  above (13 targets on x86_64-linux: the default package, pre-commit,
  the daemon compatibility runs, the static functional suite, the
  functional suite and the store unit tests as checks, the five VM
  functional tests and two of the remote-builder tests; none of the
  other projects' checks): all 13 succeeded. `ca/record-only.sh`
  passed in the package checks, the static one included, and behind
  this build's own daemon, and skipped against the daemon of
  Nixpkgs' release and in the VM functional tests. One program held
  the unit tests of merges 47, 49 and 50 and of the fourth
  integration-only commit, and passed. In the VM functional tests
  `build-child.sh` passed for root and for the trusted user and
  skipped in the other three, and `through-loader.sh` skipped in all
  five and failed in none: patchelf is on their runner's PATH.
  aarch64-linux was not run.
- The gate of 29cc9be38e, this branch with merge 54 and the fifth
  integration-only commit, in the same scope of 13 targets: all 13
  succeeded. `fixed-add-own-output-sandbox.sh` passed in the package
  checks, the static one included, and behind this build's own
  daemon, where the test's daemon makes the sandbox; it skipped
  against the daemon of Nixpkgs' release and in the five VM
  functional tests. Where it passes, its builds were sandboxed: its
  row in which the builder makes `$out` after its add ("after nar")
  fails without a sandbox, with "mkdir: cannot create directory …:
  File exists" (measured in a development build where Nix falls back
  to building without one; a review measured the same behind a
  daemon). The test does not set `sandbox-fallback` to false, so
  where Nix falls back it fails at that row, with a message that
  does not name the reason.
  What that gate did not run of merge 54: anything with build users
  (both own-output tests skip in the VM functional tests); any
  system but x86_64-linux, although `registerOutputs()` is common
  code and `ChrootDerivationBuilder::cleanupBuild()` is also the
  FreeBSD builder's; the new test from a development build under a
  sandbox; `--check` or `--repair` of a derivation whose builder
  adds its own output; the checks of the wider gates that are
  outside this scope (the remote-builder tests against older Nix
  versions, `spawn-program-root`, and `run-without-pidfd`, which
  runs three tests of the functional suite with `pidfd_open()`
  disabled, the new test not among them); and the other projects'
  checks.

- Tests without a time limit of their own. Since merge 37
  `build-child-faults.sh` has none: a Nix that hangs in it keeps the test
  waiting until the test's runner ends it. `meson test` does, after 300 s
  per functional test. A package build does not: Nixpkgs' meson hook runs
  the check phase with `--timeout-multiplier=0`, so there the hang lasts
  until the `timeout` or `max-silent-time` of the Nix that runs the build,
  if it sets one, and under `checkPhase` in the development shell until
  the developer ends it. The same holds for merge 36's two builders in
  `external-builders.sh` that wait for each other. Merge 34's unit test
  sets no limit either: a regression leaves it waiting for a lookup that
  the test's cache holds, which `meson test` ends after 30 s and, in a
  package build, Nix's `stalled-download-timeout` after 300 s.
  Merge 54's `fixed-add-own-output-sandbox.sh` runs the builds of
  merge 32's `fixed-add-own-output.sh` in a sandbox as well. That
  test ends a build whose process waits for the output lock it holds
  once `/proc/locks` shows the wait; a wait that the watch does not
  see goes on, and in a package build nothing ends it, since `meson
  test` runs there without time limits. The six builds that the
  sandbox test adds of its own (four of a flat file, two whose
  builder makes `$out` as well) run without that watch. Merge 55's
  `build-child-kept-server.sh` has no limit of its own either.
  The first case of merge 38's `build-hook-waiting.sh` has no limit
  either: without the wake-up when a remote build ends, or if a remote
  build's output were no longer relayed, it waits for a line that never
  comes. A tree that lacks that wake-up must not be given to a package
  gate.
  The same test's case of two machines that cannot be connected to
  has no limit either: a Nix in which a goal takes the hook it
  already holds a second time and does not crash on it never ends
  that case's build, and no check fails (measured with a stand-in by
  a review of the branch's commit).
  The lines that merge 41 adds to `timeout.sh` have no limit either.
  They read Nix's output up to the report that another build was timed
  out, and only then let the builder that they hold go on. So they wait
  for ever, instead of failing, with a Nix that no longer reports a
  failed dependency while other builds run; with one that does not time
  a silent build out while another builder is still setting up (the
  script's earlier lines have one build at a time and pass on it); and
  with one that reads `netrc-file` in its own process before it starts
  the build child. They also wait if the test's own shell ends between
  opening the FIFO and releasing it, and (not reproduced) if a build
  child that is more than 2 s late has resolved the FIFO's name before
  the test renames it and opens it after the test has closed it. The
  first four were measured with stand-ins in one review of the commit;
  the other review measured the first two and read the third and
  fourth. The commit's message names the first and, of the second,
  says that the earlier
  lines fail first, which holds only for a Nix that never applies
  `max-silent-time`. In the package checks (`nix-functional-tests`, also
  the static one) such a wait is a hang of the build; in the
  `run-without-pidfd` check and in the NixOS VM tests `meson test` ends
  it after 300 s. A tree with one of the first three must not be given
  to a package gate.
  Merge 46's `external-builders-floating.sh` and
  `linux-sandbox-floating.sh` have no sleep and no limit either: each
  holds one builder and waits for a line from a second build that is
  told the same path. With a Nix in which the second build waits for
  the first (a wait or a lock keyed by the path that builders are
  told), the first script does not end (measured by the series'
  author with stand-ins, outside any gate; for a lock file it fails
  at an earlier check instead), and the second has the same shape
  (derived by the author, never run). A tree with such a wait must
  not be given to a package gate.
  What a check that fails leaves behind is the subject of the
  series' last two commits: a builder that a script holds has opened
  the FIFO it will wait on before it reports, and the scripts read
  the line of every builder they hold before they check one, so a
  failing check leaves no builder waiting for a writer; and after a
  build that the script itself has waited for, a missing line fails
  the test at once, where it was read and waited for (measured by
  the series' author and its reviews with a planted delay and with
  plants; here one plant was run once, and the test ended with and
  without the change, so that run shows nothing). Not run by anyone:
  a failing row with a builder held under a real chroot.
- Rows 2 and 37 merge `nix-fix/fork-safety` at ca173f4d61 and at
  48c26b6fbf, two commits later, and rows 53 and 56 its next commits;
  `integration-status.sh` compares only the newest of them, row 56,
  with the branch's tips, as for the pairs below. When row 56 was
  merged both tips, the local one and this fork's, were at row 53's
  9d1fed494b, which the script reports as OLDER.
  Rows 38 and 40 merge `nix-fix/build-hook-handshake` at 70390d8cbe and
  at 6142a7ee6f, and rows 36 and 41
  `nix-fix/builder-setup-in-worker-loop` at f015f7b15f and at
  ec4ef44fe6, each one commit later; the script again compares only the
  later row of each pair. The tips of these two branches are at the
  later commits.
  Rows 39 and 42 merge `nix-fix/filename-literal-ubsan` at f3882b79f6
  and at 448fcd00a0, one commit later, in the same way. When this was
  written this fork's tip of that branch was still at f3882b79f6,
  which the script reports as OLDER; 448fcd00a0 becomes the fork's tip
  in the push that carries this merge.
- Merge 37 (from the pointed review of ea80f0ec99; read in the code,
  not reproduced): the interrupt check it adds to `spawnBuildChild`
  throws after the request for a build child was sent. The build child
  server still starts that child, and nothing reaps it, because the
  exception passes the code that waits for a child the server did not
  report. It stays a zombie until Nix exits, which matters only for a
  process that goes on after an interrupt.
- Merge 38, before it is run for real: nobody has measured many hooks
  connecting at the same time on the gRPC path. A hook whose connection
  fails does not try again: it prints `cannot build on`, gives the
  machine up and, with no other machine, declines, and with
  `--max-jobs 0` the build then fails. Upstream, hooks connected one at
  a time; with merge 38 as many as the machine has free slots connect at
  once (64 to the farm's hub). Before an integration build with this
  merge becomes the farm's daemon or a client's Nix, 64 or more new
  derivations go through the hub with a check that no `cannot build on`
  line appears. The three figures in the branch's commit message are
  one run of the unpatched Nix through a gRPC machine. The stream's own
  rig, whose results are not in that message, used `unix://` machines
  and an earlier form of the change. Nothing has been timed with
  70390d8cbe.
- Merge 38, behaviour that no test pins (by the branch's notes). The
  wake-up when a hook that had accepted is destroyed (a log limit, a
  cancelled goal; not a timeout, which Nix does not apply to a hook):
  every remote build in the test ends the ordinary way. And that a goal
  destroyed while its hook connects is unregistered. Until merge 40 the
  `!hook &&` in `tryBuildHook` was in this list too, which makes a goal
  ignore a second "connecting" from the hook it already holds
  (`nix __build-remote` says it once per machine it tries); the test's
  case of two machines that cannot be connected to now pins it,
  through a crash: without the guard Nix ends that case's build with a
  segmentation fault after the first of four `cannot build on` lines,
  and the test fails there (measured at 16546f9d68, 6 of 6 runs, by
  the review of that commit). A second take that does not crash would
  hang the case instead: see the entry on tests without a time limit
  of their own.
- Merge 38, a wait without a limit. A hook that has said "connecting"
  and then never answers is waited for by its goal for ever: Nix
  applies neither `timeout` nor `max-silent-time` to a hook, so the
  build does not end, and the goal keeps its output locks meanwhile,
  so another Nix process that wants the same output waits as long
  (measured by the pointed review of da34491316: still waiting after
  8 s, released when the hook was killed). This is narrower than
  before the merge, when such a hook blocked every goal of the worker;
  new is only that several goals can hold their locks this way at
  once.
- Merge 38, as designed (measured by the pointed review of
  da34491316). When Nix stops, each connecting hook that ignores
  SIGTERM costs up to `build-hook-kill-timeout` (500 ms), one after the
  other, so up to 32 s for 64 of them. That Nix does not block while a
  hook connects was pinned at da34491316 by one check of the test, that
  the second build's hook is started before the first has accepted.
  Now three checks pin it: that one, the same check in the
  integration-only case with an evaluation store, and the count of
  `cannot build on` lines in the case of two machines (2 instead of 4
  when Nix blocks). With a Nix that ignores the hook's message the
  first fails, and with the first switched off the second does
  (measured by the review of 16546f9d68; the third by a review of the
  branch's commit).
- Merge 38, slots that come free without a wake-up for a goal that
  could use them. Each is bounded by `build-poll-interval`, and none is
  worse than upstream, which only polls. A hook that said "connecting"
  answers decline or postpone. Such a hook dies, and its goal fails. A
  hook has accepted and the copy of the derivation from the evaluation
  store throws (merge 13), so the hook is destroyed before the goal is
  where it would wake anyone; only this merged tree has that one. A
  hook that could not connect to its first machine answers "postpone"
  for the next one, and the build that held that machine's slot has
  ended in the same round of the worker's poll or an earlier one: the
  wake-up came before the goal was among those that wait. The first
  goal of the waiting set takes each wake-up while it is first, whether
  or not it can use the slot. A build of another Nix process ends.
  (The second to fourth are from the two reviews of da34491316, read in
  the code and not reproduced.)
- Merge 38's own test, `build-hook-waiting.sh`, skips itself on NixOS
  and behind a daemon, so `daemonCompat` and the VM functional tests do
  not run it. It is not the only test in which a hook says
  "connecting": `binary-cache-build-remote.sh` takes such a hook too,
  in the plain functional suite and behind a daemon, so in the
  `daemonCompat` runs as well (measured by the pointed review of
  da34491316), and by their machine lists so do the tests built on
  `build-remote.sh` (read, not run: they need the sandbox). The VM
  remote-build tests use ssh machines, for which the hook stays silent.
  A regression in which a goal that has taken its hook never gets the
  rest of the answer therefore hangs, without a time limit in a package
  build, in both tests, and for `binary-cache-build-remote.sh` also in
  the `daemonCompat` runs.

- Merge 30 and external builders: the worker does not apply `timeout` or
  `max-silent-time` to an external builder (merge 15). An external builder
  that closes its output and keeps running is now waited for rather than
  killed, so only its own timeouts bound it (`external-builders.sh`
  tests the wait). That test's `--timeout 120` therefore doesn't bound
  its builder here: a regression that never ends such a build would hang
  the functional tests rather than fail them. Merge 2's build child server
  forks Linux builders with `CLONE_PARENT`, so the builder stays this
  process's unreaped child, which the pidfd requires.

- Rows 24 and 25 are ports onto this base of their reviewed commits, which
  were made on a candidate with a newer `master`: `nix-fix/release-evaluator`
  636063591c of 84018b2acf (the same added and removed lines; only the
  context of its `tests/functional/meson.build` hunk differs, and the result
  of merge 24 is that file as reviewed), and `nix-fix/build-remote-substitutes`
  de424e280b of 658c2974f8 (the same patch-id; its trailer reads
  Assisted-by instead of Co-Authored-By, the rest of its message is the
  reviewed one).
- `nix-fix/client-store-setting` 4cf9353cae has the tree of its reviewed
  commit b5d0df27cd; only its message was reworded.
- The previous integration,
  `ba52427a18d81bae36ce3efc24de3a0fc6c96dff`, merged `nix-fix/build-remote-upload-lock`
  at af1d009c12 while the branch was at 326f70eaa9 (a rewrite, not a
  descendant, differing only in `tests/functional/build-remote-upload-lock.sh`),
  so `integration-status.sh` reported row 16 REWRITTEN for it. Row 16 now
  merges 326f70eaa9.
- Rows 26 and 27 merge the same branch, `nix-fix/client-store-setting`, at
  4cf9353cae and at its next commit 121bf01f5c, the branch's tip;
  `integration-status.sh` compares only the newer merge with the branch's
  tips and reports a tip still at 4cf9353cae as OLDER. Rows 24, 28 and
  45 (`nix-fix/release-evaluator`, three commits one after the other),
  rows 3 and 29 (`nix-fix/builddrv-repair`), rows 46 and 48
  (`nix-fix/floating-scratch-path`), rows 1 and 52
  (`nix-fix/ldso-self-exe`) and rows 2, 37, 53 and 56
  (`nix-fix/fork-safety`) are of the same kind.
- Rows 9 and 33 are two revisions of one change under two branch names:
  `nix-fix/u98-storepath` stays at 20102598eb, and
  `eval-store-copy-from-build-store` (2e385bdf57), a rewrite of that
  commit on a newer upstream `master` and not a descendant of it, is the
  head of the change's upstream pull request. After merge 33 the change's
  own lines are that head's. `integration-status.sh` knows a branch by
  its name, so it checks the two rows separately, each against its own
  branch's tips, and does not report row 9 as superseded as it does rows
  1, 2, 3, 24, 26, 28, 36, 37, 38, 39, 46 and 53; it would report
  `nix-fix/u98-storepath` only if that branch moved.
- Every merged branch exists in this fork, and this branch merges its tip:
  the branches are what integration is made of, and each is the source of
  its upstream PR. When this was written the branch of row 55 was
  not in this fork yet, and the branch of row 56 was there without
  that row's commit (at row 53's). Row
  46's branch was
  made on this branch, not on upstream `master`: as it is, it holds
  rows 1 to 33 too. The branches of rows 49 and 51 are of that kind
  as well: one and two commits on f6dd2170be, a commit of this
  branch, so each holds rows 1 to 46 too. Row 54's branch stands on
  5a3129e1fe, this branch's merge of row 32, and so holds rows 1 to
  32 too. Row 55's branch is one commit on 68c30509d6, this branch
  before merge 49, and so holds rows 1 to 48 too.
- The database of the lookup cache has a name of this branch's own
  since merge 43, `binary-cache-v9-integration.sqlite`. Nothing but
  the name separates the files of builds that differ in the cache's
  schema or in its key, so the rule is: one name, one schema and one
  key rule, among all trees whose builds can meet in a cache
  directory. When a merge conflicts on that line (upstream's next
  number, or another branch's schema), the resolution is a NEW name
  of this branch's own: never upstream's name, and never the old
  name with the new schema or key. Two sides that make the same
  rename merge without a conflict, which is why the name here is not
  of upstream's form.
  No test here can see another tree's use of a name: the branch's
  two tests pass if the name goes back to the branch's
  `binary-cache-v9.sqlite` (measured), and no other test names the
  database. What holds the rule is a check at every merge and rebase
  of this branch: a script, kept with the notes in the repository
  where the merges are made, reads the name, the schema text and the
  key rule at every ref and at every first-parent commit behind the
  candidate, and fails if the candidate's name is written anywhere
  with another schema or key rule. Controls (measured): it fails for
  merge 43 without its one line, where 25 refs write
  `binary-cache-v9.sqlite` otherwise, and for the name of merge 43
  kept with a changed schema; it passes for a new name with that
  schema. It reads the schema from the SQL text and the key rule from
  the use of `diskCacheKey`; a change that it cannot see by those
  needs a new name all the same.
- Merges 43 and 44, as decided: `trusted` is not part of the lookup
  cache's key, so a URL listed with and without `trusted=1` shares
  its entries. An answer that a URL gave while it was not trusted,
  and that was refused for want of a signature, stays in the cache
  and counts as that URL's answer once the URL is marked trusted, for
  as long as the entry lives and without the server being asked
  again: an unsigned path (measured by the author of merge 43's
  commit) or an unsigned build trace entry (measured by a review of
  merge 44's commit); neither was rerun on this tree. It matters only
  where whoever answers at the URL changed in between. Wiping the
  cache when a URL is first marked trusted closes it (the manual's
  command under `narinfo-cache-negative-ttl`).
- Merge 46 and Tribuchet: the order in which the two are deployed.
  Tribuchet's side goes onto the farm first. Only then may a build of
  this branch become the Nix of a hub whose external builder is
  Tribuchet (the farm's). Pushing this branch deploys nothing.
  What changed: for a floating content-addressed derivation that is
  not impure and not for a Darwin system, the `build.json` that an
  external builder is handed is now of version 2: `hostOutputs`
  names, under a root that Nix makes for this build alone, the place
  where the program must leave each output, which is not where
  `outputs`, the path the builder is told, lies in the store; and the
  program must run the builder so that no other build can see or
  write the path it is told. For every other derivation the document
  is of version 1 and the two places are the same. A program that
  knows only version 1 must refuse a version 2 document.
  What the wrong order does, a Nix from this branch beside today's
  Tribuchet: Tribuchet's attach refuses every version but 1 (read in
  its `build_json.rs`), so the first such derivation is refused with
  "unsupported build.json version 2" before its builder runs. That
  is not the failure of one build. It ends the whole build request
  with status 1, with `--keep-going` or without, and what the request
  had not finished by then is not built. A review of f6dd2170be acted
  this out with a program that says Tribuchet's words and exits: four
  requests for a floating and an input-addressed derivation, with and
  without `--keep-going`, each ended with status 1 and the message
  "… failed with exit code 1, previous messages: tribuchet:
  unsupported build.json version 2"; nothing was left behind and
  nothing hung. No such build was run through Tribuchet itself.
  Tribuchet's side of version 2 is designed and not deployed.
- Merge 46, not run by anyone: the series with build users, and
  through a daemon. Its three test scripts skip behind a daemon and
  on NixOS, so `daemonCompat` and the VM functional tests do not run
  them, and the package's check has no build users. One line of the
  series is for build users only: an external build's directory for
  its outputs is given to the build user.
- Merge 46, lines that no test pins (by the series' record: each
  was changed and every test that runs without a sandbox passed).
  The line for build users just named. The status of the refusal,
  `InputRejected`: a client inside the build ends with status 1
  whatever it is. That the removal of a fallback path, and the root
  of an external build, use the store's real directory and not its
  logical one: the tests' stores have one directory for both. That
  the refusal also asks about an output without a known path, which
  `isFloating()` implies today. What `linux-sandbox-floating.sh`
  asserts is pinned only where that test runs: it needs the sandbox
  and a Nix from the store, so it runs in the package's check and
  skips in a development build.
- Merge 46, the two findings that were left for one more commit on
  the branch (a builder's `nix` read the host's configuration; a
  failure inside one of the tests' own functions was not named by
  the harness): merge 48 is that commit. See its row and its
  resolution entry, which also says what of it nobody has run.
- Older than merge 46 and not changed by it (found by a review of
  the series, measured on its tip and on its base, not rerun on this
  tree): `nix-build --repair` of a floating output whose content is
  corrupted does nothing and ends with status 0. A fix is designed
  apart from the series; it is not in this branch. The other defect
  that the same review found, a build that asks through recursive
  Nix for its own derivation and never ends, is what merge 47 fixes.
- Merge 47, what holds it and what does not. The merge's own line
  is held by the case that the third integration-only commit adds to
  the fix's test (see the resolutions). The lines for Windows (`src/libstore/windows/pathlocks.cc`) are
  compiled by no target of the gate. The fix's test skips on NixOS,
  so the VM functional tests do not run it; behind a daemon of this
  build it runs (measured when the merge was made). Two of
  its rows, the ones about a wait that no line of Nix shows, run
  only where `/proc/locks` exists. It polls with a sleep of 0.1 s
  and has no limit of its own: it ends a build that waits for a lock
  an enclosing build holds as soon as it sees the wait, by Nix's
  "waiting for lock on" line or in `/proc/locks`, and fails; its row
  about a sibling waits until Nix reports that wait or the request
  has ended. A Nix that neither refuses nor shows its wait in one of
  those two ways would hang it, in a package build without a limit.
- Merge 54, not run by anyone: anything of it with build users. By
  reading, `registerOutputs()` takes an output of a fixed-output
  derivation that became valid during a normal build before it
  comes to the check that an output is owned by the build user, so
  with build users a build whose builder adds its own output now
  passes where row 32 alone rejected it for its ownership. Both
  own-output tests skip on NixOS, so the VM functional tests do not
  run them, and the package's check has no build users. Not run by
  anyone either: `--check` or `--repair` of a derivation whose
  builder adds its own output. That a repair does not take a path
  that is valid is held by the branch's line in `check.sh` (with
  the mode condition of the take removed that test fails; measured
  by a review). No test holds that an output taken this way keeps
  the record that its add made (a review measured that it does), and
  no row asserts that a failed sandboxed fixed-output build leaves
  nothing at its path: the rows assert that a valid path keeps its
  bytes.

## How to check staleness

Run `maintainers/integration-status.sh` (no network; fetch first if you
want the remotes' current state). It reads the merged branches and shas from
the merge commits themselves, cross-checks them against the table above,
and for every branch prints the merged sha, the local and `origin/` tips
that exist, and whether each is UP-TO-DATE, BEHIND (n commits), REWRITTEN
(the tip no longer contains the merged sha) or MISSING. It also says how far
the merged `master` (the newest "Merge upstream master" merge's, else the
base) is behind `master`, `origin/master` and `upstream/master`. It exits
non-zero if anything is not up to date or the table, or the "Merged
`master` commit" line, disagrees with the merges.
