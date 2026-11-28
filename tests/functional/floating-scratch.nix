# Floating content-addressed derivations of one name, one per element of
# `variants`. A builder writes its output and then one line to the FIFO
# `up` in the directory `sync`: its variant, the path it was told to write,
# and whether something was there when it started. If `hold` is set it then
# reads a word from the FIFO `down`. `cmd` runs last.
{
  name,
  variants ? [ "a" ],
  sync,
  hold ? false,
  cmd ? "",
  system ? null,
  features ? [ ],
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
        echo "$variant $out $state" > $sync/up
        ${if hold then "read -r word < $sync/down" else ""}
        ${cmd}
      '';
      __contentAddressed = true;
      outputHashMode = "recursive";
      outputHashAlgo = "sha256";
    }
    // (if system == null then { } else { inherit system; })
  )
) variants
