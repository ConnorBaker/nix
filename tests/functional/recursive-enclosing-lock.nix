# Builds whose builders ask the store connection that Nix gives them for
# something that needs an output lock of a build they run inside. See
# recursive-enclosing-lock.sh.
{
  sync, # a directory that the builders and the test both see
  config,
  nixBinDir,
  kind ? "input",
  twinHash ? "",
  chainHash ? "",
}:
with import (/. + config);
let
  # Run a command of the Nix under test, and note how it ended.
  run = name: command: ''
    rc=0
    PATH=${nixBinDir}:$PATH ${command} > ${sync}/${name}.out 2> ${sync}/${name}.err || rc=$?
    echo $rc > ${sync}/${name}.rc
  '';

  # Ask for an attribute of this file, with the arguments it was given.
  ask =
    name: attr:
    run name ''
      nix-build --no-out-link ${toString ./recursive-enclosing-lock.nix} -A ${attr} \
        --extra-experimental-features 'recursive-nix ca-derivations' \
        --argstr sync ${sync} --argstr config ${config} --argstr nixBinDir ${nixBinDir} \
        --argstr kind ${kind} --argstr twinHash "${twinHash}" --argstr chainHash "${chainHash}"'';

  drv =
    name: attrs: script:
    mkDerivation (
      {
        inherit name;
        requiredSystemFeatures = [ "recursive-nix" ];
        buildCommand = ''
          ${script}
          mkdir $out
          echo ${name} > $out/f
        '';
      }
      // attrs
    );

  contentAddressed = {
    outputHashMode = "recursive";
    outputHashAlgo = "sha256";
  };
  floating = contentAddressed // {
    __contentAddressed = true;
  };
  fixed = outputHash: contentAddressed // { inherit outputHash; };
in
rec {
  # A build that asks for itself.
  self = drv "self-${kind}" (if kind == "floating" then floating else { }) (
    ask "self-${kind}" "self"
  );

  # A build that asks for something that depends on it.
  asker = drv "asker" { } (ask "asker" "dependent");
  dependent = drv "dependent" { } "cat ${asker}/f";

  # A build that asks for a sibling of the same `nix-build` while that one is
  # being built. It does not run inside it, so the request waits.
  slow = drv "slow" { } ''
    echo run >> ${sync}/slow.runs
    while [ ! -e ${sync}/release ]; do sleep 0.1; done
  '';
  sibling = drv "sibling" { } ''
    while [ ! -e ${sync}/slow.runs ]; do sleep 0.1; done
    ${ask "sibling" "slow"}
  '';

  # A fixed-output build that asks for a floating derivation with its name and
  # bytes, whose final path is therefore the output path of the former.
  twinFixed = drv "twin" (fixed twinHash) (ask "twin" "twinFloating");
  twinFloating = drv "twin" floating "";

  # Two builds down: a fixed-output build asks for `adder`, whose builder asks
  # for that build and (where the test can see a wait for it) adds a directory
  # with its name and bytes.
  chain = drv "chain-twin" (fixed chainHash) (ask "chain" "adder");
  adder = drv "adder" { } ''
    ${ask "adder" "chain"}
    if [ -e /proc/locks ]; then
      mkdir -p x/chain-twin
      echo chain-twin > x/chain-twin/f
      ${run "add" "nix-store --add-fixed --recursive sha256 x/chain-twin"}
    fi
  '';
}
