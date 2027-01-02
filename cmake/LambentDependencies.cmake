# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# What Lambent builds from that is not in this repository, each pinned to one
# archive by version, URL and SHA-256: the phosphor-libs, phosphor-components
# and phosphor-shell-libs commits it builds against, the phosphor-shader-packs
# commit whose decoration packs it installs, and the suite's branding release.
# This file is the only place these pins live. phosphor-libs pins its own
# third-party sources (Luau, jsoncons) in its cmake/PhosphorDependencies.cmake,
# at the commit pinned here.
#
# How each archive is obtained, in order:
#
#   1. PHOSPHOR_DEPS_ARCHIVES names a directory holding the archives under their
#      FILE names: these and phosphor-libs'. Each is checked against its SHA-256
#      and extracted into the build tree. Nothing is downloaded and CPM is never
#      loaded, so this is the path an offline packaging build takes.
#   2. PHOSPHOR_LIBS_GIT_REF, PHOSPHOR_COMPONENTS_GIT_REF or
#      PHOSPHOR_SHELL_LIBS_GIT_REF names a branch, tag or commit. CPM clones
#      that library at that ref instead of its pinned archive, for building
#      against a library change before it is pinned.
#   3. Otherwise CPM.cmake (pinned by hash) downloads the pinned archive once
#      into CPM_SOURCE_CACHE, .cache/cpm at this repository's root unless the
#      cache variable or the environment variable says otherwise.
#
# CPM's own override applies to 2 and 3: -DCPM_phosphor-libs_SOURCE=<dir>,
# -DCPM_phosphor-components_SOURCE=<dir> and
# -DCPM_phosphor-shell-libs_SOURCE=<dir> build local checkouts, such as the
# sibling repositories, in place of either.
#
# Script mode, for packagers and CI:
#
#   cmake -DPHOSPHOR_DEPS_FETCH=<dir> -P cmake/LambentDependencies.cmake
#
# downloads every archive the build needs into <dir> under its FILE name and
# checks it: the ones pinned here, then the ones the pinned phosphor-libs tree
# pins, so <dir> can be handed to PHOSPHOR_DEPS_ARCHIVES.
#
# Bumping a pin: change its VERSION, URL, FILE and SHA256 together, with the
# hash taken from a download you checked. Move phosphor-libs and
# phosphor-shell-libs together when the shell libraries need the newer
# phosphor-libs: this file's phosphor-libs pin is the one the shell libraries
# build against here, whatever their own pin says.

include_guard(GLOBAL)

# The address that serves the phosphor-works repositories. Each pin of one of
# them names its archive under this address. With -DPHOSPHOR_FORGE=<url>, a
# build fetches from another address that serves the same archives, such as
# the organization under a new name. The pin files of the pinned libraries
# read the same variable. workspace/tools/sync writes the default.
if(NOT PHOSPHOR_FORGE)
    set(PHOSPHOR_FORGE "https://github.com/phosphorworks")
endif()

# ─── Pins ────────────────────────────────────────────────────────────────────
set(LAMBENT_DEPS phosphor-libs phosphor-components phosphor-shell-libs phosphor-shader-packs branding)

# The phosphor-libs commit (LGPL-2.1-or-later, phosphorworks/phosphor-libs).
# A commit, not a release, so VERSION is the commit hash.
set(LAMBENT_DEP_phosphor-libs_VERSION "072cf53ac473a0bd7dd8164e7fa6a011f42a196c")
set(LAMBENT_DEP_phosphor-libs_URL "${PHOSPHOR_FORGE}/phosphor-libs/archive/072cf53ac473a0bd7dd8164e7fa6a011f42a196c.tar.gz")
set(LAMBENT_DEP_phosphor-libs_FILE "phosphor-libs-072cf53ac473a0bd7dd8164e7fa6a011f42a196c.tar.gz")
set(LAMBENT_DEP_phosphor-libs_SHA256 "285b6f095c7ae1cf9ee4abac9dadc100cac35cea3cc1bc75f71c12516932c8ce")

