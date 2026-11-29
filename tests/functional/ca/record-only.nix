# A build that may use recursive Nix, and runs `script` there.
{ name, script }:

with import ./config.nix;

mkDerivation {
  inherit name;
  requiredSystemFeatures = [ "recursive-nix" ];

  buildCommand = ''
    export NIX_CONFIG='experimental-features = nix-command ca-derivations'
    PATH=${builtins.getEnv "NIX_BIN_DIR"}:$PATH
    mkdir $out

    # register NOTE KEY [OUTPUT]: add the key's text, then have `nix copy`
    # register the entry that the file cache offers for the key's output.
    # What it said and how it ended is kept in the note.
    register() {
      nix copy --from "$cache" "$2"
      nix copy --no-check-sigs --from "$cache" "$2^''${3-node}" 2> "$out/$1" && rc=0 || rc=$?
      echo "rc=$rc" >> "$out/$1"
    }

    ${script}
  '';
}
