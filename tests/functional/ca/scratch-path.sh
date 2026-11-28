#!/usr/bin/env bash

# Which path the builder of a floating content-addressed output is told
# to write, and what it finds there.

source common.sh

needLocalStore "the path a builder is told to write is chosen by the Nix that builds"

# A build that fails leaves its files at that path. The next attempt must
# start without them, and so must not register them.
failNext=$TEST_ROOT/fail-next
told=$TEST_ROOT/told
cat > "$TEST_ROOT/leftover.nix" <<EOF
with import ${config_nix};
mkDerivation {
  name = "leftover";
  buildCommand = ''
    echo \$out >> $told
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
outPath=$(nix-build "$TEST_ROOT/leftover.nix" --no-out-link)
[[ $(ls "$outPath") == built ]]

# The same for a rebuild after the output was deleted. (The variable is
# not called `out`: where that is exported, as in a package build, the
# path would be in this shell's environment and so not deletable.)
nix-store --delete "$outPath"
touch "$failNext"
expect 100 nix-build "$TEST_ROOT/leftover.nix" --no-out-link
[[ $(nix-build "$TEST_ROOT/leftover.nix" --no-out-link) == "$outPath" ]]
[[ $(ls "$outPath") == built ]]

# `--check` builds once more. What it built is not kept, so afterwards the
# store holds nothing of that name that is not registered.
nix-build "$TEST_ROOT/leftover.nix" --no-out-link --check
for p in "$NIX_STORE_DIR"/*-leftover; do
    nix-store --check-validity "$p"
done

# The builder ran five times, and was told the same path each time. (For a
# floating output `--check` cannot notice another path by itself: other
# content has another store path, which it has nothing to compare with.)
[[ $(wc -l < "$told") == 5 && $(sort -u "$told" | wc -l) == 1 ]]

# Here, where a build has no root of its own, that path is made from the
# derivation, the name and the output. An output can keep it in a form
# that cannot be rewritten, so what it is made from must not change.
printf "rewrite:%s:name:out:sha256:%064d:%s:leftover" \
    "$(basename "$(nix-instantiate "$TEST_ROOT/leftover.nix")")" 0 "$NIX_STORE_DIR" > "$TEST_ROOT/type"
[[ $(sort -u "$told") == "$NIX_STORE_DIR/$(nix-hash --type sha256 --truncate --base32 --flat "$TEST_ROOT/type")-leftover" ]]

# Rebuilding a floating CA output must see the same $out as the first build:
# content may depend on it beyond rewritable self references (build ids).

out1=$(nix-build ./scratch-path.nix --no-out-link)
sum1=$(cat "$out1/sum")

nix-store --delete "$out1"
out2=$(nix-build ./scratch-path.nix --no-out-link)

[[ "$out1" == "$out2" ]]
[[ "$sum1" == "$(cat "$out2/sum")" ]]

nix-build ./scratch-path.nix --no-out-link --check