# The phosphor-components commit (LGPL-2.1-or-later,
# phosphorworks/phosphor-components): the QML modules Phosphor.Design, used by
# phosphor-shell-libs and the bundled shell, and Phosphor.Style and
# Phosphor.Settings, used by the pages of the control module. Added after
# phosphor-libs and before phosphor-shell-libs so the shell libraries reuse
# this pin.
set(LAMBENT_DEP_phosphor-components_VERSION "7de49d94aeb0e34bdfa95fa5a8123073c1cd41ab")
set(LAMBENT_DEP_phosphor-components_URL "${PHOSPHOR_FORGE}/phosphor-components/archive/7de49d94aeb0e34bdfa95fa5a8123073c1cd41ab.tar.gz")
set(LAMBENT_DEP_phosphor-components_FILE "phosphor-components-7de49d94aeb0e34bdfa95fa5a8123073c1cd41ab.tar.gz")
set(LAMBENT_DEP_phosphor-components_SHA256 "ad9f4f770f7d8dc20e05965b8c7ffd2f854b0946579ced879d35b437d92cb290")

# The phosphor-shell-libs commit (LGPL-2.1-or-later,
# phosphorworks/phosphor-shell-libs): the theme, popout and Phosphor.* surface
# libraries and the system service libraries the shell is built from. Added
# after phosphor-libs, so the phosphor-libs pin above is the one it uses.
set(LAMBENT_DEP_phosphor-shell-libs_VERSION "c7d4edefe103370c34a98d1685687bf014af5fd0")
set(LAMBENT_DEP_phosphor-shell-libs_URL "${PHOSPHOR_FORGE}/phosphor-shell-libs/archive/c7d4edefe103370c34a98d1685687bf014af5fd0.tar.gz")
set(LAMBENT_DEP_phosphor-shell-libs_FILE "phosphor-shell-libs-c7d4edefe103370c34a98d1685687bf014af5fd0.tar.gz")
set(LAMBENT_DEP_phosphor-shell-libs_SHA256 "53b06e910cd911cbba1853f940d4fa056e9a76858d704c174d680e41318d616c")

# The phosphor-shader-packs commit (LGPL-2.1-or-later with some GPL-3.0-or-later
# shaders, phosphorworks/phosphor-shader-packs): the surface decoration packs
# the shell's chrome draws, installed from it with its
# cmake/PhosphorShaderPacks.cmake. A commit, so VERSION is the commit hash.
set(LAMBENT_DEP_phosphor-shader-packs_VERSION "d169d3ca3213acb2ccdfd3608eb3fb12663e199c")
set(LAMBENT_DEP_phosphor-shader-packs_URL "${PHOSPHOR_FORGE}/phosphor-shader-packs/archive/d169d3ca3213acb2ccdfd3608eb3fb12663e199c.tar.gz")
set(LAMBENT_DEP_phosphor-shader-packs_FILE "phosphor-shader-packs-d169d3ca3213acb2ccdfd3608eb3fb12663e199c.tar.gz")
set(LAMBENT_DEP_phosphor-shader-packs_SHA256 "2f8b6b149d38b99062cb05a27c44689505258875072b4b22fe0e0852ab89df40")

# The suite's branding release (CC-BY-SA-4.0, phosphorworks/branding): Lambent's
# icon, installed from it with its cmake/PhosphorBranding.cmake.
set(LAMBENT_DEP_branding_VERSION "0.3.1")
set(LAMBENT_DEP_branding_URL "${PHOSPHOR_FORGE}/branding/releases/download/v0.3.1/phosphor-branding-0.3.1.tar.gz")
set(LAMBENT_DEP_branding_FILE "phosphor-branding-0.3.1.tar.gz")
set(LAMBENT_DEP_branding_SHA256 "d6ec9261d4391148f5c21dfb02be410214d42ea675f1558a826042d63f495094")

# CPM.cmake itself, the same release the libraries pin, so they use this copy.
set(LAMBENT_CPM_VERSION "0.43.2")
set(LAMBENT_CPM_SHA256 "49a3bef91ceb65bb66d57255e12d1ffd22abc2f6408fa9fe4534c544a2f232aa")

