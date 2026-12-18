# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Lambent package: the lambent binary, lambentctl, the bundled shell tree
# and the desktop integration. It links the Phosphor libraries of the
# phosphor-libs, phosphor-components and phosphor-shell-libs commits that
# cmake/LambentDependencies.cmake pins, which phosphor-libs.nix,
# phosphor-components.nix and phosphor-shell-libs.nix build as derivations of
# their own (passthru.phosphorLibs, passthru.phosphorComponents and
# passthru.phosphorShellLibs). The package builds and runs the test suite in
# the sandbox, and the flake's `checks.<system>.tests` is the same derivation.
# `withTests = false` builds it with no tests.
#
# passthru.dependencies holds every derivation that the package builds from
# pinned sources and that is not Lambent itself: the Phosphor libraries and
# the archives. The Nix job of the shared CI caches it, so a run that changes
# only Lambent builds none of those library trees.
{
  lib,
  stdenv,
  callPackage,
  fetchurl,
  linkFarm,
  cmake,
  ninja,
  pkg-config,
  qt6,
  kdePackages,
  wayland,
  wayland-scanner,
  libxkbcommon,
  vulkan-headers,
  dbus,
  makeFontsConf,
  dejavu_fonts,
  src,
  version,
  withTests ? true,
}:

let
  # The phosphor-libs, phosphor-components, phosphor-shell-libs,
  # phosphor-engine-libs and phosphor-shader-packs commits and the branding
  # release cmake/LambentDependencies.cmake pins. The sandbox has no network,
  # so they are fetched here as fixed-output derivations. CMake takes them as
  # one directory (PHOSPHOR_DEPS_ARCHIVES), each under the FILE name its pin
  # gives it, and checks each against the pin's hash again before unpacking
  # it. fetchurl, not fetchFromGitHub: the pin hashes the archive file itself.
  # The phosphor-libs, phosphor-components and phosphor-shell-libs archives
  # are the sources of the Phosphor libraries below. Of those, Lambent's own
  # build reads only the CMake modules of phosphor-libs.
  phosphorLibsArchive = {
    name = "phosphor-libs-d62738df59e285dd6c5efc84fbb8213d47791ec7.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-libs/archive/d62738df59e285dd6c5efc84fbb8213d47791ec7.tar.gz";
      # sha256 98efb299f8844429a95a9ee4dbade8be423b1cfa4368d0ab82828ee7a70214f8
      hash = "sha256-mO+ymfiERCmpWp7k263ovkI7HPpDaNCrgoKO56cCFPg=";
    };
  };
  phosphorComponentsArchive = {
    name = "phosphor-components-65000270e34f2a71c4b3c638d2bf0340af0c1f90.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-components/archive/65000270e34f2a71c4b3c638d2bf0340af0c1f90.tar.gz";
      # sha256 cd47a5c7820733b0d9ad29a1f2016ece85b7964eedb9d4eb554d21c99496675a
      hash = "sha256-zUelx4IHM7DZrSmh8gFuzoW3lk7tudTrVU0hyZSWZ1o=";
    };
  };
  phosphorShellLibsArchive = {
    name = "phosphor-shell-libs-bf2d3cf5cde731c5ef53754dfa235777c1b99918.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-shell-libs/archive/bf2d3cf5cde731c5ef53754dfa235777c1b99918.tar.gz";
      # sha256 54f79f612917259da98874ae19983e6065b7983f1aba656dbc268ecc8555d09f
      hash = "sha256-VPefYSkXJZ2piHSuGZg+YGW3mD8aumVtvCaOzIVV0J8=";
    };
  };
  depsArchives = linkFarm "lambent-deps-archives" [
    phosphorLibsArchive
    {
      # Only its libs/phosphor-engine-rules is built: the rule vocabulary of
      # the pane rules.
      name = "phosphor-engine-libs-c97fc9c6772d1e423c9142e40cd90ca4429664e2.tar.gz";
      path = fetchurl {
        url = "https://github.com/phosphorworks/phosphor-engine-libs/archive/c97fc9c6772d1e423c9142e40cd90ca4429664e2.tar.gz";
        # sha256 f802fddd6514a7ccc5a65158b25800b651f2fdde06f79d322c1abc0f3ea5caa8
        hash = "sha256-+AL93WUUp8zFplFYslgAtlHy/d4G950yLBq8Dz6lyqg=";
      };
    }
    {
      name = "phosphor-shader-packs-cd6bab31f2c82ea284984ceb216c696ca9f76107.tar.gz";
      path = fetchurl {
        url = "https://github.com/phosphorworks/phosphor-shader-packs/archive/cd6bab31f2c82ea284984ceb216c696ca9f76107.tar.gz";
        # sha256 bd8d6feafe05118f369c243cdbc94082f7d74570d9d198ed07af6e9a1d1dddea
        hash = "sha256-vY1v6v4FEY82nCQ828lAgvfXRXDZ0ZjtB69umh0d3eo=";
      };
    }
    {
      name = "phosphor-branding-0.3.1.tar.gz";
      path = fetchurl {
        url = "https://github.com/phosphorworks/branding/releases/download/v0.3.1/phosphor-branding-0.3.1.tar.gz";
        # sha256 d6ec9261d4391148f5c21dfb02be410214d42ea675f1558a826042d63f495094
        hash = "sha256-1uySYdQ5EUj1wh37Ar5BAhTULqZ18VWKgmBC1j9JUJQ=";
      };
    }
  ];

  # The Phosphor libraries, from the pinned phosphor-libs archive, with the
  # Luau and jsoncons archives that the pinned commit pins in its
  # cmake/PhosphorDependencies.cmake.
  phosphorLibs = callPackage ./phosphor-libs.nix {
    src = phosphorLibsArchive.path;
    # The pinned commit.
    version = lib.removeSuffix ".tar.gz" (lib.removePrefix "phosphor-libs-" phosphorLibsArchive.name);
    archives = linkFarm "phosphor-libs-deps-archives" [
      {
        name = "luau-0.745.tar.gz";
        path = fetchurl {
          url = "https://github.com/luau-lang/luau/archive/refs/tags/0.745.tar.gz";
          # sha256 53c22773bace6cabbabaead576fbc08d11a0317fce11a3dbf9d027dda6849248
          hash = "sha256-U8Inc7rObKu6uurVdvvAjRGgMX/OEaPb+dAn3aaEkkg=";
        };
      }
      {
        name = "jsoncons-1.10.0.tar.gz";
        path = fetchurl {
          url = "https://github.com/danielaparker/jsoncons/archive/refs/tags/v1.10.0.tar.gz";
          # sha256 c829350a2eece662beb378143e2ab1c1cbb07d703687bf168626665a8a7d8bc1
          hash = "sha256-yCk1Ci7s5mK+s3gUPiqxwcuwfXA2h78WhiZmWop9i8E=";
        };
      }
    ];
  };

  # The design components, from the pinned phosphor-components archive, linked
  # with the phosphor-libs derivation above.
  phosphorComponents = callPackage ./phosphor-components.nix {
    inherit phosphorLibs;
    src = phosphorComponentsArchive.path;
    # The pinned commit.
    version = lib.removeSuffix ".tar.gz" (
      lib.removePrefix "phosphor-components-" phosphorComponentsArchive.name
    );
    archives = linkFarm "phosphor-components-deps-archives" [ phosphorLibsArchive ];
  };

  # The shell libraries, from the pinned phosphor-shell-libs archive, linked
  # with the phosphor-libs and phosphor-components derivations above. The
  # phosphor-libs archive gives them the CMake modules of that tree.
  phosphorShellLibs = callPackage ./phosphor-shell-libs.nix {
    inherit phosphorLibs phosphorComponents;
    src = phosphorShellLibsArchive.path;
    # The pinned commit.
    version = lib.removeSuffix ".tar.gz" (lib.removePrefix "phosphor-shell-libs-" phosphorShellLibsArchive.name);
    archives = linkFarm "phosphor-shell-libs-deps-archives" [ phosphorLibsArchive ];
  };
