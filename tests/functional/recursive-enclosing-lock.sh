#!/usr/bin/env bash

source common.sh

# Work for a request that a builder makes through the store connection Nix
# gives it must not wait for an output lock that is held by the build that
# runs that builder, or by a build that one runs inside: the holder keeps the
# lock until the work is done, so the wait would never end. Such work fails at
# once, naming the lock and the build that holds it. Any other wait stays a
# wait.

TODO_NixOS # can't enable a sandbox feature easily

requireDaemonNewerThan "2.37.0pre20261128"

enableFeatures 'recursive-nix ca-derivations external-builders'
restartDaemon

sync=$TEST_ROOT/sync
mkdir -p "$sync" "$TEST_ROOT/twin" "$TEST_ROOT/chain-twin"
echo twin > "$TEST_ROOT/twin/f"
echo chain-twin > "$TEST_ROOT/chain-twin/f"

expr=(./recursive-enclosing-lock.nix --argstr sync "$sync" --argstr config "$_NIX_TEST_BUILD_DIR/config.nix"
    --argstr nixBinDir "$(dirname "$(type -p nix)")"
    --argstr twinHash "$(nix hash path "$TEST_ROOT/twin")"
    --argstr chainHash "$(nix hash path "$TEST_ROOT/chain-twin")")

# The processes that hold a lock on the lock file of $1; with "waiting" as $2,
# only those of them that wait for it as well.
lockHolders() {
    local ino
    [[ -e /proc/locks ]] || return 0
    ino=$(stat -c %i "$1.lock" 2> /dev/null) || return 0
    awk -v ino="$ino" -v only="${2-}" '
        $2 == "FLOCK" { split($6, a, ":"); if (a[3] == ino) held[$5] }
        $2 == "->" && $3 == "FLOCK" { split($7, a, ":"); if (a[3] == ino) waiting[$6] }
        END { for (p in held) if (only == "" || p in waiting) print p }' /proc/locks
}

# Run a build to its end. Where the product lets such work wait, these builds
# never end, so fail as soon as something waits for the lock on $2, which the
# build holds: a goal that says so, or a process that waits for a lock that it
# holds itself. With a daemon that process is not the client, so the holders
# of the lock are killed as well.
# usage: build <name> <lock> <nix-build arguments>...
build() {
    local name=$1 lock=$2 pid
    shift 2
    nix-build --no-out-link "${expr[@]}" "$@" 2> "$sync/$name.outer-stderr" &
    pid=$!
    while kill -0 "$pid" 2> /dev/null; do
        sleep 0.1
        if [[ -n $(lockHolders "$lock" waiting) ]] \
            || grep -q -F "waiting for lock on '$lock'" "$sync/$name.outer-stderr"; then
            # shellcheck disable=SC2046
            kill -9 $(lockHolders "$lock") "$pid" || true
            fail "$name: work for a builder's request waits for the lock on '$lock', which an enclosing build holds"
        fi
    done
    wait "$pid"
}

drvOf() {
    nix-instantiate "${expr[@]}" "$@"
}

# A build asks for itself. The request fails, and the requester is told the
# derivation, the lock and the holder.
for kind in input floating; do
    drv=$(drvOf --argstr kind "$kind" -A self)
    if [[ $kind == input ]]; then lock=$(nix-store --query --outputs "$drv"); else lock=$drv.out; fi
    build "self-$kind" "$lock" --argstr kind "$kind" -A self
    [[ $(< "$sync/self-$kind.rc") != 0 ]]
    grepQuiet -F "cannot build '$drv': it needs the lock on '$lock', which is held by the build of '$drv'" \
        "$sync/self-$kind.err"
done

# The same for a build that an external builder declined, so that Nix builds
# it itself: the builder that Nix then starts runs inside the same locks.
declines=$TEST_ROOT/declines.sh
cat > "$declines" <<EOF
#! $SHELL -e
echo > $sync/declined
printf "\2\n"
exit 222
EOF
chmod +x "$declines"
drv=$(drvOf --argstr kind declined -A self)
lock=$(nix-store --query --outputs "$drv")
build self-declined "$lock" --argstr kind declined -A self \
    --external-builders "[{\"systems\": [\"$system\"], \"args\": [], \"program\": \"$declines\"}]"
[[ -e $sync/declined && $(< "$sync/self-declined.rc") != 0 ]]
grepQuiet -F "cannot build '$drv': it needs the lock on '$lock', which is held by the build of '$drv'" \
    "$sync/self-declined.err"

# A build asks for something that depends on it. The requester is only told
# that a dependency failed; the reason is in the log of the outer build.
drv=$(drvOf -A asker)
lock=$(nix-store --query --outputs "$drv")
build asker "$lock" -A asker
[[ $(< "$sync/asker.rc") != 0 ]]
grepQuiet -F "it needs the lock on '$lock', which is held by the build of '$drv'" "$sync/asker.outer-stderr"

# A build asks for a sibling of the same `nix-build` that is being built. That
# is not a build it runs inside: the request waits, and gets the result. The
# sibling may finish once the request is seen to wait for it, or has ended.
lock=$(nix-store --query --outputs "$(drvOf -A slow)")
nix-build --no-out-link "${expr[@]}" -A sibling -A slow --max-jobs 2 2> "$sync/sibling.outer-stderr" &
pid=$!
while kill -0 "$pid" 2> /dev/null && [[ ! -e $sync/release ]]; do
    sleep 0.1
    if grep -q -F "waiting for lock on '$lock'" "$sync/sibling.outer-stderr" || [[ -e $sync/sibling.rc ]]; then
        touch "$sync/release"
    fi
done
wait "$pid"
[[ $(< "$sync/sibling.rc") == 0 ]]
[[ $(wc -l < "$sync/slow.runs") -eq 1 ]]

# A fixed-output build asks for a floating derivation with its name and bytes.
# That one is built; registering its output needs the lock of the fixed-output
# build. Such a wait is inside a system call, without a word, and only
# /proc/locks shows it: only there can this fail instead of hang.
if [[ -e /proc/locks ]]; then
    drv=$(drvOf -A twinFixed)
    lock=$(nix-store --query --outputs "$drv")
    build twin "$lock" -A twinFixed
    [[ $(< "$sync/twin.rc") != 0 ]]
    grepQuiet -F "cannot wait for the lock on '$lock': it is held by the build of '$drv'" "$sync/twin.err"
fi

# Two builds down, a builder asks for the outermost build: its lock is
# inherited through the build in between.
drv=$(drvOf -A chain)
lock=$(nix-store --query --outputs "$drv")
build chain "$lock" -A chain
[[ $(< "$sync/chain.rc") == 0 ]]
[[ $(< "$sync/adder.rc") != 0 ]]
grepQuiet -F "cannot build '$drv': it needs the lock on '$lock', which is held by the build of '$drv'" \
    "$sync/adder.err"

# The same builder adds a directory with the name and the bytes of the
# outermost build's output. No goal does that: the connection itself must not
# wait. As above, this is tried only where a wait can be seen.
if [[ -e /proc/locks ]]; then
    [[ $(< "$sync/add.rc") != 0 ]]
    grepQuiet -F "cannot wait for the lock on '$lock': it is held by the build of '$drv'" "$sync/add.err"
fi
