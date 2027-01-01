# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)

add_executable(test_lambent_module_settings test_lambent_module_settings.cpp)
target_link_libraries(test_lambent_module_settings PRIVATE Qt6::Test lambent_control_module_core)
target_compile_definitions(test_lambent_module_settings PRIVATE
    LAMBENT_MODULE_METADATA="${CMAKE_CURRENT_SOURCE_DIR}/../modules/lambent/lambent-module.json"
)
add_test(NAME test_lambent_module_settings COMMAND test_lambent_module_settings)

# A module with the page of Phosphor that Lambent adds rows and a tab to.
add_library(lambent_test_session_module MODULE sessionmodule.cpp)
target_link_libraries(lambent_test_session_module PRIVATE PhosphorControl::PhosphorControl Qt6::Core)
file(CONFIGURE OUTPUT session-module.json CONTENT [=[{
    "Id": "phosphor", "ApiVersion": 1, "Name": "Phosphor",
    "Pages": [ { "Id": "session", "Name": "Session and power" } ],
    "ExtensionPoints": [ { "Page": "session", "Id": "idle-lock", "Version": 1 },
                         { "Page": "session", "Id": "tabs", "Version": 1 } ] }
]=] @ONLY)
phosphor_add_control_module_metadata(lambent_test_session_module
    METADATA "${CMAKE_CURRENT_BINARY_DIR}/session-module.json"
)
phosphor_stamp_seam_plugin(lambent_test_session_module)

# Loads the built plugin as a settings app does.
add_executable(test_lambent_module test_lambent_module.cpp)
target_link_libraries(test_lambent_module
    PRIVATE
        Qt6::Test
        PhosphorControl::PhosphorControlTest
)
target_compile_definitions(test_lambent_module PRIVATE
    LAMBENT_CONTROL_MODULE="$<TARGET_FILE:lambent_control_module>"
    LAMBENT_SESSION_MODULE="$<TARGET_FILE:lambent_test_session_module>"
)
add_dependencies(test_lambent_module lambent_control_module lambent_test_session_module)
# Each test loads a copy of the plugin, and a process can take only one.
set(lambent_module_tests "")
foreach(test IN ITEMS theHostTakesTheModule thePagesAreBelowDesktop thePageOfPhosphorHasItsParts)
    add_test(NAME test_lambent_module.${test} COMMAND test_lambent_module ${test})
    list(APPEND lambent_module_tests test_lambent_module.${test})
endforeach()

# The QML pages, with the QML modules that the settings app gives them.
add_executable(test_lambent_pages test_lambent_pages.cpp)
target_link_libraries(test_lambent_pages
    PRIVATE
        lambent_control_module_core
        lambent_control_module_qml
        lambent_control_module_qmlplugin
        PhosphorControl::PhosphorControlQml
        PhosphorControlQmlplugin
        PhosphorDesign::PhosphorDesignQml
        PhosphorDesignQmlplugin
        PhosphorServiceUPower::PhosphorServiceUPower
        PhosphorSettings::PhosphorSettingsQml
        PhosphorSettingsQmlplugin
        PhosphorShell::PhosphorShell
        PhosphorStyle::PhosphorStyleQml
        PhosphorStyleQmlplugin
        Qt6::DBus
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Test
)
target_compile_definitions(test_lambent_pages PRIVATE
    LAMBENT_MODULE_METADATA="${CMAKE_CURRENT_SOURCE_DIR}/../modules/lambent/lambent-module.json"
    LAMBENT_BAR_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/../../lambent/src/barcontroller.cpp"
)
add_test(NAME test_lambent_pages COMMAND test_lambent_pages)

phosphor_apply_directory_test_isolation()
phosphor_append_test_environment(test_lambent_module_settings "QT_QPA_PLATFORM=offscreen")
foreach(test IN LISTS lambent_module_tests)
    phosphor_apply_test_isolation(test_lambent_module ${test})
    phosphor_append_test_environment(${test} "QT_QPA_PLATFORM=offscreen")
endforeach()
phosphor_append_test_environment(test_lambent_pages "QT_QPA_PLATFORM=offscreen")
set_tests_properties(test_lambent_module_settings ${lambent_module_tests} test_lambent_pages PROPERTIES TIMEOUT 60)
