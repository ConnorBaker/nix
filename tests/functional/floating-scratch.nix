# Floating content-addressed derivations of one name, one per element of
# `variants`. A builder writes its output and then one line to the FIFO
# `up` in the directory `sync`: its variant, the path it was told to write,
# and whether something was there when it started. If `hold` is set it then
# reads a word from the FIFO `down`. `cmd` runs last.
#
# A test's external builder program that cannot give a builder a view of
# the store of its own sets `out` to where the output is to be left, and
# `told` to the path the builder would have to see.
{
  name,
  variants ? [ "a" ],
  sync,
  hold ? false,
  cmd ? "",
  system ? null,
  features ? [ ],
  inputAddressed ? false,
}:
with import ./config.nix;
map (
  variant:
  mkDerivation (
    {
      inherit name variant sync;
      requiredSystemFeatures = features;
      buildCommand = ''
        if [ -e $out ]; then state=exists; else state=absent; fi
        mkdir $out
        echo $variant > $out/variant
        echo "$variant ''${told:-$out} $state" > $sync/up
        ${if hold then "read -r word < $sync/down" else ""}
        ${cmd}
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
) variants