in
stdenv.mkDerivation {
  pname = "lambent";
  inherit version src;

  nativeBuildInputs = [
    cmake
    ninja
    pkg-config
    kdePackages.extra-cmake-modules
    wayland-scanner
    # Wraps lambent and lambentctl so they find every Qt input's plugins and
    # QML modules (QtQuick, Controls, Kirigami, each in its own store path),
    # the layer-shell plugin of phosphorLibs too, and collects those
    # directories into qtWrapperArgs, which preCheck turns into the test
    # environment.
    qt6.wrapQtAppsHook
  ];

  buildInputs = [
    phosphorLibs
    phosphorComponents
    phosphorShellLibs
    qt6.qtbase
    qt6.qtdeclarative
    qt6.qtshadertools
    qt6.qtsvg
    qt6.qtwayland
    wayland
    # Qt declares QVulkanInstance only with the Vulkan headers present, and
    # phosphor-surfaces uses it when Qt has Vulkan, as nixpkgs' Qt does.
    vulkan-headers
    # The shell draws its icons through Kirigami.
    kdePackages.kirigami
    # The package of phosphor-shell-lock finds xkbcommon, which its static QML
    # module links.
    libxkbcommon
    # Lambent's own: KWindowSystem for the notification center's activation
    # tokens.
    kdePackages.kwindowsystem
  ];

  # dbus-run-session gives each test a private session bus
  # (cmake/PhosphorTestIsolation.cmake).
  nativeCheckInputs = [ dbus ];

  cmakeFlags = [
    "-DCMAKE_BUILD_TYPE=Release"
    "-DBUILD_TESTING=${if withTests then "ON" else "OFF"}"
    "-DPHOSPHOR_DEPS_ARCHIVES=${depsArchives}"
    "-DPHOSPHOR_LIBS_INSTALLED=ON"
    "-DPHOSPHOR_COMPONENTS_INSTALLED=ON"
    "-DPHOSPHOR_SHELL_LIBS_INSTALLED=ON"
  ];

  doCheck = withTests;
  # The tests run uninstalled, from the build tree, so nothing wraps them.
  # nixpkgs' Qt finds QML modules through NIXPKGS_QT6_QML_IMPORT_PATH and
  # plugins through QT_PLUGIN_PATH, and wrapQtAppsHook puts both only into the
  # wrapper arguments of installed programs. Export the same entries here, so
  # the tests that load QtQuick, Controls or Kirigami find them. Then the
  # offscreen platform for the GUI tests, and a writable HOME for the ones the
  # XDG sandbox does not cover.
  preCheck = ''
    for ((i = 0; i + 3 < ''${#qtWrapperArgs[@]}; i++)); do
      if [[ "''${qtWrapperArgs[i]}" == --prefix ]]; then
        case "''${qtWrapperArgs[i + 1]}" in
          NIXPKGS_QT6_QML_IMPORT_PATH | QT_PLUGIN_PATH)
            addToSearchPath "''${qtWrapperArgs[i + 1]}" "''${qtWrapperArgs[i + 3]}"
            ;;
        esac
      fi
    done
    export NIXPKGS_QT6_QML_IMPORT_PATH QT_PLUGIN_PATH
    # One real font family, so the theme's font tests resolve an installed face.
    export FONTCONFIG_FILE=${makeFontsConf { fontDirectories = [ dejavu_fonts ]; }}
    export QT_QPA_PLATFORM=offscreen
    export HOME="$(mktemp -d)"
    export CTEST_OUTPUT_ON_FAILURE=1
  '';

  passthru = {
    inherit phosphorLibs phosphorComponents phosphorShellLibs;
    dependencies = linkFarm "lambent-dependencies" [
      {
        name = "phosphor-libs";
        path = phosphorLibs;
      }
      {
        name = "phosphor-components";
        path = phosphorComponents;
      }
      {
        name = "phosphor-shell-libs";
        path = phosphorShellLibs;
      }
      {
        name = "archives";
        path = depsArchives;
      }
    ];
  };

  meta = {
    description = "A desktop shell with a bar that shows the live window layout";
    homepage = "https://github.com/phosphorworks/Lambent";
    mainProgram = "lambent";
    license = with lib.licenses; [
      gpl3Plus
      lgpl21Plus
      mit
      boost
      # The vendored wlr-gamma-control protocol of phosphor-service-nightlight.
      hpndSellVariant
      # The generated Unicode CLDR emoji data in phosphor-shell-launcher's emojidata_p.cpp.
      unicode-30
    ];
    platforms = [
      "x86_64-linux"
      "aarch64-linux"
    ];
  };
}
