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
    name = "phosphor-libs-739c27ae4ba3e6a44d4b418dc3980c2f5b452346.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-libs/archive/739c27ae4ba3e6a44d4b418dc3980c2f5b452346.tar.gz";
      # sha256 be38deb1938f06e123a27d5cc5596b7d219a8a98dac5562e42101942b7ca3bb2
      hash = "sha256-vjjesZOPBuEjon1cxVlrfSGaipjaxVYuQhAZQrfKO7I=";
    };
  };
  phosphorComponentsArchive = {
    name = "phosphor-components-ca030137218f1acdbba90b479aa34fd5ed7eede5.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-components/archive/ca030137218f1acdbba90b479aa34fd5ed7eede5.tar.gz";
      # sha256 7aabb621889a10ac5787a3d8ce84f0fe665e088277cb186155b4626f1312f6cf
      hash = "sha256-equ2IYiaEKxXh6PYzoTw/mZeCIJ3yxhhVbRibxMS9s8=";
    };
  };
  phosphorShellLibsArchive = {
    name = "phosphor-shell-libs-05d226312d2b1b7d4894a0029c4f1b6bb67868d0.tar.gz";
    path = fetchurl {
      url = "https://github.com/phosphorworks/phosphor-shell-libs/archive/05d226312d2b1b7d4894a0029c4f1b6bb67868d0.tar.gz";
      # sha256 46e8e9e60802dd96548ffdf3690c62b4bcf881663450b9695f0463f279c14593
      hash = "sha256-Rujp5ggC3ZZUj/3zaQxitLz4gWY0ULlpXwRj8nnBRZM=";
    };
  };
  depsArchives = linkFarm "lambent-deps-archives" [
    phosphorLibsArchive
    {
      # Only its libs/phosphor-engine-rules is built: the rule vocabulary of
      # the pane rules.
      name = "phosphor-engine-libs-56d4e2625b8a60f6512483750025f8df2be36b44.tar.gz";
      path = fetchurl {
        url = "https://github.com/phosphorworks/phosphor-engine-libs/archive/56d4e2625b8a60f6512483750025f8df2be36b44.tar.gz";
        # sha256 5ddfb1e1286660c6484c262c66e0c6f09cae56571595b90bcf3083cd7fa7a366
        hash = "sha256-Xd+x4ShmYMZITCYsZuDG8JyuVlcVlbkLzzCDzX+no2Y=";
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
    ];
    platforms = [
      "x86_64-linux"
      "aarch64-linux"
    ];
  };
}
