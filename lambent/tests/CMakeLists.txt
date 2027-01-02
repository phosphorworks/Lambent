# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Lambent's unit tests. These compile the shell sources they need directly
# rather than linking the lambent binary. Every phosphor-shell-libs target
# exists here; the if(TARGET ...) guards are kept so a test still reads as
# declaring what it links.

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)

# Only the shell's own src. If a test ever needs another tree's fixture, add
# the path on that one target with target_include_directories and say why.
include_directories(
    ${LAMBENT_SOURCE_DIR}/src
)

# ═══════════════════════════════════════════════════════════════════════════════
# Shell-process controllers, factories and popout transports
# ═══════════════════════════════════════════════════════════════════════════════
# These targets compile the shell sources they need directly rather than
# linking the lambent binary, so a guard test stays a unit test of one class.
#
# The classes live in the GPL shell binary, so they are tested here rather
# than from the LGPL bar module's own QuickTest suite (which covers the QML
# delegates). The headers are listed so AUTOMOC generates BarController's
# moc: the Q_OBJECT vtable and factoryIdsChanged live there, not in the .cpp.
add_executable(test_bar_controller
    test_bar_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/BarController.h
    ${LAMBENT_SOURCE_DIR}/src/barcontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/QmlComponentBarWidgetFactory.h
    ${LAMBENT_SOURCE_DIR}/src/qmlcomponentbarwidgetfactory.cpp
)
target_link_libraries(test_bar_controller
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        PhosphorRegistry::PhosphorRegistry
)
# src-rooted includes, matching the other tests that compile src/ sources,
# so the test survives a move of either tree.
target_include_directories(test_bar_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_bar_controller COMMAND test_bar_controller)

# The quick settings and airplane suites run their fixtures on a dbus-daemon
# of their own, started from phosphor-libs' test bus config.
find_program(LAMBENT_DBUS_DAEMON dbus-daemon REQUIRED)
set(LAMBENT_TEST_BUS_CONFIG "${PHOSPHOR_LIBS_CMAKE_DIR}/test-session-bus.conf")
if(NOT EXISTS "${LAMBENT_TEST_BUS_CONFIG}")
    message(FATAL_ERROR "phosphor-libs has no ${LAMBENT_TEST_BUS_CONFIG}")
endif()

add_executable(test_quick_settings_controller
    test_quick_settings_controller.cpp
    FakeQuickSettings.h
    ${LAMBENT_SOURCE_DIR}/src/QuickSettingsController.h
    ${LAMBENT_SOURCE_DIR}/src/quicksettingscontroller.cpp
)
target_link_libraries(test_quick_settings_controller PRIVATE Qt6::Test Qt6::Core Qt6::DBus
    lambent_settings
    PhosphorPaths::PhosphorPaths PhosphorServiceNightLight::PhosphorServiceNightLight)