get_filename_component(_LAMBENT_DEPS_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# _lambent_extract(<archive> <dest> <stamp>): <archive> unpacked into <dest> with
# its single top-level directory removed. The stamp is written after the
# extraction finishes, so one cut short is redone next time.
function(_lambent_extract archive dest stamp)
    if(EXISTS "${stamp}" AND IS_DIRECTORY "${dest}")
        return()
    endif()
    file(REMOVE_RECURSE "${dest}" "${dest}.tmp")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${dest}.tmp")
    file(GLOB _top LIST_DIRECTORIES true "${dest}.tmp/*")
    list(LENGTH _top _count)
    if(_count EQUAL 1 AND IS_DIRECTORY "${_top}")
        file(RENAME "${_top}" "${dest}")
        file(REMOVE_RECURSE "${dest}.tmp")
    else()
        file(RENAME "${dest}.tmp" "${dest}")
    endif()
    file(TOUCH "${stamp}")
endfunction()

# _lambent_download_file(<url> <file> <sha256> <hint> <limit>...): <url> as <file>.
# To a .part file, renamed only once its hash checks, so a broken download
# never sits under the real name. Three tries, because a network fault is often
# short. A wrong hash or an HTTP error such as 404 gets no second one. <hint>
# ends the message of a failed download, and <limit> is the time limit that
# file(DOWNLOAD) gets.
function(_lambent_download_file url file sha256 hint)
    foreach(try RANGE 1 3)
        file(DOWNLOAD "${url}" "${file}.part" ${ARGN} STATUS status LOG log)
        list(GET status 0 code)
        if(code EQUAL 0 OR try EQUAL 3
           OR (code EQUAL 22 AND NOT log MATCHES "returned error: (403|408|429|5[0-9][0-9])"))
            break()
        endif()
        message(STATUS "Could not download ${url} (${status}). Trying again in 5 seconds")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 5)
    endforeach()
    if(NOT code EQUAL 0)
        file(REMOVE "${file}.part")
        list(GET status 1 why)
        message(FATAL_ERROR "Could not download ${url}: ${why}. ${hint}")
    endif()
    file(SHA256 "${file}.part" have)
    if(NOT have STREQUAL sha256)
        file(REMOVE "${file}.part")
        message(FATAL_ERROR "${url} does not match its pin:\n  expected ${sha256}\n  got      ${have}")
    endif()
    file(RENAME "${file}.part" "${file}")
endfunction()

# ─── Script mode: download every archive ─────────────────────────────────────
if(CMAKE_SCRIPT_MODE_FILE)
    if(NOT PHOSPHOR_DEPS_FETCH)
        message(FATAL_ERROR "usage: cmake -DPHOSPHOR_DEPS_FETCH=<dir> -P ${CMAKE_CURRENT_LIST_FILE}")
    endif()
    get_filename_component(_dir "${PHOSPHOR_DEPS_FETCH}" ABSOLUTE)
    file(MAKE_DIRECTORY "${_dir}")
    foreach(_name IN LISTS LAMBENT_DEPS)
        set(_file "${_dir}/${LAMBENT_DEP_${_name}_FILE}")
        set(_have "")
        if(EXISTS "${_file}")
            file(SHA256 "${_file}" _have)
        endif()
        if(NOT _have STREQUAL LAMBENT_DEP_${_name}_SHA256)
            message(STATUS "Downloading ${LAMBENT_DEP_${_name}_URL}")
            _lambent_download_file("${LAMBENT_DEP_${_name}_URL}" "${_file}"
                "${LAMBENT_DEP_${_name}_SHA256}"
                "Run the script again: it keeps the archives that it has." INACTIVITY_TIMEOUT 60)
        endif()
        message(STATUS "${LAMBENT_DEP_${_name}_FILE}: ok")
    endforeach()
    # phosphor-libs' own pins, read from the pinned tree itself, so this list
    # can never fall behind a phosphor-libs bump. phosphor-components and
    # phosphor-shell-libs pin nothing besides phosphor-libs and each other,
    # whose pins here take their place.
    set(_libs_tmp "${_dir}/.phosphor-libs-${LAMBENT_DEP_phosphor-libs_VERSION}")
    _lambent_extract("${_dir}/${LAMBENT_DEP_phosphor-libs_FILE}" "${_libs_tmp}" "${_libs_tmp}.stamp")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DPHOSPHOR_DEPS_FETCH=${_dir}"
                "-DPHOSPHOR_FORGE=${PHOSPHOR_FORGE}"
                -P "${_libs_tmp}/cmake/PhosphorDependencies.cmake"
        RESULT_VARIABLE _rc)
    file(REMOVE_RECURSE "${_libs_tmp}" "${_libs_tmp}.stamp")
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "Fetching the archives phosphor-libs ${LAMBENT_DEP_phosphor-libs_VERSION} pins failed")
    endif()
    return()
