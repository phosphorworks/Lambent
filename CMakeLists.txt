# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Lambent: a QML desktop shell for Wayland. This file sets up the toolchain, Qt,
# KDE's CMake modules and the Phosphor libraries; the application itself (the
# lambent binary, the lambentctl IPC CLI, the bundled shell QML tree and the
# tests) is in lambent/.
#
# Built on phosphor-libs and phosphor-shell-libs, from the commits
# cmake/LambentDependencies.cmake pins, added with CPM as subprojects.
# -DCPM_phosphor-libs_SOURCE=<dir> and -DCPM_phosphor-shell-libs_SOURCE=<dir>
# build local checkouts of them instead.

# 3.24: the phosphor-components and phosphor-shell-libs trees added below ask
# for it. The presets (CMakePresets.json) need 3.25.
cmake_minimum_required(VERSION 3.24)

project(Lambent VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC_PARALLEL_ENABLED ON)

# As the top-level project the unity switch is the CMAKE_UNITY_BUILD cache entry
# (-DCMAKE_UNITY_BUILD=OFF for a non-unity build). Inside a superbuild a cache
# entry would reach every project in the tree, including third-party code that
# does not build as unity, so there the switch is LAMBENT_UNITY_BUILD and the
# setting is a directory variable: this tree and the libraries it adds only.
if(PROJECT_IS_TOP_LEVEL)
    option(CMAKE_UNITY_BUILD "Enable unity builds for faster compilation" ON)
    set(CMAKE_UNITY_BUILD_BATCH_SIZE 16 CACHE STRING "Number of sources per unity batch")
else()
    option(LAMBENT_UNITY_BUILD "Build Lambent and the libraries it adds as unity builds" ON)
    set(CMAKE_UNITY_BUILD ${LAMBENT_UNITY_BUILD})
    set(CMAKE_UNITY_BUILD_BATCH_SIZE 16)
endif()
option(ENABLE_PCH "Share one precompiled header across the test targets" ON)

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

set(QT_MIN_VERSION "6.11.0")
set(KF_MIN_VERSION "6.26.0")

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

# Must come before KDECMakeSettings, which includes CTest and locks
# BUILD_TESTING into the cache as ON.
option(BUILD_TESTING "Build the test suite" OFF)

include(KDEInstallDirs)
# With the prefix /usr, Debian and Ubuntu read share/zsh/vendor-completions,
# not share/zsh/site-functions. The default is empty so that it follows
# KDE_INSTALL_DATADIR at each configure.
set(LAMBENT_ZSH_COMPLETION_DIR "" CACHE STRING
    "Directory for the zsh completions, relative to the prefix or absolute (empty: DATADIR/zsh/site-functions)")
set(LAMBENT_ZSH_COMPLETION_INSTALL_DIR "${LAMBENT_ZSH_COMPLETION_DIR}")
if(LAMBENT_ZSH_COMPLETION_INSTALL_DIR STREQUAL "")
    set(LAMBENT_ZSH_COMPLETION_INSTALL_DIR "${KDE_INSTALL_DATADIR}/zsh/site-functions")
endif()
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(FeatureSummary)

# Makes the Qt6 string-literal rule a compile error rather than a convention:
# no implicit const char* to QString.
add_compile_definitions(QT_NO_CAST_FROM_ASCII)

