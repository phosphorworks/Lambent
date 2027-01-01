# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Lambent package: the lambent binary, lambentctl, the bundled shell
# tree, the control module for a settings app and the desktop integration.
# It links the Phosphor libraries of the phosphor-libs, phosphor-components
# and phosphor-shell-libs commits that cmake/LambentDependencies.cmake pins,
# which phosphor-libs.nix, phosphor-components.nix and
# phosphor-shell-libs.nix build as derivations of their own
# (passthru.phosphorLibs, passthru.phosphorComponents and
# passthru.phosphorShellLibs). The package builds and runs the test suite in
# the sandbox, and the flake's `checks.<system>.tests` is the same
# derivation. `withTests = false` builds it with no tests.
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
  pipewire,
  vulkan-headers,
  dbus,
  makeFontsConf,
  dejavu_fonts,
  src,
  version,
  withTests ? true,
}:

let
  # The phosphor-libs, phosphor-components, phosphor-shell-libs, and
  # phosphor-shader-packs commits and the branding release
  # cmake/LambentDependencies.cmake pins. The sandbox has no network,
  # so they are fetched here as fixed-output derivations. CMake takes them as
  # one directory (PHOSPHOR_DEPS_ARCHIVES), each under the FILE name its pin
  # gives it, and checks each against the pin's hash again before unpacking
  # it. fetchurl, not fetchFromGitHub: the pin hashes the archive file itself.
  # The phosphor-libs, phosphor-components and phosphor-shell-libs archives
  # are the sources of the Phosphor libraries below. Of those, Lambent's own
  # build reads only the CMake modules of phosphor-libs.
  phosphorLibsArchive = {
    name = "phosphor-libs-b337a23fcedd884daf6a99f01fa2cf4bdbea5515.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-libs/archive/b337a23fcedd884daf6a99f01fa2cf4bdbea5515.tar.gz";
      # sha256 b0d48f8e69025b66b2a36fcd96b80ef33fec92c11915d2cea2aa76ed2e961c9a
      hash = "sha256-sNSPjmkCW2ayo2/NlrgO8z/sksEZFdLOoqp27S6WHJo=";
    };
  };
  phosphorComponentsArchive = {
    name = "phosphor-components-c8ac715419daa3cb14e8f975973f846c2246a697.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-components/archive/c8ac715419daa3cb14e8f975973f846c2246a697.tar.gz";
      # sha256 c04ab71132b6e308853e3ac0d96ee548f7c003e140ec3fee128212e915a76505
      hash = "sha256-wEq3ETK24wiFPjrA2W7lSPfAA+FA7D/uEoIS6RWnZQU=";
    };
  };
  phosphorShellLibsArchive = {
    name = "phosphor-shell-libs-e82001b7e857ed15ac1ccd9d8e983ec0999ddc1e.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-shell-libs/archive/e82001b7e857ed15ac1ccd9d8e983ec0999ddc1e.tar.gz";
      # sha256 5a3689c1e01ab2dba8647e934d80623074a0f1f5838eebcfbf6bf759c6c34fd5
      hash = "sha256-WjaJweAastuoZH6TTYBiMHSg8fWDjuvPv2v3WcbDT9U=";
    };
  };
  depsArchives = linkFarm "lambent-deps-archives" [
    phosphorLibsArchive
    {
      name = "phosphor-shader-packs-d13a2ddd95c04846683e8a897f702b1d579eb125.tar.gz";
      path = fetchurl {
        url = "https://github.com/phosphorworks/phosphor-shader-packs/archive/d13a2ddd95c04846683e8a897f702b1d579eb125.tar.gz";
        # sha256 3d9ca4defce1d55b1bf50294615d0c4d8805f60deb7d6e2d922032d71cd67034
        hash = "sha256-PZyk3vzh1Vsb9QKUYV0MTYgF9g3rfW4tkiAy1xzWcDQ=";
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
    # Wraps lambent and lambentctl so they find Qt plugins, QML modules
    # (QtQuick and Controls), and the phosphorLibs layer-shell plugin. It also
    # collects those paths into qtWrapperArgs, which preCheck exports for tests.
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
    # phosphor-shell-lock links xkbcommon in its static QML module, and
    # GlobalShortcutsPortal uses xkbcommon for XKB keysym parsing.
    libxkbcommon
    # ScreenCastPortal publishes captured frames directly over libpipewire-0.3.
    pipewire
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
    # The control module installs where Qt finds its plugins.
    "-DKDE_INSTALL_QTPLUGINDIR=${placeholder "out"}/${qt6.qtbase.qtPluginPrefix}"
  ];

  doCheck = withTests;
  # The tests run uninstalled, from the build tree, so nothing wraps them.
  # nixpkgs' Qt finds QML modules through NIXPKGS_QT6_QML_IMPORT_PATH and
  # plugins through QT_PLUGIN_PATH, and wrapQtAppsHook puts both only into the
  # wrapper arguments of installed programs. Export the same entries here, so
  # the tests that load QtQuick or Controls find them. Then the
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
      # The fonts in the resources of Phosphor.Design.
      ofl
    ];
    platforms = [
      "x86_64-linux"
      "aarch64-linux"
    ];
  };
}
