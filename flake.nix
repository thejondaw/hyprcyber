{
  description = "hyprcyber: asymmetric chamfered window corners for Hyprland";

  inputs = {
    hyprland.url = "github:hyprwm/Hyprland/v0.57.0";
  };

  outputs =
    { self, hyprland, ... }:
    let
      inherit (hyprland.inputs) nixpkgs;
      inherit (nixpkgs) lib;
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      eachSystem = f: lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system} hyprland.packages.${system}.hyprland);
    in
    {
      packages = eachSystem (
        pkgs: hl: rec {
          # same stdenv and headers as the Hyprland it is loaded into (ABI)
          hyprcyber = hl.stdenv.mkDerivation {
            pname = "hyprcyber";
            version = "0.3.0";
            src = lib.cleanSource ./.;

            nativeBuildInputs = [
              pkgs.meson
              pkgs.ninja
              pkgs.pkg-config
            ];
            buildInputs = [ hl.dev ] ++ hl.buildInputs;

            meta = {
              description = "Hyprland plugin: asymmetric chamfered window corners";
              license = lib.licenses.bsd3;
              platforms = lib.platforms.linux;
            };
          };
          default = hyprcyber;
        }
      );
    };
}