endif()

# ─── Configure mode ──────────────────────────────────────────────────────────
set(PHOSPHOR_DEPS_ARCHIVES "" CACHE PATH
    "Directory holding the pinned dependency archives (cmake/LambentDependencies.cmake), for an offline build. Empty: download them with CPM")
set(PHOSPHOR_LIBS_GIT_REF "" CACHE STRING
    "Build phosphor-libs from this git branch, tag or commit instead of the pinned archive. Empty: the pin")
set(PHOSPHOR_COMPONENTS_GIT_REF "" CACHE STRING
    "Build phosphor-components from this git branch, tag or commit instead of the pinned archive. Empty: the pin")
set(PHOSPHOR_SHELL_LIBS_GIT_REF "" CACHE STRING
    "Build phosphor-shell-libs from this git branch, tag or commit instead of the pinned archive. Empty: the pin")

# CPM.cmake, loaded at the including directory's scope rather than from inside
# a function: CPM keeps part of its state in ordinary variables of the scope
# that includes it. Not loaded at all for an offline build. The cached copy is
# checked against its hash on every configure, so a broken-off download left in
# the cache is replaced rather than included.
if(NOT PHOSPHOR_DEPS_ARCHIVES AND NOT COMMAND CPMAddPackage)
    if(NOT DEFINED CPM_SOURCE_CACHE AND NOT DEFINED ENV{CPM_SOURCE_CACHE})
        set(CPM_SOURCE_CACHE "${_LAMBENT_DEPS_ROOT}/.cache/cpm" CACHE PATH
            "Where CPM.cmake keeps downloaded packages, shared by every build directory")
    endif()
    if(DEFINED CPM_SOURCE_CACHE)
        set(_lambent_cpm_file "${CPM_SOURCE_CACHE}/cpm/CPM_${LAMBENT_CPM_VERSION}.cmake")
    else()
        set(_lambent_cpm_file "$ENV{CPM_SOURCE_CACHE}/cpm/CPM_${LAMBENT_CPM_VERSION}.cmake")
    endif()
    set(_lambent_cpm_have "")
    if(EXISTS "${_lambent_cpm_file}")
        file(SHA256 "${_lambent_cpm_file}" _lambent_cpm_have)
    endif()
    if(NOT _lambent_cpm_have STREQUAL LAMBENT_CPM_SHA256)
        _lambent_download_file(
            "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${LAMBENT_CPM_VERSION}/CPM.cmake"
            "${_lambent_cpm_file}" "${LAMBENT_CPM_SHA256}"
            "Configure with network access once, or pass -DPHOSPHOR_DEPS_ARCHIVES=<dir> with the archives cmake/LambentDependencies.cmake pins."
            TIMEOUT 60)
    endif()
    include("${_lambent_cpm_file}")
endif()

