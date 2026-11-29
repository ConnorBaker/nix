with import ./config.nix;

# A fixed-output derivation whose output is one flat file. Its builder adds
# that file to the store through the build's store socket and does not make
# $out itself, except that with `other` it first writes other bytes there.
# With `fail` it fails after the add.
{
  salt,
  hash,
  other ? false,
  fail ? false,
}:

mkDerivation {
  name = "own-file";
  requiredSystemFeatures = [ "recursive-nix" ];
  buildCommand = ''
    PATH=${builtins.getEnv "NIX_BIN_DIR"}:$PATH
    export NIX_CONFIG='extra-experimental-features = nix-command recursive-nix'
    ${if other then ''echo other > "$out"'' else ""}
    printf %s "${salt}" > own-file
    [[ $(nix-store --add-fixed sha256 own-file) == "$out" ]]
    ${if fail then "exit 1" else ""}
  '';
  outputHashMode = "flat";
  outputHashAlgo = "sha256";
  outputHash = hash;
}
