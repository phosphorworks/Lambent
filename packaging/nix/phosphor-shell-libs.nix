# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The shell libraries that Lambent links, built on their own from the
# phosphor-shell-libs commit that cmake/LambentDependencies.cmake pins: the
# libraries, their headers and CMake packages, the STATIC QML modules with
# their plugins, and the shared Phosphor.Theme module in Qt's QML directory.
# package.nix gives the archive of that commit as src, the phosphor-libs and
# phosphor-components derivations as phosphorLibs and phosphorComponents, and
# the phosphor-libs archive in archives, for the CMake modules of that tree.
#
# A derivation of its own, so that a change to Lambent does not build the
# libraries again, and the Nix job of the shared CI caches it. It links the
# installed phosphor-libs and phosphor-components with
# -DPHOSPHOR_LIBS_INSTALLED=ON and -DPHOSPHOR_COMPONENTS_INSTALLED=ON, and
# propagates them, so that Lambent finds the packages that the shell libraries
# need. Lambent links it with -DPHOSPHOR_SHELL_LIBS_INSTALLED=ON. The tests of
# the libraries run in phosphor-shell-libs' own CI, as when Lambent builds the
# tree: an app never builds the tests of a library.
{
  stdenv,
  cmake,
  ninja,
  pkg-config,
  kdePackages,
  wayland-scanner,
  qt6,
  wayland,
  vulkan-headers,
  libxkbcommon,
  pipewire,
  polkit,
  pam,
  ddcutil,
  libarchive,
  phosphorLibs,
  phosphorComponents,
  src,
  version,
  archives,
}:

stdenv.mkDerivation {
  pname = "phosphor-shell-libs";
  inherit src version;

  nativeBuildInputs = [
    cmake
    ninja
    pkg-config
    # The top level of the tree, which an app's build does not run, needs ECM.
    kdePackages.extra-cmake-modules
    wayland-scanner
  ];

  buildInputs = [
    qt6.qtbase
    qt6.qtdeclarative
    qt6.qtshadertools
    qt6.qtsvg
    qt6.qtwayland
    wayland
    # Qt declares QVulkanInstance only with the Vulkan headers present.
    vulkan-headers
    # phosphor-shell-lock reads the keyboard layout and Caps Lock from the
    # seat's keymap.
    libxkbcommon
    # The service libraries' system interfaces: PipeWire, polkit and polkit-qt6,
    # PAM, and ddcutil for phosphor-service-brightness's optional external-monitor
    # backend.
    pipewire
    kdePackages.polkit-qt-1
    polkit
    pam
    ddcutil
    # phosphor-service-files writes zip archives with libarchive.
    libarchive
  ];

  # The CMake packages of the shell libraries find those of phosphor-libs and
  # phosphor-components.
  propagatedBuildInputs = [
    phosphorLibs
    phosphorComponents
  ];

  # Libraries and their QML modules, no applications to wrap.
  dontWrapQtApps = true;

  cmakeFlags = [
    "-DCMAKE_BUILD_TYPE=Release"
    "-DBUILD_TESTING=OFF"
    "-DPHOSPHOR_DEPS_ARCHIVES=${archives}"
    "-DPHOSPHOR_LIBS_INSTALLED=ON"
    "-DPHOSPHOR_COMPONENTS_INSTALLED=ON"
    "-DKDE_INSTALL_QTPLUGINDIR=${placeholder "out"}/${qt6.qtbase.qtPluginPrefix}"
    "-DKDE_INSTALL_QMLDIR=${placeholder "out"}/${qt6.qtbase.qtQmlPrefix}"
  ];
}
