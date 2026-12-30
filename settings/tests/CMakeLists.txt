# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)

add_executable(test_lambent_module_settings test_lambent_module_settings.cpp)
target_link_libraries(test_lambent_module_settings PRIVATE Qt6::Test lambent_control_module_core)
target_compile_definitions(test_lambent_module_settings PRIVATE
    LAMBENT_MODULE_METADATA="${CMAKE_CURRENT_SOURCE_DIR}/../modules/lambent/lambent-module.json"
)
add_test(NAME test_lambent_module_settings COMMAND test_lambent_module_settings)

# Loads the built plugin as a settings app does. It does not link the core library: that one has the QML module of the
# notifications, and a process can register it only once.
add_executable(test_lambent_module test_lambent_module.cpp)
target_link_libraries(test_lambent_module
    PRIVATE
        Qt6::Test
        PhosphorControl::PhosphorControlTest
)
target_compile_definitions(test_lambent_module PRIVATE
    LAMBENT_CONTROL_MODULE="$<TARGET_FILE:lambent_control_module>"
    LAMBENT_MODULE_METADATA="${CMAKE_CURRENT_SOURCE_DIR}/../modules/lambent/lambent-module.json"
)
add_dependencies(test_lambent_module lambent_control_module)
add_test(NAME test_lambent_module COMMAND test_lambent_module)

phosphor_apply_directory_test_isolation()
set_tests_properties(test_lambent_module_settings test_lambent_module PROPERTIES TIMEOUT 60)
phosphor_append_test_environment(test_lambent_module_settings "QT_QPA_PLATFORM=offscreen")
phosphor_append_test_environment(test_lambent_module "QT_QPA_PLATFORM=offscreen")