target_include_directories(test_quick_settings_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_compile_definitions(test_quick_settings_controller PRIVATE
    LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
add_test(NAME test_quick_settings_controller COMMAND test_quick_settings_controller)

add_executable(test_airplane_controller
    test_airplane_controller.cpp
    FakeRadios.h
    ${LAMBENT_SOURCE_DIR}/src/AirplaneController.h
    ${LAMBENT_SOURCE_DIR}/src/airplanecontroller.cpp
)
target_link_libraries(test_airplane_controller PRIVATE Qt6::Test Qt6::DBus
    PhosphorServiceNetwork::PhosphorServiceNetwork
    PhosphorServiceBluetooth::PhosphorServiceBluetooth)
target_compile_definitions(test_airplane_controller PRIVATE
    LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
add_test(NAME test_airplane_controller COMMAND test_airplane_controller)

add_executable(test_color_mode_controller
    test_color_mode_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/ColorModeController.h
    ${LAMBENT_SOURCE_DIR}/src/colormodecontroller.cpp
)
target_link_libraries(test_color_mode_controller PRIVATE Qt6::Test Qt6::DBus PhosphorTheme::PhosphorTheme)
add_test(NAME test_color_mode_controller COMMAND test_color_mode_controller)

# The gap between windows, against a stand-in of the compositor's settings.
add_executable(test_window_gap_controller
    test_window_gap_controller.cpp
    FakePlacementSettings.h
    ${LAMBENT_SOURCE_DIR}/src/PlacementSettings.h
    ${LAMBENT_SOURCE_DIR}/src/placementsettings.cpp
    ${LAMBENT_SOURCE_DIR}/src/WindowGapController.h
    ${LAMBENT_SOURCE_DIR}/src/windowgapcontroller.cpp
)
target_link_libraries(test_window_gap_controller
    PRIVATE
        Qt6::Test
        PhosphorIpc::PhosphorIpc
        PhosphorTheme::PhosphorTheme
)
add_test(NAME test_window_gap_controller COMMAND test_window_gap_controller)

add_executable(test_status_icons_controller
    test_status_icons_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/StatusIconsController.h
    ${LAMBENT_SOURCE_DIR}/src/StatusIconsSource.h
    ${LAMBENT_SOURCE_DIR}/src/statusiconscontroller.cpp
)
target_include_directories(test_status_icons_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_status_icons_controller PRIVATE Qt6::Test PhosphorTheme::PhosphorTheme)
add_test(NAME test_status_icons_controller COMMAND test_status_icons_controller)


# D-Bus org.freedesktop.impl.portal.FileChooser backend over a private dbus-daemon.
if(TARGET PhosphorShellFilePicker::PhosphorShellFilePicker)
    add_executable(test_file_chooser_portal
        test_file_chooser_portal.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileChooserPortal.h
        ${LAMBENT_SOURCE_DIR}/src/filechooserportal.cpp
    )
    target_include_directories(test_file_chooser_portal PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_file_chooser_portal
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::DBus
            PhosphorShellFilePicker::PhosphorShellFilePicker
    )
    target_compile_definitions(test_file_chooser_portal PRIVATE
        LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
    add_test(NAME test_file_chooser_portal COMMAND test_file_chooser_portal)
endif()

# D-Bus org.freedesktop.impl.portal.Inhibit backend and shared PortalDesktopHost over a private dbus-daemon.
if(TARGET PhosphorShellFilePicker::PhosphorShellFilePicker)
    add_executable(test_inhibit_portal
        test_inhibit_portal.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileChooserPortal.h
        ${LAMBENT_SOURCE_DIR}/src/filechooserportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleController.h
        ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
        ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
        ${LAMBENT_SOURCE_DIR}/src/InhibitPortal.h
        ${LAMBENT_SOURCE_DIR}/src/inhibitportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/PortalDesktopHost.h
        ${LAMBENT_SOURCE_DIR}/src/portaldesktophost.cpp
    )
    target_include_directories(test_inhibit_portal PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_inhibit_portal
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::DBus
            lambent_settings
            PhosphorPaths::PhosphorPaths
            PhosphorServiceIdle::PhosphorServiceIdle
            PhosphorShellFilePicker::PhosphorShellFilePicker
            PhosphorWayland::PhosphorWayland
    )
    target_compile_definitions(test_inhibit_portal PRIVATE
        LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
    add_test(NAME test_inhibit_portal COMMAND test_inhibit_portal)
endif()

# D-Bus org.freedesktop.impl.portal.GlobalShortcuts backend and shared PortalDesktopHost over a private dbus-daemon.
if(TARGET PhosphorShellFilePicker::PhosphorShellFilePicker)
    add_executable(test_global_shortcuts_portal
        test_global_shortcuts_portal.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileChooserPortal.h
        ${LAMBENT_SOURCE_DIR}/src/filechooserportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/GlobalShortcutsPortal.h
        ${LAMBENT_SOURCE_DIR}/src/globalshortcutsportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleController.h
        ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
        ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
        ${LAMBENT_SOURCE_DIR}/src/InhibitPortal.h
        ${LAMBENT_SOURCE_DIR}/src/inhibitportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/PortalDesktopHost.h
        ${LAMBENT_SOURCE_DIR}/src/portaldesktophost.cpp
    )
    target_include_directories(test_global_shortcuts_portal PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_global_shortcuts_portal
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::DBus
            lambent_settings
            PhosphorIpc::PhosphorIpc
            PhosphorPaths::PhosphorPaths
            PhosphorServiceIdle::PhosphorServiceIdle
            PhosphorShellFilePicker::PhosphorShellFilePicker
            PhosphorWayland::PhosphorWayland
            PkgConfig::XKBCOMMON
    )
    target_compile_definitions(test_global_shortcuts_portal PRIVATE
        LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
    add_test(NAME test_global_shortcuts_portal COMMAND test_global_shortcuts_portal)
endif()

# D-Bus org.freedesktop.impl.portal.Screenshot and ScreenCast backends over a
# private dbus-daemon and an in-process libwayland capture server.
if(TARGET PhosphorShellFilePicker::PhosphorShellFilePicker)
    find_package(Wayland REQUIRED COMPONENTS Client Server)
    find_program(LAMBENT_WAYLAND_SCANNER wayland-scanner REQUIRED)
    set(_lambent_capture_proto_dir "${phosphor-libs_SOURCE_DIR}/libs/phosphor-wayland/protocols")
    set(_lambent_test_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated-protocols")
    file(MAKE_DIRECTORY "${_lambent_test_gen_dir}")
    foreach(_proto ext-foreign-toplevel-list-v1 ext-image-capture-source-v1 ext-image-copy-capture-v1)
        add_custom_command(
            OUTPUT "${_lambent_test_gen_dir}/${_proto}-server-protocol.h"
                   "${_lambent_test_gen_dir}/${_proto}-protocol.c"
            COMMAND "${LAMBENT_WAYLAND_SCANNER}" server-header
                    "${_lambent_capture_proto_dir}/${_proto}.xml"
                    "${_lambent_test_gen_dir}/${_proto}-server-protocol.h"
            COMMAND "${LAMBENT_WAYLAND_SCANNER}" private-code
                    "${_lambent_capture_proto_dir}/${_proto}.xml"
                    "${_lambent_test_gen_dir}/${_proto}-protocol.c"
            DEPENDS "${_lambent_capture_proto_dir}/${_proto}.xml"
            COMMENT "Lambent tests: generating ${_proto} server protocol code"
        )
        set_source_files_properties("${_lambent_test_gen_dir}/${_proto}-protocol.c" PROPERTIES
            SKIP_PRECOMPILE_HEADERS ON
            SKIP_UNITY_BUILD_INCLUSION ON
        )
    endforeach()

    add_library(lambent_test_capture_server STATIC
        "${_lambent_test_gen_dir}/ext-foreign-toplevel-list-v1-server-protocol.h"
        "${_lambent_test_gen_dir}/ext-foreign-toplevel-list-v1-protocol.c"
        "${_lambent_test_gen_dir}/ext-image-capture-source-v1-server-protocol.h"
        "${_lambent_test_gen_dir}/ext-image-capture-source-v1-protocol.c"
        "${_lambent_test_gen_dir}/ext-image-copy-capture-v1-server-protocol.h"
        "${_lambent_test_gen_dir}/ext-image-copy-capture-v1-protocol.c"
    )
    set_target_properties(lambent_test_capture_server PROPERTIES UNITY_BUILD OFF AUTOMOC OFF)
    target_include_directories(lambent_test_capture_server PUBLIC "${_lambent_test_gen_dir}")
    target_link_libraries(lambent_test_capture_server PUBLIC Wayland::Server)

    add_executable(test_screenshot_portal
        test_screenshot_portal.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileChooserPortal.h
        ${LAMBENT_SOURCE_DIR}/src/filechooserportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleController.h
        ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
        ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
        ${LAMBENT_SOURCE_DIR}/src/InhibitPortal.h
        ${LAMBENT_SOURCE_DIR}/src/inhibitportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/PortalDesktopHost.h
        ${LAMBENT_SOURCE_DIR}/src/portaldesktophost.cpp
        ${LAMBENT_SOURCE_DIR}/src/ScreenshotPortal.h
        ${LAMBENT_SOURCE_DIR}/src/screenshotportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/PortalColor.h
        ${LAMBENT_SOURCE_DIR}/src/portalcolor.cpp
    )
    target_include_directories(test_screenshot_portal PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_screenshot_portal
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::DBus
            lambent_settings
            PhosphorPaths::PhosphorPaths
            PhosphorServiceIdle::PhosphorServiceIdle
            PhosphorShellFilePicker::PhosphorShellFilePicker
            PhosphorWayland::PhosphorWayland
            Wayland::Client
            lambent_test_capture_server
    )
    target_compile_definitions(test_screenshot_portal PRIVATE
        LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
    add_test(NAME test_screenshot_portal COMMAND test_screenshot_portal)

    add_executable(test_screencast_portal
        test_screencast_portal.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileChooserPortal.h
        ${LAMBENT_SOURCE_DIR}/src/filechooserportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleController.h
        ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
        ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
        ${LAMBENT_SOURCE_DIR}/src/InhibitPortal.h
        ${LAMBENT_SOURCE_DIR}/src/inhibitportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/PortalColor.h
        ${LAMBENT_SOURCE_DIR}/src/portalcolor.cpp
        ${LAMBENT_SOURCE_DIR}/src/PortalDesktopHost.h
        ${LAMBENT_SOURCE_DIR}/src/portaldesktophost.cpp
        ${LAMBENT_SOURCE_DIR}/src/ScreenCastPortal.h
        ${LAMBENT_SOURCE_DIR}/src/screencastportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/ScreenshotPortal.h
        ${LAMBENT_SOURCE_DIR}/src/screenshotportal.cpp
    )
    target_include_directories(test_screencast_portal PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_screencast_portal
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::DBus
            lambent_settings
            PhosphorPaths::PhosphorPaths
            PhosphorServiceIdle::PhosphorServiceIdle
            PhosphorShellFilePicker::PhosphorShellFilePicker
            PhosphorWayland::PhosphorWayland
            Wayland::Client
            PkgConfig::PipeWire
            lambent_test_capture_server
    )
    target_compile_definitions(test_screencast_portal PRIVATE
        LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
    # PkgConfig::PipeWire adds -D_REENTRANT, which does not match the shared test PCH flags.
    set_target_properties(test_screencast_portal PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
    add_test(NAME test_screencast_portal COMMAND test_screencast_portal)
endif()

# The appearance that other programs follow. The snapshot rule and the wire
# form are plain data. The IPC target answers real calls on two routers with
# private sockets, as the shell socket and the appearance socket.
add_executable(test_appearance_ipc
    test_appearance_ipc.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearanceSnapshot.h
    ${LAMBENT_SOURCE_DIR}/src/appearancesnapshot.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearancePublisher.h
    ${LAMBENT_SOURCE_DIR}/src/appearancepublisher.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearanceFeed.h
    ${LAMBENT_SOURCE_DIR}/src/appearancefeed.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearanceIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/appearanceipctarget.cpp
)
target_link_libraries(test_appearance_ipc PRIVATE Qt6::Test Qt6::Gui PhosphorIpc::PhosphorIpc
    PhosphorTheme::PhosphorTheme)
add_test(NAME test_appearance_ipc COMMAND test_appearance_ipc)

# End-to-end wallpaper palette generation (in-process PaletteGenerator with no
# external matugen) and async TemplateFanout rendering.
if(TARGET PhosphorShellPicker::PhosphorShellPickerQml)
    add_executable(test_appearance_fanout
        test_appearance_fanout.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppearanceSnapshot.h
        ${LAMBENT_SOURCE_DIR}/src/appearancesnapshot.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppearancePublisher.h
        ${LAMBENT_SOURCE_DIR}/src/appearancepublisher.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppearanceFeed.h
        ${LAMBENT_SOURCE_DIR}/src/appearancefeed.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppearanceTemplateFanout.h
        ${LAMBENT_SOURCE_DIR}/src/appearancetemplatefanout.cpp
    )
    target_include_directories(test_appearance_fanout PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_appearance_fanout
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            PhosphorFsLoader::PhosphorFsLoader
            PhosphorTheme::PhosphorTheme
            PhosphorShellPicker::PhosphorShellPickerQml
    )
    add_test(NAME test_appearance_fanout COMMAND test_appearance_fanout)
endif()

# The shell never reads its own appearance socket: the process-wide switch
# that main.cpp sets, against a router on that socket and a scene that reads
# the theme of Phosphor.Design.
add_executable(test_shell_desktop_follow
    test_shell_desktop_follow.cpp
    ${LAMBENT_SOURCE_DIR}/src/DesktopFollow.h
)
target_link_libraries(test_shell_desktop_follow PRIVATE Qt6::Test Qt6::Quick PhosphorIpc::PhosphorIpc
    PhosphorDesign::PhosphorDesignQml PhosphorDesignQmlplugin)
add_test(NAME test_shell_desktop_follow COMMAND test_shell_desktop_follow)

# D-Bus org.freedesktop.impl.portal.Settings backend and the portal host, over
# a private dbus-daemon, with a stand-in for the frontend that asks its
# backends as xdg-desktop-portal does. The loop guard runs the real color mode
# controller against it.
add_executable(test_settings_portal
    test_settings_portal.cpp
    ${LAMBENT_SOURCE_DIR}/src/PortalDesktopHost.h
    ${LAMBENT_SOURCE_DIR}/src/portaldesktophost.cpp
    ${LAMBENT_SOURCE_DIR}/src/SettingsPortal.h
    ${LAMBENT_SOURCE_DIR}/src/settingsportal.cpp
    ${LAMBENT_SOURCE_DIR}/src/PortalColor.h
    ${LAMBENT_SOURCE_DIR}/src/portalcolor.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearanceSnapshot.h
    ${LAMBENT_SOURCE_DIR}/src/appearancesnapshot.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearancePublisher.h
    ${LAMBENT_SOURCE_DIR}/src/appearancepublisher.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearanceFeed.h
    ${LAMBENT_SOURCE_DIR}/src/appearancefeed.cpp
    ${LAMBENT_SOURCE_DIR}/src/ColorModeController.h
    ${LAMBENT_SOURCE_DIR}/src/colormodecontroller.cpp
)
target_link_libraries(test_settings_portal PRIVATE Qt6::Test Qt6::Gui Qt6::DBus PhosphorTheme::PhosphorTheme)
target_compile_definitions(test_settings_portal PRIVATE
    LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
add_test(NAME test_settings_portal COMMAND test_settings_portal)

# The notification center. The server under it runs on a private
# peer-to-peer bus, so this needs no session daemon.
if(TARGET PhosphorServiceNotifications::PhosphorServiceNotifications)
    add_executable(test_notification_controller
        test_notification_controller.cpp
        ${LAMBENT_SOURCE_DIR}/src/NotificationController.h
        ${LAMBENT_SOURCE_DIR}/src/notificationcontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/TimedSwitch.h
        ${LAMBENT_SOURCE_DIR}/src/timedswitch.cpp
    )
    target_link_libraries(test_notification_controller
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::DBus
            PhosphorServiceNotifications::PhosphorServiceNotifications
            PhosphorServiceIconTheme::PhosphorServiceIconTheme
            PhosphorWayland::PhosphorWayland
    )
    target_include_directories(test_notification_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    add_test(NAME test_notification_controller COMMAND test_notification_controller)

    # The switches on the first page of Quick Settings, and the message of a refused change.
    add_executable(test_tile_switches
        test_tile_switches.cpp
        FakeQuickSettings.h
        FakeRadios.h
        ${LAMBENT_SOURCE_DIR}/src/TileSwitches.h
        ${LAMBENT_SOURCE_DIR}/src/tileswitches.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleController.h
        ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
        ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
        ${LAMBENT_SOURCE_DIR}/src/KeepAwakeController.h
        ${LAMBENT_SOURCE_DIR}/src/keepawakecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/AirplaneController.h
        ${LAMBENT_SOURCE_DIR}/src/airplanecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/ColorModeController.h
        ${LAMBENT_SOURCE_DIR}/src/colormodecontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/NotificationController.h
        ${LAMBENT_SOURCE_DIR}/src/notificationcontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/QuickSettingsController.h
        ${LAMBENT_SOURCE_DIR}/src/quicksettingscontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/StatusIconsController.h
        ${LAMBENT_SOURCE_DIR}/src/StatusIconsSource.h
        ${LAMBENT_SOURCE_DIR}/src/statusiconscontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/statusiconsservices.cpp
        ${LAMBENT_SOURCE_DIR}/src/TimedSwitch.h
        ${LAMBENT_SOURCE_DIR}/src/timedswitch.cpp
    )
    target_link_libraries(test_tile_switches
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::DBus
            lambent_settings
            PhosphorPaths::PhosphorPaths
            PhosphorServiceBluetooth::PhosphorServiceBluetooth
            PhosphorServiceIconTheme::PhosphorServiceIconTheme
            PhosphorServiceNetwork::PhosphorServiceNetwork
            PhosphorServiceNightLight::PhosphorServiceNightLight
            PhosphorServiceNotifications::PhosphorServiceNotifications
            PhosphorServicePipeWire::PhosphorServicePipeWire
            PhosphorServiceUPower::PhosphorServiceUPower
            PhosphorTheme::PhosphorTheme
            PhosphorWayland::PhosphorWayland
            PhosphorServiceIdle::PhosphorServiceIdle
    )
    target_include_directories(test_tile_switches PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_compile_definitions(test_tile_switches PRIVATE
        LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
    add_test(NAME test_tile_switches COMMAND test_tile_switches)
endif()

# The compositor as the sender of a message, over a private dbus-daemon.
add_executable(test_compositor_process
    test_compositor_process.cpp
    ${LAMBENT_SOURCE_DIR}/src/CompositorProcess.h
    ${LAMBENT_SOURCE_DIR}/src/compositorprocess.cpp
)
target_link_libraries(test_compositor_process PRIVATE Qt6::Test Qt6::Core Qt6::Gui Qt6::DBus Wayland::Client)
target_include_directories(test_compositor_process PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_compile_definitions(test_compositor_process PRIVATE
    LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
add_test(NAME test_compositor_process COMMAND test_compositor_process)

# The switch with an end time, against a clock that the test moves.
add_executable(test_timed_switch
    test_timed_switch.cpp
    ${LAMBENT_SOURCE_DIR}/src/TimedSwitch.h
    ${LAMBENT_SOURCE_DIR}/src/timedswitch.cpp
)
target_link_libraries(test_timed_switch PRIVATE Qt6::Test Qt6::Core)
target_include_directories(test_timed_switch PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_timed_switch COMMAND test_timed_switch)

# The switch that keeps the session awake, against a Phosphor of the test.
add_executable(test_keep_awake_controller
    test_keep_awake_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleController.h
    ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
    ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
    ${LAMBENT_SOURCE_DIR}/src/KeepAwakeController.h
    ${LAMBENT_SOURCE_DIR}/src/keepawakecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/TimedSwitch.h
    ${LAMBENT_SOURCE_DIR}/src/timedswitch.cpp
)
target_link_libraries(test_keep_awake_controller
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::DBus
        Qt6::Gui
        lambent_settings
        PhosphorPaths::PhosphorPaths
        PhosphorServiceIdle::PhosphorServiceIdle
        PhosphorWayland::PhosphorWayland
)
target_include_directories(test_keep_awake_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_keep_awake_controller COMMAND test_keep_awake_controller)

# --help and --version with no display, and the windows of the shell for screen readers after it.
add_executable(test_command_line
    test_command_line.cpp
    ${LAMBENT_SOURCE_DIR}/src/CommandLine.h
    ${LAMBENT_SOURCE_DIR}/src/commandline.cpp
)
target_link_libraries(test_command_line
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
)
target_include_directories(test_command_line PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_command_line COMMAND test_command_line)

# SIGTERM, SIGINT and SIGHUP quit the event loop. The test sends each one to itself.
add_executable(test_quit_signals
    test_quit_signals.cpp
    ${LAMBENT_SOURCE_DIR}/src/QuitSignals.h
    ${LAMBENT_SOURCE_DIR}/src/quitsignals.cpp
)
target_link_libraries(test_quit_signals
    PRIVATE
        Qt6::Test
        Qt6::Core
)
target_include_directories(test_quit_signals PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_quit_signals COMMAND test_quit_signals)

# A SIGHUP that the process ignores at its start, as under nohup, stays ignored.
add_executable(test_quit_signals_ignored
    test_quit_signals_ignored.cpp
    ${LAMBENT_SOURCE_DIR}/src/QuitSignals.h
    ${LAMBENT_SOURCE_DIR}/src/quitsignals.cpp
)
target_link_libraries(test_quit_signals_ignored
    PRIVATE
        Qt6::Test
        Qt6::Core
)
target_include_directories(test_quit_signals_ignored PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_quit_signals_ignored COMMAND test_quit_signals_ignored)

# One heap trim after the last popout surface is gone. A counter stands in for malloc_trim.
add_executable(test_idle_heap_trim
    test_idle_heap_trim.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleHeapTrim.h
    ${LAMBENT_SOURCE_DIR}/src/idleheaptrim.cpp
)
target_link_libraries(test_idle_heap_trim
    PRIVATE
        Qt6::Test
        Qt6::Core
)
target_include_directories(test_idle_heap_trim PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_idle_heap_trim COMMAND test_idle_heap_trim)

# The sound of the `audio` IPC target, against a PipeWire server of the test.
add_executable(test_audio_control
    test_audio_control.cpp
    ${LAMBENT_SOURCE_DIR}/src/AudioControl.h
    ${LAMBENT_SOURCE_DIR}/src/audiocontrol.cpp
)
target_include_directories(test_audio_control PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_audio_control
    PRIVATE
        Qt6::Test
        Qt6::Core
        PhosphorServicePipeWire::PhosphorServicePipeWire
)
add_test(NAME test_audio_control COMMAND test_audio_control)

# The OSD broker: the kinds that it accepts and the fan-out to its hosts.
add_executable(test_osd_controller
    test_osd_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/OsdController.h
    ${LAMBENT_SOURCE_DIR}/src/osdcontroller.cpp
)
target_link_libraries(test_osd_controller
    PRIVATE
        Qt6::Test
        Qt6::Core
)
target_include_directories(test_osd_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_osd_controller COMMAND test_osd_controller)

# The shell's motion root: settle profile, QML default publication, and
# the portal's reduced-motion decoding.
add_executable(test_shell_motion
    test_shell_motion.cpp
    ${LAMBENT_SOURCE_DIR}/src/ShellMotion.h
    ${LAMBENT_SOURCE_DIR}/src/shellmotion.cpp
)
target_link_libraries(test_shell_motion
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::DBus
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        PhosphorAnimation::PhosphorAnimation
        PhosphorAnimation::PhosphorAnimationQml
)
target_include_directories(test_shell_motion PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_shell_motion COMMAND test_shell_motion)

if(TARGET PhosphorShellPicker::PhosphorShellPickerQml)
    add_executable(test_shell_appearance_entry
        test_shell_appearance_entry.cpp
        ${LAMBENT_SOURCE_DIR}/src/PickerController.h
        ${LAMBENT_SOURCE_DIR}/src/pickercontroller.cpp
    )
    target_include_directories(test_shell_appearance_entry PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_shell_appearance_entry PRIVATE
        Qt6::Test Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick
        PhosphorPaths::PhosphorPaths PhosphorLayer::PhosphorLayer PhosphorShell::PhosphorShell
        PhosphorShellPicker::PhosphorShellPickerQml PhosphorShellPickerQmlplugin
        PhosphorShellWidgets::PhosphorShellWidgetsQml PhosphorShellWidgetsQmlplugin
        PhosphorTheme::PhosphorThemeQml PhosphorThemeQmlplugin
        PhosphorShell::PhosphorShellQml PhosphorShellQmlplugin
        PhosphorIpc::PhosphorIpcQml PhosphorIpcQmlplugin
        PhosphorShellBar::PhosphorShellBarQml PhosphorShellBarQmlplugin
        PhosphorServiceSni::PhosphorServiceSni
        lambent_shell lambent_shellplugin
    )
    add_test(NAME test_shell_appearance_entry COMMAND test_shell_appearance_entry)
endif()

# The chrome decoration resolver: tree JSON + the bundled packs to a stage
# list per shell surface path.
#
# It resolves against the real decoration packs, from the pinned
# phosphor-shader-packs tree (PHOSPHOR_SURFACE_PACKS_DIR, set in
# lambent/CMakeLists.txt).
add_executable(test_shell_chrome
    test_shell_chrome.cpp
    FakePlacementSettings.h
    ${LAMBENT_SOURCE_DIR}/src/PlacementSettings.h
    ${LAMBENT_SOURCE_DIR}/src/placementsettings.cpp
    ${LAMBENT_SOURCE_DIR}/src/ShellChrome.h
    ${LAMBENT_SOURCE_DIR}/src/shellchrome.cpp
)
target_link_libraries(test_shell_chrome
    PRIVATE
        PhosphorPaths::PhosphorPaths
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        PhosphorIpc::PhosphorIpc
        # Declared rather than taken transitively through PhosphorSurface:
        # ShellChrome.h includes <PhosphorShaders/ShaderPresetStore.h> and holds
        # the store by unique_ptr, so the edge belongs to this target too.
        PhosphorShaders::PhosphorShaders
        PhosphorSurface::PhosphorSurface
        PhosphorTheme::PhosphorTheme
)
target_compile_definitions(test_shell_chrome PRIVATE LAMBENT_SURFACE_PACKS_DIR="${PHOSPHOR_SURFACE_PACKS_DIR}")
target_include_directories(test_shell_chrome PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_shell_chrome COMMAND test_shell_chrome)

# What it costs to OPEN a bar panel: a fence against a blocking service
# construction moving back onto the click path. Needs the Phosphor.Bar QML
# module and every service the panels import.
if(TARGET PhosphorShellBar::PhosphorShellBarQml AND TARGET PhosphorServiceNetwork::PhosphorServiceNetwork)
    add_executable(test_panel_open_cost test_panel_open_cost.cpp)
    target_link_libraries(test_panel_open_cost
        PRIVATE
            PhosphorControl::PhosphorControl
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorShell::PhosphorShell
            PhosphorShell::PhosphorShellQml
            PhosphorShellQmlplugin
            PhosphorShellBar::PhosphorShellBarQml
            PhosphorShellBarQmlplugin
            PhosphorShellWidgets::PhosphorShellWidgetsQml
            PhosphorShellWidgetsQmlplugin
            PhosphorTheme::PhosphorThemeQml
            PhosphorThemeQmlplugin
            PhosphorServiceNetwork::PhosphorServiceNetwork
            PhosphorServiceBluetooth::PhosphorServiceBluetooth
            PhosphorServiceUPower::PhosphorServiceUPower
            PhosphorServiceMpris::PhosphorServiceMpris
            PhosphorServicePipeWire::PhosphorServicePipeWire
            PhosphorServiceSni::PhosphorServiceSni
            # The popout host is built per open by the transport, so it is
            # on the click path too and is measured alongside the panels.
            PhosphorPopout::PhosphorPopoutQml
            PhosphorPopoutQmlplugin
    )
    target_compile_definitions(test_panel_open_cost PRIVATE LAMBENT_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/qml")
    add_test(NAME test_panel_open_cost COMMAND test_panel_open_cost)
endif()

# The toast broker behind the `notifications` IPC target.
add_executable(test_toast_controller
    test_toast_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/ToastController.h
    ${LAMBENT_SOURCE_DIR}/src/toastcontroller.cpp
)
target_link_libraries(test_toast_controller
    PRIVATE
        Qt6::Test
        Qt6::Core
)
target_include_directories(test_toast_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
add_test(NAME test_toast_controller COMMAND test_toast_controller)

# The time of the drawer's OSD and arrival toast: a toast that an OSD covers
# returns after it (TransientDrawer.qml of the shell module).
add_executable(test_transient_drawer test_transient_drawer.cpp)
target_link_libraries(test_transient_drawer
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Qml
        lambent_shell
        lambent_shellplugin
)
add_test(NAME test_transient_drawer COMMAND test_transient_drawer)

# When the launcher closes for an app that it starts, and when it drops the start (LauncherStart.qml).
add_executable(test_launcher_start test_launcher_start.cpp)
target_link_libraries(test_launcher_start
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        lambent_shell
        lambent_shellplugin
)
add_test(NAME test_launcher_start COMMAND test_launcher_start)

# Ties BarController's registered type names to the QML the Phosphor.Bar
# module actually ships. Gated on the bar module target, since it links that
# module and its plugin registrar to resolve the types.
if(TARGET PhosphorShellBar::PhosphorShellBarQml)
    add_executable(test_bar_widget_types
        test_bar_widget_types.cpp
        ${LAMBENT_SOURCE_DIR}/src/BarController.h
        ${LAMBENT_SOURCE_DIR}/src/barcontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/QmlComponentBarWidgetFactory.h
        ${LAMBENT_SOURCE_DIR}/src/qmlcomponentbarwidgetfactory.cpp
    )
    target_include_directories(test_bar_widget_types PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_bar_widget_types
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorRegistry::PhosphorRegistry
            # The module AND its plugin registrar: without the registrar the
            # static module registers no types and every lookup would "fail"
            # for the wrong reason.
            PhosphorShellBar::PhosphorShellBarQml
            PhosphorShellBarQmlplugin
    )
    add_test(NAME test_bar_widget_types COMMAND test_bar_widget_types)
endif()

# Compile linked shell modules using their actual service type registrations.
# Each static module needs its plugin registrar to resolve imports. Also create
# QuickSettings in a foreign context to exercise its controller bridge.
if(TARGET PhosphorShellBar::PhosphorShellBarQml AND TARGET PhosphorServiceNetwork::PhosphorServiceNetwork)
    add_executable(test_shell_qml_compiles
        test_shell_qml_compiles.cpp
        FakePlacementModesHost.h
        ${LAMBENT_SOURCE_DIR}/src/ControlCenterController.h
        ${LAMBENT_SOURCE_DIR}/src/controlcentercontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileChooserPortal.h
        ${LAMBENT_SOURCE_DIR}/src/filechooserportal.cpp
        ${LAMBENT_SOURCE_DIR}/src/QmlComponentTileFactory.h
        ${LAMBENT_SOURCE_DIR}/src/qmlcomponenttilefactory.cpp
        ${LAMBENT_SOURCE_DIR}/src/ToastController.h
        ${LAMBENT_SOURCE_DIR}/src/toastcontroller.cpp
    )
    target_include_directories(test_shell_qml_compiles PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_shell_qml_compiles
        PRIVATE
            PhosphorControl::PhosphorControl
            Qt6::Test
            Qt6::Core
            Qt6::DBus
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorRegistry::PhosphorRegistry
            PhosphorShellBar::PhosphorShellBarQml
            PhosphorShellBarQmlplugin
            PhosphorShellControlCenter::PhosphorShellControlCenterQml
            PhosphorShellControlCenterQmlplugin
            PhosphorShellNotifications::PhosphorShellNotificationsQml
            PhosphorShellNotificationsQmlplugin
            PhosphorShellDashboard::PhosphorShellDashboardQml
            PhosphorShellDashboardQmlplugin
            PhosphorShellLauncher::PhosphorShellLauncher
            PhosphorShellLauncher::PhosphorShellLauncherQml
            PhosphorShellLauncherQmlplugin
            PhosphorShellPower::PhosphorShellPowerQml
            PhosphorShellPowerQmlplugin
            PhosphorShellPicker::PhosphorShellPickerQml
            PhosphorShellPickerQmlplugin
            PhosphorShellDesktop::PhosphorShellDesktopQml
            PhosphorShellDesktopQmlplugin
            PhosphorServiceFiles::PhosphorServiceFiles
            PhosphorShellPolkit::PhosphorShellPolkitQml
            PhosphorShellPolkitQmlplugin
            PhosphorShellFilePicker::PhosphorShellFilePicker
            PhosphorDesign::PhosphorDesignQml
            PhosphorDesignQmlplugin
            PhosphorIpc::PhosphorIpc
            PhosphorIpc::PhosphorIpcQml
            PhosphorIpcQmlplugin
            PhosphorShellLock::PhosphorShellLockQml
            PhosphorShellLockQmlplugin
            PhosphorShellWidgets::PhosphorShellWidgetsQml
            PhosphorShellWidgetsQmlplugin
            PhosphorShell::PhosphorShellQml
            PhosphorShellQmlplugin
            PhosphorPopout::PhosphorPopoutQml
            PhosphorPopoutQmlplugin
            PhosphorTheme::PhosphorThemeQml
            PhosphorThemeQmlplugin
            PhosphorServiceSni::PhosphorServiceSni
            PhosphorServiceIconTheme::PhosphorServiceIconTheme
            PhosphorServiceUPower::PhosphorServiceUPower
            PhosphorServiceMpris::PhosphorServiceMpris
            PhosphorServicePipeWire::PhosphorServicePipeWire
            PhosphorServiceNetwork::PhosphorServiceNetwork
            PhosphorServiceBluetooth::PhosphorServiceBluetooth
            PhosphorServiceBrightness::PhosphorServiceBrightness
            PhosphorServiceNotifications::PhosphorServiceNotifications
            PhosphorServicePolkit::PhosphorServicePolkit
            PhosphorServiceSession::PhosphorServiceSession
            # Not for a QML module: PanelWindow, SystemClock and SystemUsage
            # are C++ types this library registers into Phosphor.Shell.
            PhosphorShell::PhosphorShell
    )
    add_test(NAME test_shell_qml_compiles COMMAND test_shell_qml_compiles)
endif()

# LayerPopoutTransport, the shell's real popout transport,
# driven headless through phosphor-layer's mock transport + screen provider.
# Gated on the popout QML module because building PopoutHost in-test needs
# the module and its plugin registrar (the same reason test_popout_qml_enums
# links them); Phosphor.Theme comes along for the Motion tokens PopoutHost
# animates with.
if(TARGET PhosphorPopout::PhosphorPopoutQml AND TARGET PhosphorLayer::PhosphorLayer)
    add_executable(test_layer_popout_transport
        test_layer_popout_transport.cpp
        ${LAMBENT_SOURCE_DIR}/src/LayerPopoutTransport.h
        ${LAMBENT_SOURCE_DIR}/src/layerpopouttransport.cpp
    )
    target_include_directories(test_layer_popout_transport
        PRIVATE
            ${LAMBENT_SOURCE_DIR}/src
            # The reusable phosphor-layer test mocks (mocks/mocktransport.h,
            # mocks/mockscreenprovider.h).
            ${phosphor-libs_SOURCE_DIR}/libs/phosphor-layer/tests
    )
    target_link_libraries(test_layer_popout_transport
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorLayer::PhosphorLayer
            PhosphorPopout::PhosphorPopout
            PhosphorPopout::PhosphorPopoutQml
            PhosphorPopoutQmlplugin
            PhosphorTheme::PhosphorThemeQml
            PhosphorThemeQmlplugin
            # PopoutHost imports Phosphor.Widgets for the DecorationSlot it
            # wraps its content frame in. Without the module the host does
            # not load and every open in this file is refused.
            PhosphorShellWidgets::PhosphorShellWidgetsQml
            PhosphorShellWidgetsQmlplugin
    )
    add_test(NAME test_layer_popout_transport COMMAND test_layer_popout_transport)
endif()

# The hold of the reloads while the session is locked, with the real engine on
# phosphor-layer's mock transport.
if(TARGET PhosphorShell::PhosphorShellQml AND TARGET PhosphorLayer::PhosphorLayer)
    add_executable(test_reload_hold
        test_reload_hold.cpp
        ${LAMBENT_SOURCE_DIR}/src/ipc/ShellScene.h
        ${LAMBENT_SOURCE_DIR}/src/ipc/shellscene.cpp
    )
    target_include_directories(test_reload_hold
        PRIVATE
            ${LAMBENT_SOURCE_DIR}/src
            ${phosphor-libs_SOURCE_DIR}/libs/phosphor-layer/tests
    )
    target_link_libraries(test_reload_hold
        PRIVATE
            Qt6::Test
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorLayer::PhosphorLayer
            PhosphorPaths::PhosphorPaths
            PhosphorServiceSni::PhosphorServiceSni
            PhosphorShell::PhosphorShell
            PhosphorShell::PhosphorShellQml
            PhosphorShellQmlplugin
            PhosphorWayland::PhosphorWayland
    )
    add_test(NAME test_reload_hold COMMAND test_reload_hold)
endif()

# SystemUsage's /proc arithmetic. Gated on the shell tier because it links
# the PhosphorShell library, which only exists when that tier is built.
if(TARGET PhosphorShell::PhosphorShell)
    add_executable(test_system_usage test_system_usage.cpp)
    target_link_libraries(test_system_usage
        PRIVATE
            Qt6::Test
            Qt6::Core
            PhosphorShell::PhosphorShell
    )
    add_test(NAME test_system_usage COMMAND test_system_usage)
endif()

# RoutingPopoutTransport: one IPopoutTransport in front of the layer and
# bar-socket transports, routed by popout id. Pure C++ over two in-test
# fakes, so it needs only the popout contract library — no layer stack, no
# QML engine, no Wayland.
if(TARGET PhosphorPopout::PhosphorPopout)
    add_executable(test_routing_popout_transport
        test_routing_popout_transport.cpp
        ${LAMBENT_SOURCE_DIR}/src/RoutingPopoutTransport.h
        ${LAMBENT_SOURCE_DIR}/src/routingpopouttransport.cpp
    )
    target_include_directories(test_routing_popout_transport PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_routing_popout_transport
        PRIVATE
            Qt6::Test
            Qt6::Core
            PhosphorPopout::PhosphorPopout
    )
    add_test(NAME test_routing_popout_transport COMMAND test_routing_popout_transport)
endif()

# The shell process's tile factory and control-center controller live in the
# shell executable, so the suites below cannot link a library for them. Each
# is built once here as an OBJECT library and linked by every suite that
# needs it: the same objects go into each test, compiled once instead of once
# per test. Objects are added only to a target that names the OBJECT library
# itself, so a suite needing both names both. The headers are listed so
# AUTOMOC scans their Q_OBJECT classes.
if(TARGET PhosphorRegistry::PhosphorRegistry)
    add_library(phosphorshell_test_tile_factory OBJECT
        ${LAMBENT_SOURCE_DIR}/src/QmlComponentTileFactory.h
        ${LAMBENT_SOURCE_DIR}/src/qmlcomponenttilefactory.cpp
    )
    target_include_directories(phosphorshell_test_tile_factory PUBLIC ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(phosphorshell_test_tile_factory
        PUBLIC Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick PhosphorRegistry::PhosphorRegistry)
endif()
if(TARGET PhosphorRegistry::PhosphorRegistry)
    add_library(phosphorshell_test_control_center OBJECT
        ${LAMBENT_SOURCE_DIR}/src/ControlCenterController.h
        ${LAMBENT_SOURCE_DIR}/src/controlcentercontroller.cpp
    )
    target_include_directories(phosphorshell_test_control_center PUBLIC ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(phosphorshell_test_control_center
        PUBLIC
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorRegistry::PhosphorRegistry
    )
endif()

# ControlCenterController: the shell's tile registry owner and the
# target-screen resolver behind the bar socket. Needs a QGuiApplication
# (a real QScreen to resolve) and the QML engine's ownership API, hence
# Gui + Qml; runs offscreen. Links the registry (the controller owns a
# Registry<IControlCenterTileFactory>).
if(TARGET PhosphorRegistry::PhosphorRegistry)
    add_executable(test_control_center_controller
        test_control_center_controller.cpp
    )
    target_link_libraries(test_control_center_controller
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorRegistry::PhosphorRegistry
            phosphorshell_test_control_center
            phosphorshell_test_tile_factory
    )
    add_test(NAME test_control_center_controller COMMAND test_control_center_controller)

    # The tile factory on its own. Pure engine-testable logic that had no
    # test, including the JavaScriptOwnership hand-off the control-center
    # surface depends on to destroy the tiles it built.
    add_executable(test_qml_component_tile_factory
        test_qml_component_tile_factory.cpp
    )
    target_link_libraries(test_qml_component_tile_factory
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorRegistry::PhosphorRegistry
            phosphorshell_test_tile_factory
    )
    add_test(NAME test_qml_component_tile_factory COMMAND test_qml_component_tile_factory)
endif()

# SocketPopoutTransport, the bar-pocket popout transport.
# Needs the popout library for IPopoutTransport, and the control-center
# controller because the transport is the sole writer of its openScreen.
if(TARGET PhosphorPopout::PhosphorPopout AND TARGET PhosphorRegistry::PhosphorRegistry)
    add_executable(test_socket_popout_transport
        test_socket_popout_transport.cpp
        ${LAMBENT_SOURCE_DIR}/src/SocketPopoutTransport.h
        ${LAMBENT_SOURCE_DIR}/src/socketpopouttransport.cpp
    )
    target_include_directories(test_socket_popout_transport PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_socket_popout_transport
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            PhosphorPopout::PhosphorPopout
            PhosphorRegistry::PhosphorRegistry
            phosphorshell_test_control_center
            phosphorshell_test_tile_factory
    )
    add_test(NAME test_socket_popout_transport COMMAND test_socket_popout_transport)
endif()

# Optional live Phosphor compositor IPC bridge (`PHOSPHOR_SOCKET` -> workspaces.liveSnapshot
# and typed workspaces/windows events).
add_executable(test_phosphor_live_controller
    test_phosphor_live_controller.cpp
    FakePlacementModesHost.h
    ${LAMBENT_SOURCE_DIR}/src/PhosphorLiveController.h
    ${LAMBENT_SOURCE_DIR}/src/phosphorlivecontroller.cpp
)
target_include_directories(test_phosphor_live_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_phosphor_live_controller
    PRIVATE
        Qt6::Test
        Qt6::Core
        PhosphorIdentity::PhosphorIdentity
        PhosphorIpc::PhosphorIpc
        PhosphorShell::PhosphorShell
)
add_test(NAME test_phosphor_live_controller COMMAND test_phosphor_live_controller)

# scripts/nested-shell/run-nested.sh and shell.sh: the nested session bus, every
# service that it starts, and the shell get the private environment of the
# session, never the user's home, runtime directory, display or terminal. It
# runs the harness with a stand-in compositor, so it needs no GPU and no real
# compositor.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_nested_shell_environment
             COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/scripts/nested-shell/test_run_nested.py)
endif()

if(TARGET PhosphorShellLauncher::PhosphorShellLauncher AND TARGET PhosphorServiceClipboard::PhosphorServiceClipboard)
    add_executable(test_launcher_controller
        test_launcher_controller.cpp
        ${LAMBENT_SOURCE_DIR}/src/LauncherController.h
        ${LAMBENT_SOURCE_DIR}/src/AppStarter.h
        ${LAMBENT_SOURCE_DIR}/src/appstarter.cpp
        ${LAMBENT_SOURCE_DIR}/src/launchercontroller.cpp
        ${LAMBENT_SOURCE_DIR}/src/PhosphorLiveController.h
        ${LAMBENT_SOURCE_DIR}/src/phosphorlivecontroller.cpp
    )
    target_include_directories(test_launcher_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_launcher_controller
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            PhosphorIdentity::PhosphorIdentity
            PhosphorIpc::PhosphorIpc
            PhosphorPaths::PhosphorPaths
            PhosphorRegistry::PhosphorRegistry
            PhosphorServiceClipboard::PhosphorServiceClipboard
            PhosphorShell::PhosphorShell
            PhosphorShellLauncher::PhosphorShellLauncher
            PhosphorTheme::PhosphorTheme
    )
    add_test(NAME test_launcher_controller COMMAND test_launcher_controller)

    # The start of an app waits for its activation token, and not for ever.
    add_executable(test_app_starter
        test_app_starter.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppStarter.h
        ${LAMBENT_SOURCE_DIR}/src/appstarter.cpp
    )
    target_include_directories(test_app_starter PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_app_starter
        PRIVATE
            Qt6::Test
            Qt6::Core
            PhosphorShellLauncher::PhosphorShellLauncher
    )
    add_test(NAME test_app_starter COMMAND test_app_starter)

    # The pages of Facet that the desktop opens, with the arguments of each start.
    add_executable(test_settings_pages
        test_settings_pages.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppStarter.h
        ${LAMBENT_SOURCE_DIR}/src/appstarter.cpp
        ${LAMBENT_SOURCE_DIR}/src/SettingsPages.h
        ${LAMBENT_SOURCE_DIR}/src/settingspages.cpp
    )
    target_include_directories(test_settings_pages PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_settings_pages
        PRIVATE
            Qt6::Test
            Qt6::Core
            PhosphorShellLauncher::PhosphorShellLauncher
    )
    add_test(NAME test_settings_pages COMMAND test_settings_pages)
endif()

# The addresses of the bar, the dock and the panels, each with its default app.
if(TARGET PhosphorShellLauncher::PhosphorShellLauncher AND TARGET PhosphorServiceFiles::PhosphorServiceFiles)
    add_executable(test_address_opener
        test_address_opener.cpp
        ${LAMBENT_SOURCE_DIR}/src/AddressOpener.h
        ${LAMBENT_SOURCE_DIR}/src/addressopener.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppStarter.h
        ${LAMBENT_SOURCE_DIR}/src/appstarter.cpp
    )
    target_include_directories(test_address_opener PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_address_opener
        PRIVATE
            Qt6::Test
            Qt6::Core
            PhosphorServiceFiles::PhosphorServiceFiles
            PhosphorShellLauncher::PhosphorShellLauncher
    )
    add_test(NAME test_address_opener COMMAND test_address_opener)
endif()

# The desktop icons without a scene: the files and the trash, the grids, the places after a rename, and an open.
if(TARGET PhosphorShellDesktop::PhosphorShellDesktopQml AND TARGET PhosphorServiceFiles::PhosphorServiceFiles
    AND TARGET PhosphorShellPicker::PhosphorShellPickerQml)
    add_executable(test_desktop_parts
        test_desktop_parts.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppStarter.h
        ${LAMBENT_SOURCE_DIR}/src/appstarter.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopAppChoice.h
        ${LAMBENT_SOURCE_DIR}/src/desktopappchoice.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopApprovals.h
        ${LAMBENT_SOURCE_DIR}/src/desktopapprovals.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopClipboard.h
        ${LAMBENT_SOURCE_DIR}/src/desktopclipboard.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopDialogs.h
        ${LAMBENT_SOURCE_DIR}/src/desktopdialogs.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopDrops.h
        ${LAMBENT_SOURCE_DIR}/src/desktopdrops.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopEntryApps.h
        ${LAMBENT_SOURCE_DIR}/src/desktopentryapps.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopItems.h
        ${LAMBENT_SOURCE_DIR}/src/desktopitems.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopMonitors.h
        ${LAMBENT_SOURCE_DIR}/src/desktopmonitors.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopNewFiles.h
        ${LAMBENT_SOURCE_DIR}/src/desktopnewfiles.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopLauncherApps.h
        ${LAMBENT_SOURCE_DIR}/src/desktoplauncherapps.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopNewLinks.h
        ${LAMBENT_SOURCE_DIR}/src/desktopnewlinks.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopOpener.h
        ${LAMBENT_SOURCE_DIR}/src/desktopopener.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopParts.h
        ${LAMBENT_SOURCE_DIR}/src/desktopparts.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopSettings.h
        ${LAMBENT_SOURCE_DIR}/src/desktopsettings.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopTasks.h
        ${LAMBENT_SOURCE_DIR}/src/desktoptasks.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopProperties.h
        ${LAMBENT_SOURCE_DIR}/src/desktopproperties.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopTrash.h
        ${LAMBENT_SOURCE_DIR}/src/desktoptrash.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopWallpaper.h
        ${LAMBENT_SOURCE_DIR}/src/desktopwallpaper.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileTaskValues.h
        ${LAMBENT_SOURCE_DIR}/src/filetaskvalues.cpp
    )
    target_include_directories(test_desktop_parts PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_desktop_parts
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::DBus
            Qt6::Gui
            Qt6::Qml
            lambent_settings
            PhosphorPaths::PhosphorPaths
            PhosphorServiceClipboard::PhosphorServiceClipboard
            PhosphorServiceFiles::PhosphorServiceFiles
            PhosphorShellDesktop::PhosphorShellDesktopQml
            PhosphorShellLauncher::PhosphorShellLauncher
            PhosphorShellPicker::PhosphorShellPickerQml
    )
    add_test(NAME test_desktop_parts COMMAND test_desktop_parts)
    set_tests_properties(test_desktop_parts PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent")
endif()

# The same parts with the QML of the desktop: the cards above the windows, and the layer of a monitor.
if(TARGET PhosphorShellDesktop::PhosphorShellDesktopQml AND TARGET PhosphorServiceFiles::PhosphorServiceFiles
    AND TARGET PhosphorShellPicker::PhosphorShellPickerQml)
    add_executable(test_desktop_scene
        test_desktop_scene.cpp
        ${LAMBENT_SOURCE_DIR}/src/AppStarter.h
        ${LAMBENT_SOURCE_DIR}/src/appstarter.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopAppChoice.h
        ${LAMBENT_SOURCE_DIR}/src/desktopappchoice.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopApprovals.h
        ${LAMBENT_SOURCE_DIR}/src/desktopapprovals.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopClipboard.h
        ${LAMBENT_SOURCE_DIR}/src/desktopclipboard.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopDialogs.h
        ${LAMBENT_SOURCE_DIR}/src/desktopdialogs.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopDrops.h
        ${LAMBENT_SOURCE_DIR}/src/desktopdrops.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopEntryApps.h
        ${LAMBENT_SOURCE_DIR}/src/desktopentryapps.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopItems.h
        ${LAMBENT_SOURCE_DIR}/src/desktopitems.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopMonitors.h
        ${LAMBENT_SOURCE_DIR}/src/desktopmonitors.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopNewFiles.h
        ${LAMBENT_SOURCE_DIR}/src/desktopnewfiles.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopLauncherApps.h
        ${LAMBENT_SOURCE_DIR}/src/desktoplauncherapps.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopNewLinks.h
        ${LAMBENT_SOURCE_DIR}/src/desktopnewlinks.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopOpener.h
        ${LAMBENT_SOURCE_DIR}/src/desktopopener.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopParts.h
        ${LAMBENT_SOURCE_DIR}/src/desktopparts.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopSettings.h
        ${LAMBENT_SOURCE_DIR}/src/desktopsettings.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopTasks.h
        ${LAMBENT_SOURCE_DIR}/src/desktoptasks.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopProperties.h
        ${LAMBENT_SOURCE_DIR}/src/desktopproperties.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopTrash.h
        ${LAMBENT_SOURCE_DIR}/src/desktoptrash.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopWallpaper.h
        ${LAMBENT_SOURCE_DIR}/src/desktopwallpaper.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileTaskValues.h
        ${LAMBENT_SOURCE_DIR}/src/filetaskvalues.cpp
        ${LAMBENT_SOURCE_DIR}/src/SettingsPages.h
        ${LAMBENT_SOURCE_DIR}/src/settingspages.cpp
    )
    target_include_directories(test_desktop_scene PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_desktop_scene
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            Qt6::Quick
            lambent_settings
            lambent_shell
            lambent_shellplugin
            PhosphorDesign::PhosphorDesignQml
            PhosphorDesignQmlplugin
            PhosphorLayer::PhosphorLayer
            PhosphorPaths::PhosphorPaths
            PhosphorServiceClipboard::PhosphorServiceClipboard
            PhosphorServiceFiles::PhosphorServiceFiles
            PhosphorShell::PhosphorShell
            PhosphorShell::PhosphorShellQml
            PhosphorShellQmlplugin
            PhosphorShellDesktop::PhosphorShellDesktopQml
            PhosphorShellDesktopQmlplugin
            PhosphorShellLauncher::PhosphorShellLauncher
            PhosphorTheme::PhosphorTheme
            PhosphorTheme::PhosphorThemeQml
            PhosphorThemeQmlplugin
            PhosphorShellPicker::PhosphorShellPickerQml
    )
    add_test(NAME test_desktop_scene COMMAND test_desktop_scene)
endif()

# What the card of the copies and moves gets: the values of each result, and the tasks of real actions.
if(TARGET PhosphorServiceFiles::PhosphorServiceFiles
    AND TARGET PhosphorShellPicker::PhosphorShellPickerQml)
    add_executable(test_desktop_tasks
        test_desktop_tasks.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopItems.h
        ${LAMBENT_SOURCE_DIR}/src/desktopitems.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopSettings.h
        ${LAMBENT_SOURCE_DIR}/src/desktopsettings.cpp
        ${LAMBENT_SOURCE_DIR}/src/DesktopTasks.h
        ${LAMBENT_SOURCE_DIR}/src/desktoptasks.cpp
        ${LAMBENT_SOURCE_DIR}/src/FileTaskValues.h
        ${LAMBENT_SOURCE_DIR}/src/filetaskvalues.cpp
    )
    target_include_directories(test_desktop_tasks PRIVATE ${LAMBENT_SOURCE_DIR}/src)
    target_link_libraries(test_desktop_tasks
        PRIVATE
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Qml
            lambent_settings
            PhosphorPaths::PhosphorPaths
            PhosphorServiceFiles::PhosphorServiceFiles
            PhosphorShellDesktop::PhosphorShellDesktopQml
            PhosphorShellPicker::PhosphorShellPickerQml
    )
    add_test(NAME test_desktop_tasks COMMAND test_desktop_tasks)
    set_tests_properties(test_desktop_tasks PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# The blur of the compositor behind a surface.
add_executable(test_shell_effects
    test_shell_effects.cpp
    ${LAMBENT_SOURCE_DIR}/src/ShellEffects.h
    ${LAMBENT_SOURCE_DIR}/src/shelleffects.cpp
)
target_include_directories(test_shell_effects PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_shell_effects
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        PhosphorWayland::PhosphorWayland
)
add_test(NAME test_shell_effects COMMAND test_shell_effects)

# The settings files that the user can edit by hand.
add_executable(test_config_file
    test_config_file.cpp
)
target_include_directories(test_config_file PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_config_file PRIVATE Qt6::Test Qt6::Core lambent_settings)
add_test(NAME test_config_file COMMAND test_config_file)

# The tables of the settings files. It links nothing of the shell.
add_executable(test_settings_tables test_settings_tables.cpp)
target_link_libraries(test_settings_tables PRIVATE Qt6::Test lambent_settings)
add_test(NAME test_settings_tables COMMAND test_settings_tables)

# Idle ladder and zwlr_output_power_manager_v1 DPMS controller.
add_executable(test_idle_controller
    test_idle_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleController.h
    ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
)
target_include_directories(test_idle_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_idle_controller
    PRIVATE
        Qt6::Test
        Qt6::Core
        lambent_settings
        PhosphorPaths::PhosphorPaths
        PhosphorServiceIdle::PhosphorServiceIdle
        PhosphorWayland::PhosphorWayland
)
add_test(NAME test_idle_controller COMMAND test_idle_controller)

# AC/battery profile switching, idle auto-suspend, InhibitPortal suppression, and critical-battery policy.
add_executable(test_power_policy
    test_power_policy.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleController.h
    ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
    ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
    ${LAMBENT_SOURCE_DIR}/src/InhibitPortal.h
    ${LAMBENT_SOURCE_DIR}/src/inhibitportal.cpp
    ${LAMBENT_SOURCE_DIR}/src/NotificationController.h
    ${LAMBENT_SOURCE_DIR}/src/notificationcontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/TimedSwitch.h
    ${LAMBENT_SOURCE_DIR}/src/timedswitch.cpp
    ${LAMBENT_SOURCE_DIR}/src/PowerPolicyController.h
    ${LAMBENT_SOURCE_DIR}/src/powerpolicycontroller.cpp
)
target_include_directories(test_power_policy PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_power_policy
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::DBus
        Qt6::Gui
        lambent_settings
        PhosphorPaths::PhosphorPaths
        PhosphorServiceBrightness::PhosphorServiceBrightness
        PhosphorServiceIconTheme::PhosphorServiceIconTheme
        PhosphorServiceIdle::PhosphorServiceIdle
        PhosphorServiceNotifications::PhosphorServiceNotifications
        PhosphorServiceUPower::PhosphorServiceUPower
        PhosphorWayland::PhosphorWayland
)
target_compile_definitions(test_power_policy PRIVATE
    LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
add_test(NAME test_power_policy COMMAND test_power_policy)

# Polkit PID/ancestry window and output targeting.
add_executable(test_polkit_output_targeting
    test_polkit_output_targeting.cpp
    ${LAMBENT_SOURCE_DIR}/src/PolkitController.h
    ${LAMBENT_SOURCE_DIR}/src/polkitcontroller.cpp
)
target_include_directories(test_polkit_output_targeting PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_polkit_output_targeting
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::DBus
        Qt6::Gui
        Qt6::Qml
        PhosphorLayer::PhosphorLayer
        PhosphorServicePolkit::PhosphorServicePolkit
        PhosphorWayland::PhosphorWayland
)
add_test(NAME test_polkit_output_targeting COMMAND test_polkit_output_targeting)

# The registration of the polkit agent, with a fake polkitd on a private bus.
add_executable(test_polkit_registration
    test_polkit_registration.cpp
    ${LAMBENT_SOURCE_DIR}/src/PolkitController.h
    ${LAMBENT_SOURCE_DIR}/src/polkitcontroller.cpp
)
target_include_directories(test_polkit_registration PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_polkit_registration
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::DBus
        Qt6::Gui
        Qt6::Qml
        PhosphorLayer::PhosphorLayer
        PhosphorServicePolkit::PhosphorServicePolkit
        PhosphorWayland::PhosphorWayland
)
target_compile_definitions(test_polkit_registration PRIVATE
    LAMBENT_DBUS_DAEMON="${LAMBENT_DBUS_DAEMON}" LAMBENT_TEST_BUS_CONFIG="${LAMBENT_TEST_BUS_CONFIG}")
add_test(NAME test_polkit_registration COMMAND test_polkit_registration)

# The focused monitor: the provider of the screens, and the lists that tell it.
add_executable(test_focused_screen
    test_focused_screen.cpp
    ${LAMBENT_SOURCE_DIR}/src/BarController.h
    ${LAMBENT_SOURCE_DIR}/src/FocusedScreenProvider.h
    ${LAMBENT_SOURCE_DIR}/src/QmlComponentBarWidgetFactory.h
    ${LAMBENT_SOURCE_DIR}/src/barcontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/focusedscreenprovider.cpp
    ${LAMBENT_SOURCE_DIR}/src/qmlcomponentbarwidgetfactory.cpp
)
target_include_directories(test_focused_screen PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_focused_screen
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        PhosphorLayer::PhosphorLayer
        PhosphorRegistry::PhosphorRegistry
        PhosphorWayland::PhosphorWayland
        phosphorshell_test_control_center
        phosphorshell_test_tile_factory
)
add_test(NAME test_focused_screen COMMAND test_focused_screen)

# SessionLockCoordinator.qml graceful session.quit logout and PrepareForSleep coordination.
add_executable(test_session_lock_coordinator
    test_session_lock_coordinator.cpp
    ${LAMBENT_SOURCE_DIR}/src/PhosphorLiveController.h
    ${LAMBENT_SOURCE_DIR}/src/phosphorlivecontroller.cpp
)
target_include_directories(test_session_lock_coordinator PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_session_lock_coordinator
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Qml
        Qt6::Quick
        PhosphorIdentity::PhosphorIdentity
        PhosphorIpc::PhosphorIpc
        PhosphorServiceLock::PhosphorServiceLock
        PhosphorServiceSession::PhosphorServiceSession
        PhosphorShell::PhosphorShell
        lambent_shellplugin
        # What SessionLockScreens.qml imports.
        PhosphorDesign::PhosphorDesignQml
        PhosphorDesignQmlplugin
        PhosphorServiceMpris::PhosphorServiceMpris
        PhosphorServiceUPower::PhosphorServiceUPower
        PhosphorShell::PhosphorShellQml
        PhosphorShellQmlplugin
        PhosphorShellLock::PhosphorShellLockQml
        PhosphorShellLockQmlplugin
        PhosphorShellWidgets::PhosphorShellWidgetsQml
        PhosphorShellWidgetsQmlplugin
        PhosphorTheme::PhosphorThemeQml
        PhosphorThemeQmlplugin
)
add_test(NAME test_session_lock_coordinator COMMAND test_session_lock_coordinator)

# SessionHoldMessage.qml: the message of the power menu follows SessionEnd, and each way to close it is an answer.
add_executable(test_session_hold_message test_session_hold_message.cpp)
target_link_libraries(test_session_hold_message
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Qml
        Qt6::Quick
        lambent_shellplugin
        PhosphorPopout::PhosphorPopout
        PhosphorPopout::PhosphorPopoutQml
        PhosphorPopoutQmlplugin
        PhosphorShellPower::PhosphorShellPowerQml
        PhosphorShellPowerQmlplugin
        PhosphorShellWidgets::PhosphorShellWidgetsQml
        PhosphorShellWidgetsQmlplugin
        PhosphorDesign::PhosphorDesignQml
        PhosphorDesignQmlplugin
        PhosphorTheme::PhosphorThemeQml
        PhosphorThemeQmlplugin
)
add_test(NAME test_session_hold_message COMMAND test_session_hold_message)

# Logout, restart and shutdown: the apps of the Inhibit portal, the programs that block them in a fake logind, and the
# message of the power menu.
add_executable(test_session_end
    test_session_end.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleController.h
    ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
    ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
    ${LAMBENT_SOURCE_DIR}/src/InhibitPortal.h
    ${LAMBENT_SOURCE_DIR}/src/inhibitportal.cpp
    ${LAMBENT_SOURCE_DIR}/src/LockScreenEnd.h
    ${LAMBENT_SOURCE_DIR}/src/lockscreenend.cpp
    ${LAMBENT_SOURCE_DIR}/src/SessionEnd.h
    ${LAMBENT_SOURCE_DIR}/src/sessionend.cpp
    ${LAMBENT_SOURCE_DIR}/src/SessionPower.h
    ${LAMBENT_SOURCE_DIR}/src/sessionpower.cpp
)
target_include_directories(test_session_end PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_session_end
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::DBus
        lambent_settings
        PhosphorIpc::PhosphorIpc
        PhosphorPaths::PhosphorPaths
        PhosphorServiceIdle::PhosphorServiceIdle
        PhosphorWayland::PhosphorWayland
)
add_test(NAME test_session_end COMMAND test_session_end)

# System bell controller (xdg_system_bell_v1 forwarded over Phosphor IPC `session.systemBell`)
# and SystemBellSurface.qml cue wiring.
add_executable(test_system_bell
    test_system_bell.cpp
    ${LAMBENT_SOURCE_DIR}/src/PhosphorLiveController.h
    ${LAMBENT_SOURCE_DIR}/src/phosphorlivecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/SystemBellController.h
    ${LAMBENT_SOURCE_DIR}/src/systembellcontroller.cpp
)
target_include_directories(test_system_bell PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_system_bell
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        PhosphorDesign::PhosphorDesignQml
        PhosphorDesignQmlplugin
        PhosphorIdentity::PhosphorIdentity
        PhosphorIpc::PhosphorIpc
        PhosphorLayer::PhosphorLayer
        lambent_settings
        PhosphorPaths::PhosphorPaths
        PhosphorShell::PhosphorShell
        PhosphorShell::PhosphorShellQml
        PhosphorShellQmlplugin
        PhosphorTheme::PhosphorTheme
        PhosphorTheme::PhosphorThemeQml
        PhosphorThemeQmlplugin
        lambent_shell
        lambent_shellplugin
)
add_test(NAME test_system_bell COMMAND test_system_bell)

# The settings of the desktop icons and their file.
add_executable(test_desktop_settings
    test_desktop_settings.cpp
    ${LAMBENT_SOURCE_DIR}/src/DesktopSettings.h
    ${LAMBENT_SOURCE_DIR}/src/desktopsettings.cpp
)
target_include_directories(test_desktop_settings PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_desktop_settings PRIVATE Qt6::Test Qt6::Core lambent_settings PhosphorPaths::PhosphorPaths)
add_test(NAME test_desktop_settings COMMAND test_desktop_settings)

# Release notes data validation and WhatsNewController state lifecycle.
add_executable(test_whatsnew_controller
    test_whatsnew_controller.cpp
    ${LAMBENT_SOURCE_DIR}/src/WhatsNewController.h
    ${LAMBENT_SOURCE_DIR}/src/whatsnewcontroller.cpp
)
qt_add_resources(test_whatsnew_controller "lambent_whatsnew_test"
    PREFIX "/"
    BASE "${LAMBENT_SOURCE_DIR}/data"
    FILES "${LAMBENT_SOURCE_DIR}/data/whatsnew.json"
)
target_include_directories(test_whatsnew_controller PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_compile_definitions(test_whatsnew_controller PRIVATE
    LAMBENT_WHATSNEW_FILE="${LAMBENT_SOURCE_DIR}/data/whatsnew.json"
)
target_link_libraries(test_whatsnew_controller
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        PhosphorFsLoader::PhosphorFsLoader
        PhosphorPaths::PhosphorPaths
)
add_test(NAME test_whatsnew_controller COMMAND test_whatsnew_controller)

# Offscreen QML tests for WhatsNewPanel (340x420, filterVisible: false, failed state,
# Escape dismiss, issue links, and shell.qml IPC/startup-toast wiring).
add_executable(test_whatsnew_panel
    test_whatsnew_panel.cpp
    ${LAMBENT_SOURCE_DIR}/src/WhatsNewController.h
    ${LAMBENT_SOURCE_DIR}/src/whatsnewcontroller.cpp
)
target_include_directories(test_whatsnew_panel PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_whatsnew_panel
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        PhosphorDesign::PhosphorDesignQml
        PhosphorDesignQmlplugin
        PhosphorFsLoader::PhosphorFsLoader
        PhosphorIpc::PhosphorIpc
        PhosphorIpc::PhosphorIpcQml
        PhosphorIpcQmlplugin
        PhosphorPaths::PhosphorPaths
        PhosphorShellWidgets::PhosphorShellWidgetsQml
        PhosphorShellWidgetsQmlplugin
        PhosphorTheme::PhosphorTheme
        PhosphorTheme::PhosphorThemeQml
        PhosphorThemeQmlplugin
        lambent_shell
        lambent_shellplugin
)
add_test(NAME test_whatsnew_panel COMMAND test_whatsnew_panel)

# The targets of `lambentctl` (src/ipc/) over a socket, with the controllers of
# the shell and a stand-in for the QML scene.
add_executable(test_shell_ipc
    test_shell_ipc.cpp
    FakeQuickSettings.h
    FakeRadios.h
    FakeServices.h
    FakeSession.h
    ${LAMBENT_SOURCE_DIR}/src/StatusIconsController.h
    ${LAMBENT_SOURCE_DIR}/src/StatusIconsSource.h
    ${LAMBENT_SOURCE_DIR}/src/statusiconscontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/IdleController.h
    ${LAMBENT_SOURCE_DIR}/src/IdleHolds.h
    ${LAMBENT_SOURCE_DIR}/src/idleholds.cpp
    ${LAMBENT_SOURCE_DIR}/src/KeepAwakeController.h
    ${LAMBENT_SOURCE_DIR}/src/keepawakecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/InhibitPortal.h
    ${LAMBENT_SOURCE_DIR}/src/PowerPolicyController.h
    ${LAMBENT_SOURCE_DIR}/src/QuickSettingsController.h
    ${LAMBENT_SOURCE_DIR}/src/idlecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/inhibitportal.cpp
    ${LAMBENT_SOURCE_DIR}/src/powerpolicycontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/quicksettingscontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/AirplaneController.h
    ${LAMBENT_SOURCE_DIR}/src/airplanecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/BluetoothIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/bluetoothipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/NetworkIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/networkipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/PowerIpcTargets.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/poweripctargets.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/RadiosIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/radiosipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/StatusIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/statusipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/SettingsFiles.h
    ${LAMBENT_SOURCE_DIR}/src/SystemBellController.h
    ${LAMBENT_SOURCE_DIR}/src/systembellcontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/PortalDesktopHost.h
    ${LAMBENT_SOURCE_DIR}/src/portaldesktophost.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/ConfigIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/configipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/ShellControlTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/shellcontroltarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearanceIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/AppearancePublisher.h
    ${LAMBENT_SOURCE_DIR}/src/BarController.h
    ${LAMBENT_SOURCE_DIR}/src/ColorModeController.h
    ${LAMBENT_SOURCE_DIR}/src/FileChooserPortal.h
    ${LAMBENT_SOURCE_DIR}/src/GlobalShortcutsPortal.h
    ${LAMBENT_SOURCE_DIR}/src/LauncherController.h
    ${LAMBENT_SOURCE_DIR}/src/NotificationController.h
    ${LAMBENT_SOURCE_DIR}/src/OsdController.h
    ${LAMBENT_SOURCE_DIR}/src/PhosphorLiveController.h
    ${LAMBENT_SOURCE_DIR}/src/PickerController.h
    ${LAMBENT_SOURCE_DIR}/src/QmlComponentBarWidgetFactory.h
    ${LAMBENT_SOURCE_DIR}/src/TimedSwitch.h
    ${LAMBENT_SOURCE_DIR}/src/appearanceipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/appearancepublisher.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppearanceTemplateFanout.h
    ${LAMBENT_SOURCE_DIR}/src/appearancetemplatefanout.cpp
    ${LAMBENT_SOURCE_DIR}/src/appearancesnapshot.cpp
    ${LAMBENT_SOURCE_DIR}/src/barcontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/colormodecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/DesktopSettings.h
    ${LAMBENT_SOURCE_DIR}/src/desktopsettings.cpp
    ${LAMBENT_SOURCE_DIR}/src/filechooserportal.cpp
    ${LAMBENT_SOURCE_DIR}/src/globalshortcutsportal.cpp
    ${LAMBENT_SOURCE_DIR}/src/AppStarter.h
    ${LAMBENT_SOURCE_DIR}/src/appstarter.cpp
    ${LAMBENT_SOURCE_DIR}/src/launchercontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/notificationcontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/osdcontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/phosphorlivecontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/pickercontroller.cpp
    ${LAMBENT_SOURCE_DIR}/src/qmlcomponentbarwidgetfactory.cpp
    ${LAMBENT_SOURCE_DIR}/src/timedswitch.cpp
    ${LAMBENT_SOURCE_DIR}/src/AudioControl.h
    ${LAMBENT_SOURCE_DIR}/src/audiocontrol.cpp
    ${LAMBENT_SOURCE_DIR}/src/PendingValue.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/AudioIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/BrightnessIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/MediaIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/brightnessipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/mediaipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/audioipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/AppearanceControlTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/DockIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/NotificationsIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/notificationsipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/PanelIpcTargets.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/PortalIpcTargets.h
    ${LAMBENT_SOURCE_DIR}/src/phosphoridle.cpp
    ${LAMBENT_SOURCE_DIR}/src/SessionEnd.h
    ${LAMBENT_SOURCE_DIR}/src/sessionend.cpp
    ${LAMBENT_SOURCE_DIR}/src/SessionPower.h
    ${LAMBENT_SOURCE_DIR}/src/sessionpower.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/IdleIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/idleipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/SessionIpcTargets.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/ShellIpc.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/ShellIpcTarget.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/ShellScene.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/SurfaceIpcTargets.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/appearancecontroltarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/dockipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/panelipctargets.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/portalipctargets.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/sessionipctargets.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/shellipc.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/shellipctarget.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/shellscene.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/surfaceipctargets.cpp
    ${LAMBENT_SOURCE_DIR}/src/ipc/TrayIpcTargets.h
    ${LAMBENT_SOURCE_DIR}/src/ipc/trayipctargets.cpp
)
target_include_directories(test_shell_ipc PRIVATE ${LAMBENT_SOURCE_DIR}/src)
target_link_libraries(test_shell_ipc
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::DBus
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        lambent_settings
        PhosphorIdentity::PhosphorIdentity
        PhosphorIpc::PhosphorIpc
        PhosphorLayer::PhosphorLayer
        PhosphorPaths::PhosphorPaths
        PhosphorPopout::PhosphorPopout
        PhosphorRegistry::PhosphorRegistry
        PhosphorServiceBluetooth::PhosphorServiceBluetooth
        PhosphorServiceBrightness::PhosphorServiceBrightness
        PhosphorServiceClipboard::PhosphorServiceClipboard
        PhosphorServiceIconTheme::PhosphorServiceIconTheme
        PhosphorServiceIdle::PhosphorServiceIdle
        PhosphorServiceLock::PhosphorServiceLock
        PhosphorServiceMpris::PhosphorServiceMpris
        PhosphorServiceNetwork::PhosphorServiceNetwork
        PhosphorServiceNightLight::PhosphorServiceNightLight
        PhosphorServiceNotifications::PhosphorServiceNotifications
        PhosphorServicePipeWire::PhosphorServicePipeWire
        PhosphorServiceSni::PhosphorServiceSni
        PhosphorServiceUPower::PhosphorServiceUPower
        PhosphorShell::PhosphorShell
        PhosphorShellFilePicker::PhosphorShellFilePicker
        PhosphorShellLauncher::PhosphorShellLauncher
        PhosphorShellNotifications::PhosphorShellNotificationsQml
        PhosphorShellPicker::PhosphorShellPickerQml
        PhosphorTheme::PhosphorTheme
        PhosphorWayland::PhosphorWayland
        PkgConfig::XKBCOMMON
)
target_compile_definitions(test_shell_ipc PRIVATE
    LAMBENT_SCHEMAS_FILE="${PROJECT_SOURCE_DIR}/docs/lambentctl.schemas.json"
    LAMBENTCTL_PROGRAM="$<TARGET_FILE:lambentctl>")
# It runs the program.
add_dependencies(test_shell_ipc lambentctl)
add_test(NAME test_shell_ipc COMMAND test_shell_ipc)

# ═══════════════════════════════════════════════════════════════════════════════
# Headless environment + config isolation
# Apply a shared environment to every test in this directory so new tests added
# above automatically inherit it - a hand-maintained list rotted and left tests
# aborting in CI when the author forgot to append.
#
#   QT_QPA_PLATFORM=offscreen — headless rendering.
#   XDG_{CONFIG,DATA,STATE,CACHE}_HOME — redirect QStandardPaths into a throwaway
#     build-tree directory so tests that exercise config-writing paths
#     (LayoutManager assignments, mode toggles, the Rule store) never
#     mutate the developer's real ~/.config. Without this, running
#     ctest wrote sample-screen rules (e.g. "eDP-1") into the live config.
#
# IMPORTANT: get_property(... PROPERTY TESTS) reads the test list at CMake
# configure time, which means tests added BELOW this line are NOT covered.
# Always add new test targets ABOVE this block — never after it.
# The same holds for the QML runtime fixes below it.
# ═══════════════════════════════════════════════════════════════════════════════
include(${PHOSPHOR_LIBS_CMAKE_DIR}/PhosphorTestIsolation.cmake)

# The shared sweep. It supplies the private-bus TEST_LAUNCHER and a per-target
# XDG sandbox; the bus config declares no service directories, so the installed
# daemon cannot be activated onto the private bus and hold the test's stdout
# pipe open after the test itself has passed.
phosphor_apply_directory_test_isolation()
# The sweep covers only the tests that run a target of this directory.
if(TEST test_nested_shell_environment)
    phosphor_apply_command_test_isolation(test_nested_shell_environment)
    # The test exits with 77 when a tool that it needs is missing.
    set_tests_properties(test_nested_shell_environment PROPERTIES SKIP_RETURN_CODE 77)
endif()

# ═══════════════════════════════════════════════════════════════════════════════
# QML runtime fixes
# Every test executable of this directory gets the QML runtime fixes of
# lambent's main() (PhosphorPaths::applyQmlRuntimeFixes()) from
# qmlruntime_init.cpp, before its main(). Qt 6.8 to 6.12.1 can destroy the JavaScript wrapper of a live object
# during an incremental collection of the QML engine (QTBUG-152364). A test
# then reads a member of a live object as undefined ("Cannot find member
# data") and fails in some runs only. Below Qt 6.12.2 the fixes turn the
# incremental collection off. From Qt 6.12.2 they do nothing.
# ═══════════════════════════════════════════════════════════════════════════════
add_library(lambent_test_qml_runtime OBJECT qmlruntime_init.cpp)
target_link_libraries(lambent_test_qml_runtime PUBLIC PhosphorPaths::PhosphorPaths)
# Its objects go into executables with and without -fPIE.
set_target_properties(lambent_test_qml_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF
                                                      DISABLE_PRECOMPILE_HEADERS ON)
get_property(_lambent_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_lambent_test_target IN LISTS _lambent_test_targets)
    get_target_property(_lambent_test_type ${_lambent_test_target} TYPE)
    if(_lambent_test_type STREQUAL "EXECUTABLE")
        target_link_libraries(${_lambent_test_target} PRIVATE lambent_test_qml_runtime)
    endif()
endforeach()

# ─── ABOVE THIS LINE: ADD NEW TESTS — BELOW THIS LINE: env wiring only ───

# Two outputs for the control-center controller, which the sweep above cannot
# express because it gives every test the same single-screen offscreen QPA.
# screenOf resolves an item's window screen and falls back to the primary, and
# with one output those are the same pointer, so the resolution branch could be
# deleted with the suite still green. Appended AFTER the sweep on purpose: the
# environment list is read last-wins, so this overrides the plain offscreen
# entry rather than fighting it.
if(TARGET test_control_center_controller)
    phosphor_append_test_environment(test_control_center_controller
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")
endif()
# Quick Settings and the shortcut sheet know their monitor by the name.
if(TARGET test_shell_qml_compiles)
    phosphor_append_test_environment(test_shell_qml_compiles
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")
endif()

# Same fixture, different reason. SocketPopoutTransport's PRODUCTION default
# screen-name resolver returns QScreen::name(), and the transport refuses an
# empty name outright. The bare offscreen platform names its screen "", so
# without a configfile that resolver can only ever take the refusal path and
# the shipped code path stays untested. The named outputs let
# theDefaultResolverNamesTheRequestedOutput run it for real. Appended after the
# sweep for the last-wins reason above.
if(TARGET test_socket_popout_transport)
    phosphor_append_test_environment(test_socket_popout_transport
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")
endif()

if(TARGET test_shell_appearance_entry)
    phosphor_append_test_environment(test_shell_appearance_entry
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")
endif()

if(TARGET test_phosphor_live_controller)
    phosphor_append_test_environment(test_phosphor_live_controller "PHOSPHOR_SOCKET=")
endif()

if(TARGET test_launcher_controller)
    phosphor_append_test_environment(test_launcher_controller "PHOSPHOR_SOCKET=")
endif()

if(TARGET test_global_shortcuts_portal)
    phosphor_append_test_environment(test_global_shortcuts_portal "PHOSPHOR_SOCKET=")
endif()

if(TARGET test_polkit_output_targeting)
    phosphor_append_test_environment(test_polkit_output_targeting
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")
endif()

phosphor_append_test_environment(test_focused_screen
    "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")

if(TARGET test_session_lock_coordinator)
    phosphor_append_test_environment(test_session_lock_coordinator
        "PHOSPHOR_SOCKET="
        "DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent")
endif()

if(TARGET test_power_policy)
    phosphor_append_test_environment(test_power_policy
        "XDG_SESSION_ID="
        "DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent")
endif()

if(TARGET test_desktop_scene)
    phosphor_append_test_environment(test_desktop_scene
        "QT_QPA_PLATFORMTHEME="
        "DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent"
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")
endif()

if(TARGET test_system_bell)
    phosphor_append_test_environment(test_system_bell
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json"
        "PHOSPHOR_SOCKET=")
endif()

# Each text of the shell sets a weight of the type scale. The check belongs to
# the source tree of phosphor-components, beside the scale. An installed
# phosphor-components (PHOSPHOR_COMPONENTS_INSTALLED) has no source tree. The
# check reads only source, so the CI build is enough.
if(TARGET PhosphorDesignQml)
    get_target_property(_lambent_design_dir PhosphorDesignQml SOURCE_DIR)
    include("${_lambent_design_dir}/tests/TextWeightTest.cmake")
    phosphor_add_text_weight_test(test_text_weight ${LAMBENT_SOURCE_DIR})
endif()

# The targets need named screens, as PickerController takes a screen by name.
phosphor_append_test_environment(test_shell_ipc
    "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/two-screens.json")

# The installed example shell has every file of its source folder.
add_test(NAME test_shell_install
    COMMAND ${CMAKE_COMMAND}
        -DSHELL_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}/../shell
        -DSHELL_SOURCE_DIR=${LAMBENT_SOURCE_DIR}/shell
        -DSTAGE_DIR=${CMAKE_CURRENT_BINARY_DIR}/shell-install
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_shell_install.cmake)
phosphor_apply_command_test_isolation(test_shell_install)
