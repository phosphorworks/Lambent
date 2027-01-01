# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The control module `lambent`: a plugin of the seam `control` that a ModuleHost
# of phosphor-control loads. It writes the settings files of the shell, and the
# shell follows its files.
#
# The pages use the QML modules that the settings app has: Phosphor.Design,
# Phosphor.Style and Phosphor.Settings.

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(_lambent_control_qml_import_paths "${CMAKE_BINARY_DIR}/qml")
foreach(_package PhosphorDesign PhosphorStyle PhosphorSettings PhosphorControl)
    if(${_package}_STATIC_QML_IMPORT_PATH)
        list(APPEND _lambent_control_qml_import_paths "${${_package}_STATIC_QML_IMPORT_PATH}")
    endif()
endforeach()
list(REMOVE_DUPLICATES _lambent_control_qml_import_paths)

# The autogen folders do not exist yet when the resource libraries of the QML module compile.
set_property(DIRECTORY APPEND PROPERTY COMPILE_OPTIONS "-Wno-missing-include-dirs")

add_library(lambent_control_module_qml STATIC)
target_link_libraries(lambent_control_module_qml PUBLIC Qt6::Core Qt6::Qml)
qt_add_qml_module(lambent_control_module_qml
    URI org.phosphor.lambent.controlmodule
    VERSION 1.0
    IMPORT_PATH ${_lambent_control_qml_import_paths}
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qml/org/phosphor/lambent/controlmodule"
    QML_FILES
        qml/AppRules.qml
        qml/BarPage.qml
        qml/BarPicture.qml
        qml/BarWidgets.qml
        qml/BatteryTab.qml
        qml/ChoiceRow.qml
        qml/CountRow.qml
        qml/DegreesBox.qml
        qml/DockPage.qml
        qml/EditableList.qml
        qml/ExtensionRows.qml
        qml/IdleSection.qml
        qml/IdleTimeRow.qml
        qml/LambentExtension.qml
        qml/LambentPage.qml
        qml/ListMenu.qml
        qml/LocationRow.qml
        qml/LockScreenPage.qml
        qml/NightLightPage.qml
        qml/NotificationsPage.qml
        qml/PageRow.qml
        qml/PageSection.qml
        qml/PinnedApps.qml
        qml/PolicyRows.qml
        qml/SliderRow.qml
        qml/SortGrip.qml
        qml/SoundFileRow.qml
        qml/SwitchRow.qml
        qml/TimeRow.qml
        qml/ValueList.qml
        qml/ValueListRow.qml
)
foreach(_module PhosphorControlQml PhosphorDesignQml PhosphorStyleQml PhosphorSettingsQml)
    if(TARGET ${_module})
        add_dependencies(lambent_control_module_qml ${_module})
    endif()
endforeach()

add_library(lambent_control_module_core STATIC
    appearancefile.cpp
    appearancefile.h
    filenotice.cpp
    filenotice.h
    installedapps.cpp
    installedapps.h
    lambentcomposition.cpp
    lambentcomposition.h
    lambentpages.cpp
    lambentpages.h
    lambentsettings.cpp
    lambentsettings.h
    notificationrules.cpp
    notificationrules.h
    notificationspage.cpp
    notificationspage.h
    rulesfile.cpp
    rulesfile.h
    stagedfile.cpp
    stagedfile.h
    trayapps.cpp
    trayapps.h
)
target_include_directories(lambent_control_module_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(lambent_control_module_core PRIVATE
    LAMBENT_APP_DIRECTORY_NAME="${LAMBENT_APP_DIRECTORY_NAME}"
)
target_link_libraries(lambent_control_module_core
    PUBLIC
        lambent_settings
        PhosphorConfig::PhosphorConfig
        PhosphorControl::PhosphorControl
        PhosphorFsLoader::PhosphorFsLoader
        PhosphorShellNotifications::PhosphorShellNotifications
        PhosphorTheme::PhosphorTheme
        Qt6::Core
    PRIVATE
        PhosphorPaths::PhosphorPaths
        PhosphorServiceSni::PhosphorServiceSni
        PhosphorServiceUPower::PhosphorServiceUPower
        PhosphorShell::PhosphorShell
        PhosphorShellLauncher::PhosphorShellLauncher
        Qt6::DBus
)

add_library(lambent_control_module MODULE
    lambentmodule.cpp
    lambentmodule.h
)
target_link_libraries(lambent_control_module
    PRIVATE
        lambent_control_module_core
        lambent_control_module_qml
        lambent_control_module_qmlplugin
)
set_target_properties(lambent_control_module PROPERTIES PREFIX "" OUTPUT_NAME lambent)
phosphor_add_control_module_metadata(lambent_control_module
    METADATA "${CMAKE_CURRENT_SOURCE_DIR}/lambent-module.json"
    VERSION ${PROJECT_VERSION}
)
phosphor_install_seam_plugin(lambent_control_module SEAM control)
if(PROJECT_IS_TOP_LEVEL)
    # Facet loads the module only when both have the same ABI of the Phosphor
    # libraries. The package recipes read the required ABI from this file.
    # Facet has no phosphor-shell-libs, so the module uses its own copy.
    phosphor_install_abi_manifest(
        DESTINATION "${KDE_INSTALL_DATADIR}/${PHOSPHOR_SUITE_DIRECTORY_NAME}/${LAMBENT_APP_DIRECTORY_NAME}"
        FOR lambent_control_module
        REPOSITORIES PhosphorLibs
        FILENAME facet-abi.txt
    )
endif()

include("${PHOSPHOR_LIBS_CMAKE_DIR}/PhosphorLinkFirewall.cmake")
phosphor_link_firewall(lambent_control_module
    TARGETS lambent_control_module
    FORBID "^Phosphor.*Qml(plugin)?$"
    REASON "the settings app has these QML modules, and a second registration in one process ends it"
)
