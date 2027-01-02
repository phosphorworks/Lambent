# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The settings files with plain values, for each program that reads or writes them: ConfigFile, and the tables of what
# idle.json, power-policy.json, bell.json, nightlight.json and desktop.json can hold. BellSound plays the bell for the shell and for
# the settings page. It must not depend on the shell.

add_library(lambent_settings STATIC
    BellSound.h
    bellsound.cpp
    ConfigFile.h
    configfile.cpp
    SettingsTables.h
)
# A plugin can link it too.
set_target_properties(lambent_settings PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(lambent_settings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(lambent_settings PUBLIC Qt6::Core PhosphorFsLoader::PhosphorFsLoader)
