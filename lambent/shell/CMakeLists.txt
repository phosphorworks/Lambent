# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Bundle the example shell QML/shaders as a Qt QML module. Three things
# we get from doing it this way instead of plain install(DIRECTORY ...):
#
#   1. qmlcachegen runs at build time → cold-start parse cost amortized
#      into the binary, not paid by every user on every launch.
#   2. qmlsc type-checks bindings; typed bindings compile to C++ skipping
#      the JS engine on the hot binding path.
#   3. The resource is linked into the lambent binary, so a fresh
#      install with no XDG config and no /usr/share/phosphor-works/lambent/ install
#      still has a working default shell to fall back on (main.cpp hands
#      ShellLoader qrc:/qt/qml/Lambent/Shell/shell.qml, which it loads
#      when it finds no shell.qml on disk).
#
# The same files are still installed to ${DATADIR}/phosphor-works/lambent/ by the
# install(DIRECTORY) at the end of this file, so users can `cp -r` and edit.
# Both paths read identical source — the resource is the build-time
# snapshot, the installed files are the user-editable copy.

cmake_minimum_required(VERSION 3.16)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Quick Qml)

qt_policy(SET QTP0001 NEW)

# qt_add_qml_module's metatype generation walks AUTOMOC-produced
# json files. Without AUTOMOC the call fails inside qt6_extract_metatypes
# even for a pure-QML module that ships no C++ types — the macro emits
# the registration TU unconditionally.
set(CMAKE_AUTOMOC ON)

# Suppress -Wmissing-include-dirs for the targets generated below by
# qt_add_qml_module (main module + qmlplugin + qmltyperegistration). Qt
# adds `<target>_autogen/include` to each sub-target's -I list, but this
# example carries no Q_OBJECT declarations, so AUTOMOC produces nothing
# and the include dir is either empty or — after `--clean-first` —
# missing entirely. cc1plus then fires the warning before AUTOMOC has a
# chance to recreate the path.
set_property(DIRECTORY APPEND PROPERTY COMPILE_OPTIONS "-Wno-missing-include-dirs")

set(_lambent_shell_import_paths "${CMAKE_BINARY_DIR}/qml")
if(DEFINED PhosphorDesign_STATIC_QML_IMPORT_PATH AND NOT PhosphorDesign_STATIC_QML_IMPORT_PATH STREQUAL "")
    list(APPEND _lambent_shell_import_paths "${PhosphorDesign_STATIC_QML_IMPORT_PATH}")
endif()

qt_add_qml_module(lambent_shell
    URI Lambent.Shell
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    IMPORT_PATH ${_lambent_shell_import_paths}
    DEPENDENCIES
        Phosphor.Design
    # The module's build-tree output directory must END in the URI path
    # (Lambent/Shell) or qmllint and other QML tooling can't
    # resolve the module. The default is CMAKE_CURRENT_BINARY_DIR, which
    # doesn't — so place it under a URI-shaped subdirectory. This is a
    # build-tree path only; the linked-in resource still lives at
    # qrc:/qt/qml/Lambent/Shell via RESOURCE_PREFIX above.
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Lambent/Shell
    QML_FILES
        shell.qml
        AppearanceBarPreview.qml
        QuickSettingsSurface.qml
        StatusIconSurfaces.qml
        AppearanceSurfaces.qml
        CheatsheetSurface.qml
        FilePickerSurface.qml
        GlobalShortcutsDialog.qml
        GlobalShortcutsSurface.qml
        NotificationSurfaces.qml
        OsdTriggers.qml
        DefaultWallpaper.qml
        LauncherStart.qml
        DesktopCards.qml
        DesktopDialogCard.qml
        DesktopIconMenu.qml
        DesktopLayer.qml
        DesktopMenus.qml
        SessionHoldMessage.qml
        SessionLockCoordinator.qml
        SessionLockScreens.qml
        SystemBellSurface.qml
        TransientDrawer.qml
        WhatsNewPanel.qml
    RESOURCES
        wallpapers/spectrum.png
        wallpapers/wallpaper.png
        wallpapers/ember.png
        shaders/frosted_glass.frag
        shaders/gradient.frag
        shaders/corners.glsl
        shaders/shadow.glsl
)

target_link_libraries(lambent_shell
    PUBLIC
        PhosphorDesign::PhosphorDesignQml
        PhosphorDesignQmlplugin
)

# Install the example shell so users can copy it into their config dir and
# edit. ShellLoader::resolve() probes Lambent's folder of the suite in
# GenericConfigLocation (~/.config), then in GenericDataLocation (this
# install), then the linked-in qrc:/ copy that main.cpp hands it. The copy on
# disk finds its shaders and pictures beside it, so this installs every file
# except the build file, with no list of file types to keep up to date. Qt
# writes .qmlls.ini into the source folder (QT_QML_GENERATE_QMLLS_INI), with a
# path of the build tree in it.
install(DIRECTORY ./
    DESTINATION ${KDE_INSTALL_DATADIR}/${PHOSPHOR_SUITE_DIRECTORY_NAME}/${LAMBENT_APP_DIRECTORY_NAME}
    PATTERN "CMakeLists.txt" EXCLUDE
    PATTERN ".qmlls.ini" EXCLUDE
)
