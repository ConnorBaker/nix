---
synopsis: "The output path a floating content-addressed build is told no longer depends on the derivation"
issues: []
prs: []
---

While it runs, the builder of a [floating content-addressed](@docroot@/store/derivation/outputs/content-address.md#floating) derivation is told a provisional path for each output, which is replaced by the final path when the output is registered.
An impure derivation is built as before: its builder is told another, random path at every build.

The provisional path of a floating derivation that is not impure is now the same for its first build, a rebuild and `--check`.
Previously a rebuild was told the path that the output had been given before, or one derived from it, so an output whose content depends on its own path in a way that cannot be rewritten (an ELF build ID, for example) came out different.

Where the build writes under a root of its own, as a sandboxed build on Linux or FreeBSD does, the provisional path now depends only on the store directory, the name of the derivation and the name of the output.
Derivations that differ only in their inputs are told the same paths, so such an output no longer changes whenever an input does.
Outputs that keep their provisional path in a form that cannot be rewritten change once with this version.
A build that is started from inside another build through [recursive Nix](@docroot@/development/experimental-features.md#xp-feature-recursive-nix) and has that build's name and output name would be told the same path, and now fails with "is being built from inside a build with the same name and output".

Without a sandbox and on macOS the provisional path still depends on the derivation.
There it is now removed before a build and after a build that succeeded, so the files of a failed attempt no longer end up in the output of the next one.

An [external builder](@docroot@/command-ref/conf-file.md#conf-external-builders) is given such a root too, except for a Darwin system.
The JSON document passed to it has a new field, `hostOutputs`, which says where the program must leave each output, and its `version` is 2 when that is not where `outputs` says.
A program that accepts a version 2 document must run the builder so that the location the builder writes as `outputs.<name>` is one that no other build can see or write.
A program that knows only version 1 must refuse the document.
