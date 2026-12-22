# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later

{
  description = "Lambent, a desktop shell with a bar that shows the live window layout";

  # Pinned nixpkgs for consistent Qt builds across the suite.
  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
  };

  outputs =
    { self, nixpkgs }:
    let
      inherit (nixpkgs) lib;
      supportedSystems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAllSystems = f: lib.genAttrs supportedSystems (system: f nixpkgs.legacyPackages.${system});

      # project(Lambent VERSION x.y.z) in CMakeLists.txt is the one
      # source of the version.
      version =
        let
          m = builtins.match ".*project\\(Lambent VERSION ([0-9.]+).*" (builtins.readFile ./CMakeLists.txt);
        in
        if m == null then throw "no project(Lambent VERSION ...) in CMakeLists.txt" else builtins.head m;

      package =
        pkgs:
        pkgs.callPackage ./packaging/nix/package.nix {
          inherit version;
          src = self;
        };
    in
    {
      packages = forAllSystems (pkgs: {
        lambent = package pkgs;
        default = package pkgs;
      });

      # `nix flake check` builds Lambent and the libraries it is built with,
      # and runs the whole test suite.
      # The check is the package: the package runs the tests when it builds.
      # Then `nix build` installs the build that passed them, and CI builds
      # it once, not twice.
      checks = forAllSystems (pkgs: {
        tests = package pkgs;
      });

      devShells = forAllSystems (pkgs: {
        # The inputs of the shell libraries too: the presets build their tree.
        default = pkgs.mkShell {
          inputsFrom = [
            (package pkgs)
            (package pkgs).phosphorShellLibs
          ];
          packages = [
            pkgs.ccache
            pkgs.clang-tools
          ];
        };
      });

      formatter = forAllSystems (pkgs: pkgs.nixfmt-rfc-style);
    };
}
