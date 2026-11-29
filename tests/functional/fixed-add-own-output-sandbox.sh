#!/usr/bin/env bash

source common.sh

# A fixed-output derivation whose builder adds its own output to the store,
# built in a sandbox. What the add made valid is not put where the builder
# writes its output.

requireSandboxSupport

TODO_NixOS

requireDaemonNewerThan "2.37.0pre20261129"

enableFeatures 'recursive-nix dynamic-derivations ca-derivations'
restartDaemon

NIX_BIN_DIR=$(dirname "$(type -p nix)")
export NIX_BIN_DIR

sandbox=(--option sandbox true --option sandbox-build-dir /build-non-standard --option extra-sandbox-paths /nix/store)

# The output is one flat file.
# usage: ownFile <status of the build> <arguments of the fixture>...
ownFile() {
    local status=$1
    shift
    printf %s "own file $*" > "$TEST_ROOT/own-file"
    args=(--file ./fixed-add-own-file.nix --argstr salt "own file $*"
          --argstr hash "$(nix hash file "$TEST_ROOT/own-file")" "$@")
    out=$(nix eval --raw "${args[@]}" outPath)
    expect "$status" nix build -L --no-link "${sandbox[@]}" "${args[@]}"
    nix-store --verify-path "$out"
}
# The builder fails after its add: the path keeps its bytes.
ownFile 1 --arg fail true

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