include(KDEClangFormat)
file(GLOB_RECURSE LAMBENT_CLANG_FORMAT_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/src/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/settings/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/settings/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/cli/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/cli/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/tests/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/lambent/tests/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/settings/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/settings/*.h
)
kde_clang_format(${LAMBENT_CLANG_FORMAT_FILES})

# The Qt lookups every library and the shell share, at this scope before the
# libraries are added: an IMPORTED target belongs to the directory that found
# it, so targets found inside a library subproject (Qt's private modules, XKB
# through GuiPrivate) would be invisible here, and Qt's QML plugin dependency
# walk warns for each one.
find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS
    Concurrent
    Core
    DBus
    Gui
    Qml
    Quick
    QuickControls2
    ShaderTools
    Svg
    WaylandClient
    Widgets
)
qt_policy(SET QTP0001 NEW)
qt_policy(SET QTP0004 NEW)
foreach(_lambent_private GuiPrivate ShaderToolsPrivate WaylandClientPrivate)
    if(NOT TARGET Qt6::${_lambent_private})
        find_package(Qt6${_lambent_private} CONFIG REQUIRED)
    endif()
endforeach()
find_package(Wayland REQUIRED COMPONENTS Client)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PipeWire REQUIRED IMPORTED_TARGET libpipewire-0.3>=1.0.0)
add_feature_info("PipeWire" PipeWire_FOUND "PipeWire video streaming for ScreenCastPortal")
if(NOT TARGET PkgConfig::XKBCOMMON)
    pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET GLOBAL xkbcommon)
else()
    set(XKBCOMMON_FOUND TRUE)
endif()
add_feature_info("xkbcommon" XKBCOMMON_FOUND "XKB keysym parsing for GlobalShortcutsPortal")

# ═══════════════════════════════════════════════════════════════════════════════
# The Phosphor libraries
# ═══════════════════════════════════════════════════════════════════════════════

include(cmake/LambentDependencies.cmake)
# The shader packs, fetched BEFORE the libraries: phosphor-libs fetches its
# own pinned surface packs for its tests, and CPM keeps the first copy
# declared, so fetching them after the libraries let a library's pin decide
# the packs Lambent compiles and installs.
lambent_fetch_dependency(phosphor-shader-packs)
include(${phosphor-shader-packs_SOURCE_DIR}/cmake/PhosphorShaderPacks.cmake)
# Lambent ships its own copy of the Phosphor libraries: with its name set, the
# library trees install only their shared libraries, the layer-shell plugin and
# the notices of the code they compile in, in Lambent's own directories
# (phosphor-libs README, "Use from an app"). No other package's files are
# touched, and the shell runs the commits pinned here.
set(PHOSPHOR_EMBED_APP "lambent")
lambent_add_phosphor_libraries()
# Every executable from here on finds the embedded libraries in the private
# directory, and no other run path.
phosphor_embedded_dirs(LIBDIR LAMBENT_PRIVATE_LIBDIR)
if(IS_ABSOLUTE "${LAMBENT_PRIVATE_LIBDIR}")
    set(_lambent_private_libdir_full "${LAMBENT_PRIVATE_LIBDIR}")
else()
    set(_lambent_private_libdir_full "${CMAKE_INSTALL_PREFIX}/${LAMBENT_PRIVATE_LIBDIR}")
endif()
file(RELATIVE_PATH _lambent_rpath "${KDE_INSTALL_FULL_BINDIR}" "${_lambent_private_libdir_full}")
set(CMAKE_INSTALL_RPATH "$ORIGIN/${_lambent_rpath}")

# Where Lambent's files live: its own folder inside the suite folder every
# Phosphor app shares, in each XDG root. phosphor-libs names the suite folder
# (PHOSPHOR_SUITE_DIRECTORY_NAME); Lambent's own name is set here once and
# reaches the code through the generated version.h.
include("${PHOSPHOR_LIBS_CMAKE_DIR}/PhosphorSuite.cmake")
set(LAMBENT_APP_DIRECTORY_NAME "lambent")

# ═══════════════════════════════════════════════════════════════════════════════
# The application
# ═══════════════════════════════════════════════════════════════════════════════

add_subdirectory(lambent)  # lambent, lambentctl, the bundled shell tree, desktop integration, tests
if(BUILD_TESTING)
    add_subdirectory(settings)  # the control module, which is not installed yet, and its tests
endif()

# ═══════════════════════════════════════════════════════════════════════════════
# Finish
# ═══════════════════════════════════════════════════════════════════════════════

# The shared test PCH covers every test target in this tree and the library
# trees it adds (cmake/PhosphorTestPch.cmake). Also inside a superbuild, where
# each app makes its own call so the PCH has its flags.
if(BUILD_TESTING AND ENABLE_PCH)
    include(PhosphorTestPch)
    phosphor_share_test_pch()
endif()

# Every test of this tree runs with the test isolation of phosphor-libs.
# Last, so that it sees every test.
if(BUILD_TESTING)
    include(PhosphorTestIsolation)
    phosphor_check_test_isolation()
endif()

feature_summary(WHAT REQUIRED_PACKAGES_FOUND REQUIRED_PACKAGES_NOT_FOUND
                     OPTIONAL_PACKAGES_FOUND OPTIONAL_PACKAGES_NOT_FOUND
                FATAL_ON_MISSING_REQUIRED_PACKAGES)
