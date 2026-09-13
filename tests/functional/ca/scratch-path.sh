#!/usr/bin/env bash

# What the builder of a floating content-addressed output finds at the
# path it is told to write.

source common.sh

needLocalStore "the path a builder is told to write is chosen by the Nix that builds"

# A build that fails leaves its files at that path. The next attempt must
# start without them, and so must not register them.
failNext=$TEST_ROOT/fail-next
cat > "$TEST_ROOT/leftover.nix" <<EOF
with import ${config_nix};
mkDerivation {
  name = "leftover";
  buildCommand = ''
    mkdir -p \$out
    if [ -e $failNext ]; then rm $failNext; touch \$out/junk; exit 1; fi
    touch \$out/built
  '';
  __contentAddressed = true;
  outputHashMode = "recursive";
  outputHashAlgo = "sha256";
}
EOF

touch "$failNext"
expect 100 nix-build "$TEST_ROOT/leftover.nix" --no-out-link
out=$(nix-build "$TEST_ROOT/leftover.nix" --no-out-link)
[[ $(ls "$out") == built ]]

# Rebuilding a floating CA output must see the same $out as the first build:
# content may depend on it beyond rewritable self references (build ids).

out1=$(nix-build ./scratch-path.nix --no-out-link)
sum1=$(cat "$out1/sum")

nix-store --delete "$out1"
out2=$(nix-build ./scratch-path.nix --no-out-link)

[[ "$out1" == "$out2" ]]
[[ "$sum1" == "$(cat "$out2/sum")" ]]

nix-build ./scratch-path.nix --no-out-link --check