# lambent_fetch_dependency(<name>)
#
# Makes the pinned archive <name> (one of LAMBENT_DEPS) available and sets
# <name>_SOURCE_DIR in the caller's scope to its unpacked tree. Only fetches the
# source. What to build from it is the caller's business.
function(lambent_fetch_dependency name)
    if(NOT name IN_LIST LAMBENT_DEPS)
        message(FATAL_ERROR "lambent_fetch_dependency: '${name}' is not pinned in ${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
    endif()
    set(_version "${LAMBENT_DEP_${name}_VERSION}")
    set(_sha "${LAMBENT_DEP_${name}_SHA256}")
    if(PHOSPHOR_DEPS_ARCHIVES)
        set(_archive "${PHOSPHOR_DEPS_ARCHIVES}/${LAMBENT_DEP_${name}_FILE}")
        if(NOT EXISTS "${_archive}")
            message(FATAL_ERROR
                "PHOSPHOR_DEPS_ARCHIVES is ${PHOSPHOR_DEPS_ARCHIVES}, which has no ${LAMBENT_DEP_${name}_FILE}. "
                "Fill it with cmake -DPHOSPHOR_DEPS_FETCH=<dir> -P cmake/LambentDependencies.cmake")
        endif()
        file(SHA256 "${_archive}" _have)
        if(NOT _have STREQUAL _sha)
            message(FATAL_ERROR "${_archive} does not match its pin:\n  expected ${_sha}\n  got      ${_have}")
        endif()
        set(_root "${CMAKE_BINARY_DIR}/_phosphor_deps")
        set(_dest "${_root}/${name}-${_version}")
        _lambent_extract("${_archive}" "${_dest}" "${_root}/.${name}-${_version}-${_sha}")
        set(${name}_SOURCE_DIR "${_dest}" PARENT_SCOPE)
        return()
    endif()
    CPMAddPackage(NAME ${name}
                  URL "${LAMBENT_DEP_${name}_URL}"
                  URL_HASH SHA256=${_sha}
                  DOWNLOAD_ONLY YES)
    set(${name}_SOURCE_DIR "${${name}_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

# _lambent_add_library_tree(<name> <git ref>): adds the pinned <name> tree as a
# subproject. A macro, so CPM sets <name>_SOURCE_DIR and <name>_BINARY_DIR in the
# caller's scope.
macro(_lambent_add_library_tree name ref)
    if(PHOSPHOR_DEPS_ARCHIVES)
        lambent_fetch_dependency(${name})
        set(${name}_BINARY_DIR "${CMAKE_BINARY_DIR}/_deps/${name}-build")
        add_subdirectory("${${name}_SOURCE_DIR}" "${${name}_BINARY_DIR}")
    elseif(ref)
        CPMAddPackage(NAME ${name}
                      GIT_REPOSITORY "${PHOSPHOR_FORGE}/${name}.git"
                      GIT_TAG "${ref}"
                      GIT_SHALLOW NO)
    else()
        CPMAddPackage(NAME ${name}
                      URL "${LAMBENT_DEP_${name}_URL}"
                      URL_HASH SHA256=${LAMBENT_DEP_${name}_SHA256})
    endif()
endmacro()

# A package build that builds phosphor-libs on its own, from the commit pinned
# above, turns this on: Lambent and phosphor-shell-libs then link that
# installed phosphor-libs, and the tree is not built. The Nix package does this
# (packaging/nix/package.nix), so that phosphor-libs is a derivation of its
# own, which CI caches. Nothing checks the commit of the installed libraries:
# the build that installs them must take the pin from this file.
option(PHOSPHOR_LIBS_INSTALLED
    "Link an installed phosphor-libs, built from the pinned commit, instead of building the pinned tree" OFF)
# The CMake packages of the installed phosphor-libs that Lambent links. Each
# finds the packages that it needs itself, and each library of
# phosphor-shell-libs finds those that it links.
set(LAMBENT_PHOSPHOR_PACKAGES
    PhosphorAnimation PhosphorControl PhosphorFsLoader PhosphorIdentity PhosphorIpc PhosphorLayer PhosphorPaths
    PhosphorRegistry PhosphorServiceIdle PhosphorShaders PhosphorSurface PhosphorSurfaceQuick
    PhosphorWayland)

# The same for phosphor-components, built on its own from the commit pinned
# above against the same installed phosphor-libs. The Nix package does this
# too (packaging/nix/phosphor-components.nix).
option(PHOSPHOR_COMPONENTS_INSTALLED
    "Link an installed phosphor-components, built from the pinned commit, instead of building the pinned tree" OFF)
# The CMake packages of the installed phosphor-components that Lambent links.
set(LAMBENT_COMPONENTS_PACKAGES PhosphorDesign PhosphorStyle PhosphorSettings)

# The same for phosphor-shell-libs, built on its own from the commit pinned
# above against the same installed phosphor-libs and phosphor-components. The
# Nix package does this too (packaging/nix/phosphor-shell-libs.nix). The
# package of a STATIC QML module defines the plugin under the name that Qt
# gives it in the tree (PhosphorShellBarQmlplugin), so Lambent links the same
# names either way.
option(PHOSPHOR_SHELL_LIBS_INSTALLED
    "Link an installed phosphor-shell-libs, built from the pinned commit, instead of building the pinned tree" OFF)
# The CMake packages of the installed phosphor-shell-libs that Lambent links.
set(LAMBENT_SHELL_LIBS_PACKAGES
    PhosphorPopout PhosphorServiceBluetooth PhosphorServiceBrightness PhosphorServiceClipboard PhosphorServiceFiles
    PhosphorServiceIconTheme PhosphorServiceLock PhosphorServiceMpris PhosphorServiceNetwork PhosphorServiceNightLight
    PhosphorServiceNotifications PhosphorServicePipeWire PhosphorServicePolkit PhosphorServiceSession
    PhosphorServiceSni PhosphorServiceUPower PhosphorShell PhosphorShellBar PhosphorShellControlCenter
    PhosphorShellDashboard PhosphorShellDesktop PhosphorShellFilePicker PhosphorShellLauncher PhosphorShellLock
    PhosphorShellNotifications PhosphorShellPicker PhosphorShellPolkit PhosphorShellPower PhosphorShellWidgets
    PhosphorTheme)

# lambent_add_phosphor_libraries()
#
# Adds phosphor-libs, phosphor-components (Phosphor.Design, Phosphor.Style and
# Phosphor.Settings), and phosphor-shell-libs as subprojects, so every
# find_package and target_link_libraries call for a Phosphor library resolves
# to their targets.
# phosphor-shell-libs finds phosphor-libs and phosphor-components already added
# and uses them.
# Leaves phosphor-libs_SOURCE_DIR, phosphor-shell-libs_SOURCE_DIR and
# their _BINARY_DIR set in the caller's scope, and the library tree's helper
# modules (PhosphorTestIsolation, PhosphorTestPch) on CMAKE_MODULE_PATH. Call it
# from the top-level CMakeLists, once ECM, Qt and the compile definitions every
# library must share are set up.
#
# With PHOSPHOR_LIBS_INSTALLED, it finds the installed packages of
# phosphor-libs instead (LAMBENT_PHOSPHOR_PACKAGES), and only unpacks the
# pinned tree, for its CMake modules (the install functions and the test
# helpers). Lambent then installs no copy of those libraries. Their
# layer-shell plugin is in Qt's plugin directory of that installation, where
# the wrapper of the Nix package points Qt.
#
# With PHOSPHOR_COMPONENTS_INSTALLED and PHOSPHOR_SHELL_LIBS_INSTALLED as well,
# it finds their installed packages (LAMBENT_COMPONENTS_PACKAGES and
# LAMBENT_SHELL_LIBS_PACKAGES) in place of adding those trees. Both need
# PHOSPHOR_LIBS_INSTALLED, and PHOSPHOR_SHELL_LIBS_INSTALLED also needs
# PHOSPHOR_COMPONENTS_INSTALLED.
macro(lambent_add_phosphor_libraries)
    if(PHOSPHOR_LIBS_INSTALLED)
        foreach(_lambent_package IN LISTS LAMBENT_PHOSPHOR_PACKAGES)
            find_package(${_lambent_package} CONFIG REQUIRED)
        endforeach()
        message(STATUS "Lambent: links the installed phosphor-libs in ${PhosphorPaths_DIR}")
        lambent_fetch_dependency(phosphor-libs)
        set(PHOSPHOR_LIBS_CMAKE_DIR "${phosphor-libs_SOURCE_DIR}/cmake")
    else()
        _lambent_add_library_tree(phosphor-libs "${PHOSPHOR_LIBS_GIT_REF}")
        if(NOT TARGET PhosphorIpc)
            message(FATAL_ERROR "phosphor-libs at ${phosphor-libs_SOURCE_DIR} declared no PhosphorIpc target")
        endif()
    endif()
    if(PHOSPHOR_COMPONENTS_INSTALLED)
        if(NOT PHOSPHOR_LIBS_INSTALLED)
            message(FATAL_ERROR "PHOSPHOR_COMPONENTS_INSTALLED needs PHOSPHOR_LIBS_INSTALLED: "
                                "the installed components link an installed phosphor-libs")
        endif()
        foreach(_lambent_package IN LISTS LAMBENT_COMPONENTS_PACKAGES)
            find_package(${_lambent_package} CONFIG REQUIRED)
        endforeach()
        message(STATUS "Lambent: links the installed phosphor-components in ${PhosphorDesign_DIR}")
    elseif(NOT TARGET PhosphorDesign::PhosphorDesignQml)
        if(PHOSPHOR_DEPS_ARCHIVES)
            lambent_fetch_dependency(phosphor-components)
        elseif(PHOSPHOR_COMPONENTS_GIT_REF)
            CPMAddPackage(NAME phosphor-components
                          GIT_REPOSITORY "${PHOSPHOR_FORGE}/phosphor-components.git"
                          GIT_TAG "${PHOSPHOR_COMPONENTS_GIT_REF}"
                          GIT_SHALLOW NO
                          DOWNLOAD_ONLY YES)
        else()
            CPMAddPackage(NAME phosphor-components
                          URL "${LAMBENT_DEP_phosphor-components_URL}"
                          URL_HASH SHA256=${LAMBENT_DEP_phosphor-components_SHA256}
                          DOWNLOAD_ONLY YES)
        endif()
        set(PHOSPHOR_COMPONENTS_QML_INSTALL OFF)
        add_subdirectory("${phosphor-components_SOURCE_DIR}/libs/phosphor-design"
                         "${CMAKE_BINARY_DIR}/_deps/phosphor-design-build")
        # The pages of the control module and their tests use these two. The settings app brings its own copy, so
        # nothing of them is installed.
        include("${PHOSPHOR_LIBS_CMAKE_DIR}/PhosphorSuite.cmake")
        foreach(_lambent_component style settings)
            add_subdirectory("${phosphor-components_SOURCE_DIR}/libs/phosphor-${_lambent_component}"
                             "${CMAKE_BINARY_DIR}/_deps/phosphor-${_lambent_component}-build" EXCLUDE_FROM_ALL)
        endforeach()
        if(NOT TARGET PhosphorDesign::PhosphorDesignQml)
            message(FATAL_ERROR
                "phosphor-components at ${phosphor-components_SOURCE_DIR} declared no PhosphorDesign::PhosphorDesignQml target")
        endif()
    endif()
    if(PHOSPHOR_SHELL_LIBS_INSTALLED)
        if(NOT PHOSPHOR_LIBS_INSTALLED OR NOT PHOSPHOR_COMPONENTS_INSTALLED)
            message(FATAL_ERROR "PHOSPHOR_SHELL_LIBS_INSTALLED needs PHOSPHOR_LIBS_INSTALLED and "
                                "PHOSPHOR_COMPONENTS_INSTALLED: the installed shell libraries link them")
        endif()
        foreach(_lambent_package IN LISTS LAMBENT_SHELL_LIBS_PACKAGES)
            find_package(${_lambent_package} CONFIG REQUIRED)
        endforeach()
        message(STATUS "Lambent: links the installed phosphor-shell-libs in ${PhosphorShell_DIR}")
    else()
        _lambent_add_library_tree(phosphor-shell-libs "${PHOSPHOR_SHELL_LIBS_GIT_REF}")
        if(NOT TARGET PhosphorShell)
            message(FATAL_ERROR "phosphor-shell-libs at ${phosphor-shell-libs_SOURCE_DIR} declared no PhosphorShell target")
        endif()
    endif()
    list(APPEND CMAKE_MODULE_PATH "${PHOSPHOR_LIBS_CMAKE_DIR}")
endmacro()
