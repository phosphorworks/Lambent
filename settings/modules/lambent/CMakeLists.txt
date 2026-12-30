# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The control module `lambent`: a plugin of the seam `control` that a ModuleHost
# of phosphor-control loads. It writes the settings files of the shell, and the
# shell follows its files.
#
# It has no QML pages yet, so nothing installs it, and only a build with tests
# makes it. A settings app that finds the module leaves out the settings that
# its pages must show, such as the idle times. Install it with
# phosphor_install_seam_plugin(lambent_control_module SEAM control) and
# phosphor_install_embedded(FOR lambent_control_module) when the pages are here.

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_library(lambent_control_module_core STATIC
    appearancefile.cpp
    appearancefile.h
    filenotice.cpp
    filenotice.h
    lambentcomposition.cpp
    lambentcomposition.h
    lambentpages.cpp
    lambentpages.h
    lambentsettings.cpp
    lambentsettings.h
    notificationrules.cpp
    notificationrules.h
    rulesfile.cpp
    rulesfile.h
    stagedfile.cpp
    stagedfile.h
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
        PhosphorShellNotifications::PhosphorShellNotificationsQml
        PhosphorTheme::PhosphorTheme
        Qt6::Core
    PRIVATE
        PhosphorPaths::PhosphorPaths
)

add_library(lambent_control_module MODULE
    lambentmodule.cpp
    lambentmodule.h
)
target_link_libraries(lambent_control_module PRIVATE lambent_control_module_core)
set_target_properties(lambent_control_module PROPERTIES PREFIX "" OUTPUT_NAME lambent)
phosphor_add_control_module_metadata(lambent_control_module
    METADATA "${CMAKE_CURRENT_SOURCE_DIR}/lambent-module.json"
)
phosphor_stamp_seam_plugin(lambent_control_module)
