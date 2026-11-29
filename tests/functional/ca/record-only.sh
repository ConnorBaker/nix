#!/usr/bin/env bash

# A derivation whose builder is `record-only` has no builder. Nothing ever
# builds it, so an entry of the build trace for it stands in for no build,
# and a build may register one through recursive Nix.

source common.sh

requireDaemonNewerThan "2.37.0pre20261129"

enableFeatures "recursive-nix impure-derivations"
# The entries here are written by hand, so nothing has signed them.
echo "require-sigs = false" >> "$test_nix_conf"
restartDaemon

cache=file://$TEST_ROOT/cache

# key TAG [CHANGE]: add a derivation `rk` for which a build may register
# an entry, changed by the jq filter CHANGE
key() {
    jq -n --arg tag "$1" --arg system "$system" '{
        name: "rk", version: 4, system: "record-only", builder: "record-only", args: [], env: {$tag},
        inputs: {srcs: [], drvs: {}}, outputs: {node: {method: "nar", hashAlgo: "sha256"}}
    } | '"${2-.}" | nix derivation add
}

# object CONTENT [MODE]: add a file with the name of `rk`'s output, and by
# default with its method
object() {
    echo "$1" > "$TEST_ROOT/object"
    nix store add --name rk-node --mode "${2-nar}" "$TEST_ROOT/object"
}

# offer KEY OBJECT [OUTPUT [SIGNATURE]]: put the key's text and the object
# into the file cache, with an entry "the key's output is the object"
offer() {
    nix copy --to "$cache" "$1" "$2"
    local entry
    entry=${cache#file://}/build-trace-v2/$(basename "$1")/${3-node}.doi
    mkdir -p "$(dirname "$entry")"
    echo "{\"outPath\": \"$(basename "$2")\", \"signatures\": [${4-}]}" > "$entry"
}

first=$(object first)
node=$(object node)

# A derivation that has a builder, not built here
dep=$(nix-instantiate --expr "with import $config_nix; mkDerivation {
    name = \"rk-x\"; buildCommand = \"echo ran > \$out\";
    __contentAddressed = true; outputHashMode = \"recursive\"; outputHashAlgo = \"sha256\"; }")
withDep=".inputs.drvs[\"$(basename "$dep")\"] = {outputs: [\"out\"], dynamicOutputs: {}}"

## The goal does not build such a derivation. But for one, these have
## this machine's system, for which a builder would be started here.

here=".system = \$system"

# neverBuilt KEY [ARG...]: a request for the key's output fails before
# anything is built or locked
neverBuilt() {
    expectStderr 1 nix build --no-link "$1^node" "${@:2}" > "$TEST_ROOT/log"
    grepQuiet "its builder is 'record-only'" "$TEST_ROOT/log"
    grepQuietInverse "building '" "$TEST_ROOT/log"
    [[ ! -e $1.node.lock ]]
}

# held TAG: a key with an entry, which names an object of its own
held() {
    local key
    key=$(key "$1" "$here")
    offer "$key" "$(object "$1")"
    nix copy --no-check-sigs --from "$cache" "$key^node"
    echo "$key"
}

# Without an entry: its input is not built either
neverBuilt "$(key input "$here | $withDep")"

# An impure one
neverBuilt "$(key impure "$here | .outputs.node.impure = true")"

# With an entry, when a rebuild is asked for
neverBuilt "$(held rebuild)" --rebuild

# With an entry whose object is corrupt, when a repair is asked for
corrupt=$(held corrupt)
object=$(nix build --no-link --print-out-paths "$corrupt^node")
chmod u+w "$object"
echo corrupt >> "$object"
neverBuilt "$corrupt" --repair

# With an entry whose object is gone
gone=$(held gone)
nix-store --delete "$(nix build --no-link --print-out-paths "$gone^node")"
neverBuilt "$gone"

# One with the system `record-only`, for which a build may register an entry
neverBuilt "$(key registrable)"

# A substituter's entry answers the request
substituted=$(key substituted "$here")
offer "$substituted" "$node"
[[ $(nix build --no-link --print-out-paths "$substituted^node" --substitute --substituters "$cache") == "$node" ]]

## A build registers an entry.

# inBuild NAME SCRIPT: run the script in a build
inBuild() {
    NIX_BIN_DIR=$(dirname "$(type -p nix)") nix build --no-link --print-out-paths --impure \
        --file ./record-only.nix --argstr name "$1" --argstr script "$2"
}

one=$(key one)
offer "$one" "$first" node "{\"keyName\": \"k\", \"sig\": \"$(printf 'A%.0s' {1..86})==\"}"
cache=$cache-2 offer "$one" "$node"

# What is refused: a derivation that has a builder, or a system that
# some Nix builds for, this machine's or another
program=$(key program '.builder = "/bin/sh"')
onThisSystem=$(key here "$here")
otherSystem=$(key other '.system = "builtin"')
# ... one that does not stand alone
twoOutputs=$(key two '.outputs.other = .outputs.node')
withInput=$(key input "$withDep")
for k in "$program" "$onThisSystem" "$otherSystem" "$twoOutputs" "$withInput"; do
    offer "$k" "$node"
done
# ... a path that no builder of the derivation could have submitted
otherMethod=$(key method)
offer "$otherMethod" "$(object node flat)"
# ... and a path that is a derivation by its name, which it gets from the
# key or from the output: a request for an output of it would build it
derivation=$(nix store add --name rk-x.drv "$dep")
keyNamesDerivation=$(key derivation '.name = "rk-x.drv" | .outputs = {out: .outputs.node}')
offer "$keyNamesDerivation" "$derivation" out
outputNamesDerivation=$(key derivation '.outputs = {"x.drv": .outputs.node}')
offer "$outputNamesDerivation" "$derivation" x.drv

notes=$(inBuild register "
    cache=$cache
    register first $one
    register again $one
    cache=$cache-2 register differing $one
    register program $program
    register system $onThisSystem
    register other-system $otherSystem
    register outputs $twoOutputs
    register input $withInput
    register method $otherMethod
    register key-names-derivation $keyNamesDerivation out
    register output-names-derivation $outputNamesDerivation x.drv
")

refused() {
    [[ $(tail -n 1 "$notes/$1") == rc=1 ]] && grepQuiet "$2" "$notes/$1"
}

# The entry that is held is taken again, and another for its key is not
[[ $(tail -n 1 "$notes/again") == rc=0 ]]
refused differing "differs from the build traces recorded here"
# The entry is stored without the signature it was offered with
nix store build-trace info "$one^node" --json \
    | jq -e --arg first "$(basename "$first")" 'any(.[]; .value == {outPath: $first, signatures: []})'

refused program "must both be 'record-only'"
refused system "must both be 'record-only'"
refused other-system "must both be 'record-only'"
refused outputs "the only output of its derivation"
refused input "must not have input derivations"
refused method "was hashed with method 'flat', expected 'nar'"
refused key-names-derivation "is a derivation"
refused output-names-derivation "is a derivation"
# No refused registration has left an entry
for k in "$program^node" "$onThisSystem^node" "$otherSystem^node" "$twoOutputs^node" "$otherMethod^node" \
    "$withInput^node" "$keyNamesDerivation^out" "$outputNamesDerivation^x.drv"; do
    expect 1 nix store build-trace info "$k"
done

# An entry stands when the build that registered it fails, and answers
# another build
failing=$(key failing)
offer "$failing" "$node"
expect 1 inBuild failing "cache=$cache; register kept $failing; false"
inBuild lookup "
    nix copy --from $cache $failing
    [[ \$(nix build --no-link --print-out-paths $failing^node) == $node ]]
"
