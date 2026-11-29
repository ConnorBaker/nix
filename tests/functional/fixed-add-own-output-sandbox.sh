#!/usr/bin/env bash

source common.sh

# A fixed-output derivation whose builder adds its own output to the store,
# built in a sandbox. What the add made valid is the build's output: it is not
# put where the builder writes its output, and what a builder left there is
# not moved over it.

requireSandboxSupport

requireDaemonNewerThan "2.37.0pre20261129"

# The builders run the Nix under test, which need not be in /nix/store: the
# directory above its programs is put into the sandbox as well, as
# nested-sandboxing/command.sh does.
sandbox=(--option sandbox true --option sandbox-build-dir /build-non-standard
         --option extra-sandbox-paths "/nix/store $(dirname "$(dirname "$(type -p nix)")")")

# The builds of fixed-add-own-output.sh, with the sandbox.
source ./fixed-add-own-output.sh "${sandbox[@]}"

# The output is one flat file.
# usage: ownFile <status of the build> <arguments of the fixture>...
ownFile() {
    local status=$1
    shift
    printf %s "own file $*" > "$TEST_ROOT/own-file"
    args=(--file ./fixed-add-own-file.nix --argstr salt "own file $*"
          --argstr hash "$(nix hash file "$TEST_ROOT/own-file")" "$@")
    out=$(nix eval --raw "${args[@]}" outPath)
    expect "$status" nix build -L --no-link --post-build-hook "$PWD/build-hook-list-paths.sh" "${sandbox[@]}" "${args[@]}"
    nix-store --verify-path "$out"
}
ownFile 0
grepQuiet "$out" "$HOOK_DEST"
# The builder fails after its add: the path keeps its bytes,
ownFile 1 --arg fail true
# also when the builder had written other bytes to $out.
ownFile 1 --arg fail true --arg other true

# The builder makes $out itself as well, after its add or before it.
for case in "after nar" "before dump"; do
    read -r mkdir add <<< "$case"
    ref=$TEST_ROOT/$mkdir/own-output
    mkdir -p "$ref"
    printf %s "recursive-nix $add" > "$ref/salt"
    args=(--file ./fixed-add-own-output.nix --argstr feature recursive-nix --argstr add "$add" --arg files 0
          --arg par 1 --argstr mkdir "$mkdir" --argstr hash "$(nix hash path "$ref")")
    nix build -L --no-link "${sandbox[@]}" "${args[@]}"
    nix-store --verify-path "$(nix eval --raw "${args[@]}" outPath)"
done

# The builder writes other bytes to $out and ends with 0: what it added is the output.
ownFile 0 --arg other true
