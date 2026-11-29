#!/usr/bin/env bash

source common.sh

# A path that a recursive build adds is put into its sandbox by a helper
# that a build child server forks. The connection that adds the paths keeps
# one server for them (build-child-faults/shim.c counts the servers and
# injects the fault).

needLocalStore "the build child servers are started by the process that builds"
requireSandboxSupport
# As in linux-sandbox-floating.sh: the builders run the Nix under test, and
# their sandbox gets the Nix store alone.
if [[ $(type -p nix) != /nix/store/* ]]; then skipTest "Nix is not from Nix store"; fi
enableFeatures recursive-nix

export NIX_TEST_FAULT_DIR=$TEST_ROOT/faults

# Build the Nix expression $1 sandboxed, as fork-alloc.sh does, under the
# shim. In it, `recursive name command` is a derivation that may use Nix.
buildRecursive() {
    rm -rf "$NIX_TEST_FAULT_DIR"
    mkdir -p "$NIX_TEST_FAULT_DIR"
    NIX_STORE_DIR=/my/store NIX_REMOTE=$TEST_ROOT/store0 \
        LD_PRELOAD=${_NIX_TEST_BUILD_DIR}/build-child-faults-shim.so setpriv --pdeathsig KILL \
        nix-build --no-out-link -j2 --option sandbox true --option sandbox-paths /nix/store -E "
        with import ${config_nix};
        let recursive = name: buildCommand: mkDerivation {
          inherit name buildCommand;
          requiredSystemFeatures = [ \"recursive-nix\" ];
        }; in $1"
}

# Two builds at once, each with three connections, one after another, that
# add two paths: both adds succeed and both paths can be read. A third
# build's connection adds nothing. Beside the goal loop's server there is
# one for each connection that adds, so a connection's second add went
# through the server that its first one started.
adds="for i in 1 2 3; do
  echo \$name \$i a > a; echo \$name \$i b > b
  paths=\$($(type -p nix-store) --add a b)
  cat \$paths > /dev/null
done
touch \$out"
NIX_TEST_FAULT=count-servers buildRecursive "[
  (recursive \"adds-1\" ''$adds'')
  (recursive \"adds-2\" ''$adds'')
  (recursive \"adds-nothing\" ''
    $(type -p nix) --extra-experimental-features nix-command store info
    touch \$out
  '')
]"
servers=$(wc -l < "$NIX_TEST_FAULT_DIR/servers")
[[ $servers = 7 ]] || fail "$servers build child servers started, not 7"

# A connection goes on after Nix's own error in receiving a server's reply
# (`nix repl` reads its next line). Its server is not asked again: the next
# add would take the reply that was left unread for its own, and report the
# first one's helper. The second add succeeds, and its path is in the
# sandbox.
NIX_TEST_FAULT=bind-reply-fails buildRecursive "recursive \"adds-after-error\" ''
  export HOME=\$PWD
  printed=\$(printf '%s\\n' 'builtins.toFile \"first\" \"1\"' 'builtins.toFile \"second\" \"2\"' |
    $(type -p nix) --extra-experimental-features nix-command repl 2> err) || true
  cat err >&2
  echo \"\$printed\"
  [[ \$(< err) == *'receiving from the build child server'* ]]
  [[ \$printed != *-first* && \$printed == *-second* ]]
  [[ \$(cat \$NIX_STORE/*-second) = 2 ]]
  touch \$out
''"
[[ -e $NIX_TEST_FAULT_DIR/bind-reply-fails ]] || fail "the fault was not injected"
