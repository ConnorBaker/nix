#!/usr/bin/env bash

# Which path a floating content-addressed build is told to write, and
# what is at it, when the build has a root of its own (here: a chroot).

source common.sh

needLocalStore "the sandbox only runs on the builder side"

TODO_NixOS

requireSandboxSupport
requiresUnprivilegedUserNamespaces

# As in linux-sandbox.sh: $SHELL is bind-mounted with the Nix store. So is
# the Nix that a builder runs in the last check.
if [[ ! $SHELL =~ /nix/store ]]; then skipTest "Shell is not from Nix store"; fi
if [[ $(type -p nix) != /nix/store/* ]]; then skipTest "Nix is not from Nix store"; fi

enableFeatures "ca-derivations external-builders recursive-nix"

export NIX_STORE_DIR=/my/store
export NIX_REMOTE=$TEST_ROOT/store0
# A store with a root keeps its files there, whatever its directory is called.
realStore=$NIX_REMOTE/nix/store

# Builders talk to this script over two FIFOs (see floating-scratch.nix).
# The script holds both ends of both: no builder blocks opening one, and
# a builder that is still held when the script stops reads end-of-file
# and ends. Nothing here sleeps or has a deadline. If two builds that
# must run at once are run one after the other, the script waits for the
# second one for ever.
sync=$TEST_ROOT/sync
mkdir "$sync"
mkfifo "$sync/up" "$sync/down"
chmod a+rw "$sync/up" "$sync/down"
exec 3<> "$sync/up" 4<> "$sync/down"

nixBuild=(
    nix-build --no-out-link --sandbox-paths /nix/store --option extra-sandbox-paths "/sync=$sync"
    ./floating-scratch.nix --argstr sync /sync --argstr name floating
)
build() { "${nixBuild[@]}" "$@"; }
# The same in the background, and without the FIFOs: a `nix-build` that
# had `down` open would keep its own builders from reading end-of-file.
# It reports its end on `up` like a builder, so that a build that fails
# before its builder runs does not leave this script waiting, and leaves
# the process ID of `nix-build` in a file.
inBackground() {
    (
        exec 4>&-
        "${nixBuild[@]}" "$@" > /dev/null 3>&- &
        echo $! > "$TEST_ROOT/pid"
        if wait $!; then echo "ended ok -"; else echo "ended failed -"; fi >&3
    ) &
}
# One line from `up`: a builder's variant, the path it was told to write,
# and whether something was there when it started.
fromBuilder() { read -r variant told state <&3; }

# One build, held. The store directory has its root, nothing named after
# the path the builder was told, and no lock file but the derivation's.
inBackground --arg hold true
fromBuilder
[[ $variant == a && $state == absent ]]
path=$told
# For this store directory, name and output the path is this one. An output
# can keep it in a form that cannot be rewritten, so it must not change.
[[ $path == /my/store/xya0j4ry313fm3c0qm7xl1l5ayavlwpl-floating ]]
[[ -d $(echo "$realStore"/*-floating.drv.chroot) ]]
[[ ! -e $realStore/$(basename "$path") ]]
for lock in "$realStore"/*.lock; do
    [[ $lock == *-floating.drv.out.lock ]]
done
echo go >&4
fromBuilder
[[ "$variant $told" == "ended ok" ]]

# Two more derivations of that name in one `nix-build`. Both builders are
# running before either is let go, and both were told the path above.
inBackground --arg hold true --arg variants '[ "b" "c" ]' --max-jobs 2
for _ in b c; do
    fromBuilder
    [[ $variant != ended && $told == "$path" && $state == absent ]]
done
echo go >&4
echo go >&4
fromBuilder
[[ "$variant $told" == "ended ok" ]]

# A build that fails after it has written its output, the next attempt, a
# rebuild after the output was deleted, and `--check`: the builder is told
# that path each time, and finds nothing at it.
# shellcheck disable=SC2016
failing=(--arg variants '[ "d" ]' --argstr cmd 'if [ -e $sync/fail ]; then exit 1; fi')
touch "$sync/fail"
expect 100 build "${failing[@]}"
rm "$sync/fail"
outPath=$(build "${failing[@]}")
nix-store --delete "$outPath"
[[ $(build "${failing[@]}") == "$outPath" ]]
build "${failing[@]}" --check
for _ in 1 2 3 4; do
    fromBuilder
    [[ $variant == d && $told == "$path" && $state == absent ]]
done

# A build that is killed leaves its root behind. A build of another
# derivation of that name is told the same path and finds nothing at it.
inBackground --arg hold true --arg variants '[ "k" ]'
fromBuilder
[[ $variant == k ]]
kill -9 "$(< "$TEST_ROOT/pid")"
fromBuilder
[[ "$variant $told" == "ended failed" ]]
build --arg variants '[ "e" ]'
fromBuilder
[[ $variant == e && $told == "$path" && $state == absent ]]

# A directory at the place in the store directory that the path names is
# not what the builder finds, even when it is passed into the sandbox.
mkdir "$realStore/$(basename "$path")"
build --arg variants '[ "s" ]' --option extra-sandbox-paths "$path=$realStore/$(basename "$path")"
fromBuilder
[[ $variant == s && $told == "$path" && $state == absent ]]

# An external builder that declines such a build was offered the path
# that the builder is then told here.
declines=$TEST_ROOT/declines.sh
cat > "$declines" <<EOF
#! $SHELL -e
PATH=${PATH@Q}
jq -r .outputs.out < "\$1" > $TEST_ROOT/offered
printf "\2\n"
exit 222
EOF
chmod +x "$declines"
# shellcheck disable=SC2154
build --arg variants '[ "h" ]' \
    --external-builders "[{\"systems\": [\"$system\"], \"program\": \"$declines\", \"args\": []}]"
fromBuilder
[[ $variant == h && $told == "$path" && $(< "$TEST_ROOT/offered") == "$path" ]]

# A builder that starts builds from inside its own (see
# floating-scratch.nix). A derivation of its name is refused there. That
# fails one goal: the line of `step`, from the request that was refused
# the other derivation, comes before the line written after that request.
# What the builder copied from `step`, the path it was told as text, now
# reads as its own output path. From inside `step` a derivation of the
# outer build's name is refused too.
cp floating-scratch.nix "$config_nix" "$sync"
outPath=$(build --keep-going --arg variants '[ "o" ]' --argstr nixBinDir "$(dirname "$(type -p nix)")")
grepQuiet "is being built from inside a build with the same name and output 'out'" "$sync/refused"
grepQuiet "is being built from inside a build with the same name" "$sync/refused-below"
fromBuilder
[[ $variant == o && $told == "$path" ]]
fromBuilder
[[ $variant == "$path" && $told != "$path" ]]
fromBuilder
[[ $variant == request-1 ]]
[[ $(< "$realStore/$(basename "$outPath")/rpath") == "$outPath" ]]
