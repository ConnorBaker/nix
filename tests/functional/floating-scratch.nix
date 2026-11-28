# Floating content-addressed derivations (input-addressed or impure ones
# with `inputAddressed` or `impure`), one per element of `names` and of
# `variants`. A builder makes its `outputs` and writes one line to the FIFO
# `up` in the directory `sync`: its variant, the path it was told for `out`,
# and whether something was there when it started. With `hold` it has opened
# the FIFO `down` before that and then reads a word from it. `cmd` runs last.
#
# A test's external builder program that cannot give a builder a view of
# the store of its own sets `out` to where the output is to be left, and
# `told` to the path the builder would have to see.
#
# With `nixBinDir` (and a copy of this file and of config.nix in `sync`) a
# builder goes on to start builds from inside its own, with the path it
# was told as their variant: in one request a derivation of its own name
# and one named `step`, which must fail; a line to `up`; then `step`
# alone, whose output it copies into its own. `step` is told which build
# it is inside (`enclosing`), and from inside its own build asks for a
# derivation of that build's name, which must fail two builds down too.
{
  name,
  names ? [ name ],
  variants ? [ "a" ],
  outputs ? [ "out" ],
  sync,
  hold ? false,
  cmd ? "",
  system ? null,
  nixBinDir ? null,
  enclosing ? null,
  inputAddressed ? false,
  impure ? false,
}:
with import ./config.nix;
let
  nested = ''
    PATH=${nixBinDir}:$PATH
    export HOME=$TMPDIR
    inner() {
      nix-build --no-out-link --extra-experimental-features ca-derivations $sync/floating-scratch.nix \
        --argstr sync $sync --argstr system $system --arg variants "[ \"''${told:-$out}\" ]" "$@"
    }
    inside="--arg enclosing {name=\"$name\";nixBinDir=\"${nixBinDir}\";}"
    if inner --argstr name $name --arg names "[ \"$name\" \"step\" ]" $inside 2> $sync/refused; then exit 1; fi
    cat $sync/refused >&2
    echo "request-1 - -" > $sync/up
    cp $(inner --argstr name step $inside)/variant $out/rpath
  '';
  below = ''
    PATH=${enclosing.nixBinDir}:$PATH
    export HOME=$TMPDIR
    if nix-build --no-out-link --extra-experimental-features ca-derivations $sync/floating-scratch.nix \
      --argstr sync $sync --argstr system $system --argstr name ${enclosing.name} --arg variants '[ "below" ]' \
      --arg outputs '[ "out" "bin" ]' 2> $sync/refused-below; then exit 1; fi
  '';
in
map (
  { name, variant }:
  let
    deep = enclosing != null && name == "step";
  in
  mkDerivation (
    {
      inherit name variant sync;
      inherit outputs;
      requiredSystemFeatures = if nixBinDir == null && !deep then [ ] else [ "recursive-nix" ];
      buildCommand = ''
        if [ -e $out ]; then state=exists; else state=absent; fi
        for o in $outputs; do mkdir ''${!o}; done
        echo $variant > $out/variant
        ${if hold then "exec 9< $sync/down" else ""}
        echo "$variant ''${told:-$out} $state" > $sync/up
        ${if hold then "read -r word <&9" else ""}
        ${cmd}
        ${if nixBinDir == null then "" else nested}
        ${if deep then below else ""}
      '';
    }
    // (if system == null then { } else { inherit system; })
    // (
      if inputAddressed then
        { }
      else if impure then
        { __impure = true; }
      else
        {
          __contentAddressed = true;
          outputHashMode = "recursive";
          outputHashAlgo = "sha256";
        }
    )
  )
) (builtins.concatMap (name: map (variant: { inherit name variant; }) variants) names)
