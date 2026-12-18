# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Phosphor.Design and sibling QML modules built on their own from the
# phosphor-components commit that cmake/LambentDependencies.cmake pins.
# package.nix gives the archive of that commit as src, the phosphor-libs
# derivation as phosphorLibs, and the phosphor-libs archive in archives, for
# the CMake modules of that tree.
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
  src,
  version,
  archives,
  phosphorLibs,
}:

stdenv.mkDerivation {
  pname = "phosphor-components";
  inherit src version;

  nativeBuildInputs = [
    cmake
    ninja
    pkg-config
    kdePackages.extra-cmake-modules
    wayland-scanner
    qt6.qttools
  ];

  buildInputs = [
    qt6.qtbase
    qt6.qtdeclarative
    qt6.qtshadertools
    qt6.qtsvg
    qt6.qtwayland
    wayland
    vulkan-headers
    kdePackages.kirigami
  ];

  propagatedBuildInputs = [ phosphorLibs ];

  dontWrapQtApps = true;

  cmakeFlags = [
    "-DCMAKE_BUILD_TYPE=Release"
    "-DBUILD_TESTING=OFF"
    "-DPHOSPHOR_DEPS_ARCHIVES=${archives}"
    "-DPHOSPHOR_LIBS_INSTALLED=ON"
    "-DKDE_INSTALL_QTPLUGINDIR=${placeholder "out"}/${qt6.qtbase.qtPluginPrefix}"
    "-DKDE_INSTALL_QMLDIR=${placeholder "out"}/${qt6.qtbase.qtQmlPrefix}"
  ];
}
