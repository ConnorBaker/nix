# The file's value, which the evaluator caches, keeps `retained` reachable
# for as long as the evaluator lives. `drv` waits for
# build-release-evaluator.sh, so `nix build` sits in its build wait until the
# test has measured it.
#
# The collector takes any word of the stack that holds a heap address for a
# pointer, and keeps the object at that address and all it leads to, whether
# the evaluator has been let go or not. So that one such stray word cannot
# fail the test, no object leads to more than a hundredth of the strings,
# bar the few named below:
# - the strings are in `pieces` lists, each with an array of its own;
# - `retained` is bound in a `let` of its own, inside the one that binds
#   the functions. Their calls leave a scope in the heap for each string,
#   until a collection frees it, and such a scope leads up to the outer
#   `let`, not to `retained`.
# A stray word then keeps at most one piece, about 2 MiB of the 100 MiB the
# test allows. For the same reason a release that leaves one reference to a
# piece, a string or a scope of a call behind passes too: the test sees only
# what reaches the objects named next. A word that points into the list of
# the pieces, or into one of the objects that hold it (this file's value,
# the scope of the inner `let`), still keeps everything and fails the test.
# On the aarch64-linux build this layout was measured on, those were 9
# objects of 3,568 bytes at the collection that runs during evaluation, in a
# heap of 384 MiB: one address in 113,000.
with import ./config.nix;
let
  size = builtins.fromJSON (builtins.getEnv "RELEASE_SIZE");
  dir = builtins.getEnv "RELEASE_DIR";
  pieces = 100;
  # Piece `j`: the strings numbered `j`, `j + pieces`, `j + 2 * pieces`, ...
  # below `size`.
  piece =
    j:
    builtins.genList (i: "retained string ${toString (j + pieces * i)}") (
      (size - j + pieces - 1) / pieces
    );
  # Force every string. A strict fold, unlike `deepSeq`, keeps no set of
  # visited values in C++ memory, so the measurement sees only the
  # evaluator's heap.
  lengths = builtins.foldl' (builtins.foldl' (n: s: n + builtins.stringLength s)) 0;
in
let
  retained = builtins.genList piece pieces;
in
{
  inherit retained;
  drv = mkDerivation {
    name = "build-release-evaluator-${toString size}";
    retainedLength = lengths retained;
    buildCommand = ''
      touch ${dir}/started
      while ! test -e ${dir}/go; do sleep 0.1; done
      echo done > $out
    '';
  };
}
