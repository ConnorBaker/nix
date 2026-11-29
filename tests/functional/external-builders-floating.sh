#!/usr/bin/env bash

# Which path a floating content-addressed build is told to write when an
# external builder runs it, and where the program must leave the output.

source common.sh
set -E # so that the harness names a command that fails inside a function too

TODO_NixOS

needLocalStore "'--external-builders' can’t be used with the daemon"

enableFeatures "ca-derivations external-builders recursive-nix impure-derivations"

# Builders talk to this script over two FIFOs, as linux-sandbox-floating.sh
# says: it reads the line of every builder it holds before it checks one, so
# that they end if it stops. Nothing here sleeps or has a deadline: if two
# builds that must run at once do not, it waits for the second one for ever.
sync=$TEST_ROOT/sync
mkdir "$sync"
mkfifo "$sync/up" "$sync/down"
exec 3<> "$sync/up" 4<> "$sync/down"

# The external builder. It records what it is offered, then does what its
# first argument says. It cannot give a builder a view of the store of its
# own: a builder gets the document's environment and the test's NIX_CONF_DIR,
# with `out` where the output must be left and `told` the path it would see.
offered=$TEST_ROOT/offered
program=$TEST_ROOT/program.sh
cat > "$program" <<EOF
#! $SHELL -e
PATH=${PATH@Q}
jq -c '{system, version, outputs, hostOutputs}' < "\$2" >> $offered
if [[ \$1 == version-1-only && \$(jq .version < "\$2") != 1 ]]; then
    echo "unsupported build.json version"
    exit 1
fi
printf "\2\n"
hostOutputs=\$(jq -r '.hostOutputs | to_entries[] | "\(.key)=\(.value)" | @sh' < "\$2")
tmp=\$(jq -r .tmpDir < "\$2")
builder=\$(jq -r .builder < "\$2")
args=\$(jq -r '.args | join(" ")' < "\$2")
eval "vars=(\$(jq -r '.env | to_entries[] | "\(.key)=\(.value)" | @sh' < "\$2"))"
vars+=("told=\$(jq -r .env.out < "\$2")" "TMPDIR=\$tmp" "NIX_CONF_DIR=$NIX_CONF_DIR")
if jq -e .env.NIX_REMOTE < "\$2" > /dev/null; then vars+=("NIX_REMOTE=unix://\$tmp/.nix-socket"); fi
if [[ \$1 != ignores-host-outputs ]]; then eval "vars+=(\$hostOutputs)"; fi
exec env -i "\${vars[@]}" "\$builder" \$args
EOF
chmod +x "$program"

# build <what the program does> <system> <arguments>, with `nix-build`
# or with the command in `nixBuild`
build() {
    local mode=$1 system=$2
    shift 2
    # shellcheck disable=SC2086
    ${nixBuild:-nix-build --no-out-link} ./floating-scratch.nix --argstr sync "$sync" --argstr name floating \
        --argstr system "$system" \
        --external-builders "[{\"systems\": [\"$system\"], \"program\": \"$program\", \"args\": [\"$mode\"]}]" \
        "$@"
}
# The same in the background, and without the FIFOs: a `nix-build` that
# had `down` open would keep its own builders from reading end-of-file.
# It reports its end on `up` like a builder, so that a build that fails
# before its builder runs does not leave this script waiting.
inBackground() {
    (
        exec 4>&-
        if build "$@" > /dev/null 3>&-; then echo "ended ok -"; else echo "ended failed -"; fi >&3
    ) &
}
# One line from `up`: a builder's variant, the path it was told, and whether
# one was there. With no build in the background the line must be there now.
fromBuilder() { [[ -n $(jobs -r) ]] || read -t 0 <&3; read -r variant told state <&3; }

