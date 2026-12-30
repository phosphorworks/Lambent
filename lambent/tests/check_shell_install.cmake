# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs the example shell into a folder of the build tree and compares it
# with its source. Lambent loads the installed copy before the linked-in one,
# so a file that is missing there is missing in the session. The QML then
# shows no picture and no shader, and only the log tells it.
#
# Usage: cmake -DSHELL_BINARY_DIR=<dir> -DSHELL_SOURCE_DIR=<dir>
#              -DSTAGE_DIR=<dir> -P check_shell_install.cmake

file(REMOVE_RECURSE "${STAGE_DIR}")
set(ENV{DESTDIR} "${STAGE_DIR}")
execute_process(COMMAND "${CMAKE_COMMAND}" -P "${SHELL_BINARY_DIR}/cmake_install.cmake"
    OUTPUT_QUIET
    COMMAND_ERROR_IS_FATAL ANY)

file(GLOB_RECURSE installed_shell "${STAGE_DIR}/shell.qml")
list(LENGTH installed_shell count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected one installed shell.qml, found ${count}: ${installed_shell}")
endif()
cmake_path(GET installed_shell PARENT_PATH installed_dir)

file(GLOB_RECURSE source_files RELATIVE "${SHELL_SOURCE_DIR}" "${SHELL_SOURCE_DIR}/*")
list(REMOVE_ITEM source_files CMakeLists.txt .qmlls.ini)
file(GLOB_RECURSE installed_files RELATIVE "${installed_dir}" "${installed_dir}/*")

set(missing ${source_files})
list(REMOVE_ITEM missing ${installed_files})
set(extra ${installed_files})
list(REMOVE_ITEM extra ${source_files})
if(missing OR extra)
    message(FATAL_ERROR "The installed shell differs from its source.\n  missing: ${missing}\n  extra: ${extra}")
endif()
