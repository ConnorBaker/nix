# Floating content-addressed derivations, one per element of `names` and
# of `variants`. A builder writes its output and then one line to the FIFO
# `up` in the directory `sync`: its variant, the path it was told to write,
# and whether something was there when it started. If `hold` is set it then
# reads a word from the FIFO `down`. `cmd` runs last.
#
# A test's external builder program that cannot give a builder a view of
# the store of its own sets `out` to where the output is to be left, and
# `told` to the path the builder would have to see.
#
# With `nixBinDir` (and a copy of this file and of config.nix in `sync`) a
# builder goes on to start builds from inside its own, with the path it
# was told as their variant: in one request a derivation of its own name
# and one named `step`, which must fail; a line to `up`; then `step`
# alone, whose output it copies into its own.
{
  name,
  names ? [ name ],
  variants ? [ "a" ],
  sync,
  hold ? false,
  cmd ? "",
  system ? null,
  nixBinDir ? null,
  inputAddressed ? false,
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
    if inner --argstr name $name --arg names "[ \"$name\" \"step\" ]" 2> $sync/refused; then exit 1; fi
    cat $sync/refused >&2
    echo "request-1 - -" > $sync/up
    cp $(inner --argstr name step)/variant $out/rpath
  '';
in
map (
  { name, variant }:
  mkDerivation (
    {
      inherit name variant sync;
      requiredSystemFeatures = if nixBinDir == null then [ ] else [ "recursive-nix" ];
      buildCommand = ''
        if [ -e $out ]; then state=exists; else state=absent; fi
        mkdir $out
        echo $variant > $out/variant
        echo "$variant ''${told:-$out} $state" > $sync/up
        ${if hold then "read -r word < $sync/down" else ""}
        ${cmd}
        ${if nixBinDir == null then "" else nested}
      '';
    }
    // (if system == null then { } else { inherit system; })
    // (
      if inputAddressed then
        { }
      else
        {
          __contentAddressed = true;
          outputHashMode = "recursive";
          outputHashAlgo = "sha256";
        }
    )
  )
) (builtins.concatMap (name: map (variant: { inherit name variant; }) variants) names)