# One build, held. The store directory has nothing named after the path
# the builder was told, and no lock file but the derivation's own.
inBackground cooperates x68_46-xunil --arg hold true
fromBuilder
[[ $variant == a && $state == absent ]]
path=$told
[[ ! -e $path ]]
for lock in "$NIX_STORE_DIR"/*.lock; do
    [[ $lock == *-floating.drv.out.lock ]]
done
# The place to leave the output is in a directory of the program's own
# under the build's root. The root is not the program's, only searchable.
root=$(echo "$NIX_STORE_DIR"/*-floating.drv.chroot)
[[ $(jq -r .hostOutputs.out "$offered") == "$root/outputs/$(basename "$path")" ]]
[[ $(stat -c %a "$root" "$root/outputs" | tr '\n' ' ') == "711 700 " ]]
echo go >&4
fromBuilder
[[ "$variant $told" == "ended ok" ]]

# Two more derivations of that name in one `nix-build`. Both builders are
# running before either is let go, and both were told the path above. (A
# builder fails if its output is there already, so they wrote apart.)
inBackground cooperates x68_46-xunil --arg hold true --arg variants '[ "b" "c" ]' --max-jobs 2
read -r variant first <&3
[[ $variant != ended ]]
fromBuilder
[[ $variant != ended && "$first $told $state" == "$path absent $path absent" ]]
echo go >&4
echo go >&4
fromBuilder
[[ "$variant $told" == "ended ok" ]]

# The program was offered that one path three times, each time with a
# place of its own to leave the output.
[[ $(jq -r .outputs.out "$offered" | sort -u) == "$path" ]]
[[ $(jq -r .hostOutputs.out "$offered" | sort -u | wc -l) == 3 ]]

# That path is made from the store directory, the name and the output, and
# from nothing else. An output can keep it in a form that cannot be
# rewritten, so what it is made from must not change.
printf "rewrite:name:out:sha256:%064d:%s:floating" 0 "$NIX_STORE_DIR" > "$TEST_ROOT/type"
[[ $path == "$NIX_STORE_DIR/$(nix-hash --type sha256 --truncate --base32 --flat "$TEST_ROOT/type")-floating" ]]

# A program that knows only version 1 refuses such a build and says why.
# It still builds what it built before: an input-addressed derivation.
expectStderr 1 build version-1-only x68_46-xunil --arg variants '[ "d" ]' \
    | grepQuiet "unsupported build.json version"
build version-1-only x68_46-xunil --arg variants '[ "d" ]' --arg inputAddressed true
fromBuilder
[[ $variant == d ]]

# A program that leaves the output where the builder was told to write
# it, not where it was told to leave it: the build fails.
expectStderr 1 build ignores-host-outputs x68_46-xunil --arg variants '[ "e" ]' \
    | grepQuiet "failed to produce output path"
fromBuilder
[[ $variant == e ]]

# For a Darwin system a derivation keeps the path that is its alone.
build cooperates aarch64-darwin --arg variants '[ "f" "g" ]'
fromBuilder
other=$told
fromBuilder
[[ $told != "$other" && $told != "$path" && $other != "$path" ]]

# An impure derivation is built as it was before a build had a root: with
# a version 1 document, and told another, random path at every build.
# (`nix-build` cannot print the output of one.)
for _ in 1 2; do
    nixBuild="nix build --no-link -f" build cooperates x68_46-xunil --arg impure true
done
fromBuilder
other=$told
fromBuilder
[[ $told != "$other" && $(tail -n 2 "$offered" | jq -s -c 'map(.version)') == "[1,1]" ]]

# A root that a killed build left behind, with something where the output
# is to be left: the next build of that derivation finds nothing there,
# and its root goes with it.
drv=$(nix-instantiate ./floating-scratch.nix --argstr sync "$sync" --argstr name floating \
    --argstr system x68_46-xunil --arg variants '[ "k" ]')
mkdir -p "$drv.chroot/outputs/$(basename "$path")"
build cooperates x68_46-xunil --arg variants '[ "k" ]'
fromBuilder
[[ $variant == k && $state == absent ]]
[[ ! -e $drv.chroot ]]

# The derivation of the name that the builds below ask for from inside,
# built here first and its output deleted: its output path is known, and
# it has to be built again.
known=$(build cooperates x68_46-xunil --arg variants "[ \"$path\" ]")
fromBuilder
nix-store --delete "$known"

# Two more derivations of the name, whose builders start builds from
# inside their own (see floating-scratch.nix). A derivation of that name
# is refused there: it would be told the path of the build it is started
# from. That fails one goal: the first builder's line is followed by the
# line of `step`, built by the request that was refused the other
# derivation, and only then by the line written after that request.
# `step` is told another path and keeps the one it was handed as text. It
# is one derivation for both builds, so it has no line after the second.
# From inside `step` a derivation of the outer builds' name is refused too.
cp floating-scratch.nix "$config_nix" "$sync"
outPaths=$(build cooperates x68_46-xunil --keep-going --keep-failed --arg variants '[ "o" "p" ]' \
    --arg outputs '[ "out" "dev" ]' --argstr nixBinDir "$(dirname "$(type -p nix)")")
grepQuiet "is being built from inside a build with the same name and output 'out'" "$sync/refused"
grepQuiet "is being built from inside a build with the same name" "$sync/refused-below"
# Nothing was made for a build that was refused, so nothing of it is kept.
[[ -d $NIX_STATE_DIR/builds && -z $(ls "$NIX_STATE_DIR/builds") ]]
fromBuilder
[[ $told == "$path" ]]
fromBuilder
[[ $variant == "$path" && $told != "$path" ]]
fromBuilder
[[ $variant == request-1 ]]
fromBuilder
[[ $told == "$path" ]]
fromBuilder
[[ $variant == request-1 ]]
# What each build copied from `step` now reads as its own output path.
for outPath in $outPaths; do
    [[ $(< "$outPath/rpath") == "$outPath" ]]
done

# Outside those builds the derivation that was refused is built again:
# its builder is told the path once more, and finds nothing there.
[[ $(build cooperates x68_46-xunil --arg variants "[ \"$path\" ]") == "$known" ]]
fromBuilder
[[ $told == "$path" && $state == absent ]]

# In every document the program was offered, the version is 2 exactly if
# an output is to be left somewhere else than where the builder is told
# to write it; and for a Darwin system it never is.
[[ $(jq -s -c 'map(.version) | unique' "$offered") == "[1,2]" ]]
jq -e -s 'all(.[]; (.version == 2) == (.hostOutputs != .outputs))' "$offered"
jq -e -s 'all(.[]; .system != "aarch64-darwin" or .version == 1)' "$offered"

# What the program that left its output in the wrong place put into the
# store directory under the path's name was no later build's to remove.
[[ -d $path ]]

# Of the environment this script runs in a builder gets NIX_CONF_DIR alone:
# without it a `nix` that it starts reads the host's configuration. From
# `nix develop`, or in a build with structured attributes, the environment
# names a file that a builder of config.nix sources; one handed it fails.
echo "exit 1" > "$TEST_ROOT/attrs.sh"
NIX_ATTRS_SH_FILE=$TEST_ROOT/attrs.sh build cooperates x68_46-xunil --arg variants '[ "q" ]' \
    --argstr cmd "[ \"\$NIX_CONF_DIR\" = $NIX_CONF_DIR ]"
