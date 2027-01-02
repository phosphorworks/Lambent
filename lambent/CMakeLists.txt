# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The application: the lambent binary, the lambentctl IPC CLI, the bundled
# shell QML tree, the desktop integration and the tests. Entered from the root
# CMakeLists.txt once ECM, Qt and the Phosphor libraries are set up.

# The tests compile the sources under src/ directly, and name them from here.
set(LAMBENT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# Lambent's version and application ID, for main.cpp.
configure_file(src/version.h.in "${PROJECT_BINARY_DIR}/generated/version.h" @ONLY)

# Before src/ is an include directory: this library does not see the headers of the shell.
add_subdirectory(settings)

include_directories("${PROJECT_BINARY_DIR}/generated" "${CMAKE_CURRENT_SOURCE_DIR}/src")

# ═══════════════════════════════════════════════════════════════════════════════
# The shell
# ═══════════════════════════════════════════════════════════════════════════════

add_subdirectory(cli/lambentctl)       # lambentctl call / list / schema / subscribe

# Build the bundled shell as the Lambent.Shell QML module so qmlcachegen
# and qmlsc run at build time. The resulting static module gets linked
# into the lambent binary below so the executable has a working default
# that doesn't depend on a filesystem install (ShellLoader's qrc fallback,
# which main.cpp names).
add_subdirectory(shell)

add_executable(lambent
    src/main.cpp
    src/CommandLine.h
    src/commandline.cpp
    src/QuitSignals.h
    src/quitsignals.cpp
    src/IdleHeapTrim.h
    src/idleheaptrim.cpp
    # The bar's IBarWidgetFactory registry owner + the generic
    # QML-component factory. First production owner of a UI-seam
    # registry. The Phosphor.Bar QML module stays registry-agnostic.
    src/BarController.h
    src/barcontroller.cpp
    src/LayerPopoutTransport.h
    src/layerpopouttransport.cpp
    src/QmlComponentBarWidgetFactory.h
    src/qmlcomponentbarwidgetfactory.cpp
    src/AirplaneController.h
    src/airplanecontroller.cpp
    src/ColorModeController.h
    src/colormodecontroller.cpp
    src/PlacementSettings.h
    src/placementsettings.cpp
    src/WindowGapController.h
    src/windowgapcontroller.cpp
    src/QuickSettingsController.h
    src/quicksettingscontroller.cpp
    src/TileSwitches.h
    src/tileswitches.cpp
    src/StatusIconsController.h
    src/StatusIconsSource.h
    src/statusiconscontroller.cpp
    src/statusiconsservices.cpp
    src/ControlCenterController.h
    src/controlcentercontroller.cpp
    src/QmlComponentTileFactory.h
    src/qmlcomponenttilefactory.cpp
    # The popout transport stack: one router in front of the layer
    # transport and the bar-socket transport, so PopoutController
    # arbitrates both presentation paths.
    src/RoutingPopoutTransport.h
    src/routingpopouttransport.cpp
    src/SocketPopoutTransport.h
    src/socketpopouttransport.cpp
    # Compositor blur request behind the bar's band, motion profiles, and
    # surface chrome packs.
    src/ShellEffects.h
    src/shelleffects.cpp
    src/ShellMotion.h
    src/shellmotion.cpp
    src/ShellChrome.h
    src/shellchrome.cpp
    src/ShellDecorationSurfaces.h
    # What each start of an app needs: the terminal, the variables that no app
    # gets, and the activation token.
    src/AppStarter.h
    src/appstarter.cpp
    src/SettingsPages.h
    src/settingspages.cpp
    src/AddressOpener.h
    src/addressopener.cpp
    # The launcher's registry owner: built-in providers, the model the
    # launcher popout binds, and the clipboard + Toplevels services the
    # providers read that nothing else in the shell owns yet.
    src/LauncherController.h
    src/launchercontroller.cpp
    # The OSD broker and the toast broker: the shell QML attaches its drawer
    # bridges to them as the OsdRegistry / ToastRegistry context
    # properties, and the `osd` / `notifications` IPC targets fan out
    # through them.
    src/OsdController.h
    src/osdcontroller.cpp
    src/ToastController.h
    src/toastcontroller.cpp
    # The notification center: the org.freedesktop.Notifications server
    # this process owns, plus the retained list the bar's notification
    # panel reads as the NotificationRegistry context property. The
    # server's own model tracks only LIVE notifications, so the center
    # keeps its own snapshots (see the header).
    src/NotificationController.h
    src/notificationcontroller.cpp
    # Tells a message of the compositor from the message of an app.
    src/CompositorProcess.h
    src/compositorprocess.cpp
    # A switch with an end time: do not disturb.
    src/TimedSwitch.h
    src/timedswitch.cpp
    # The PolicyKit agent owner (registers the shell as the session's
    # agent, starts each PAM conversation, carries the requester's pid
    # and the prompt's placement) and the picker strip's open state:
    # the PolkitRegistry / PickerRegistry context properties.
    src/PolkitController.h
    src/polkitcontroller.cpp
    src/PickerController.h
    src/pickercontroller.cpp
    # The portal backend: the shared host owns the bus name and the object,
    # and dispatches to the FileChooser backend (with the modal picker
    # coordinator), the Inhibit backend, the GlobalShortcuts backend, the
    # Screenshot backend, the ScreenCast backend and the Settings backend
    # (color-scheme, accent-color, contrast, reduced-motion).
    src/PortalDesktopHost.h
    src/portaldesktophost.cpp
    # The focused monitor, and the lists of windows that tell it.
    src/FocusedScreenProvider.h
    src/focusedscreenprovider.cpp
    src/WindowEntries.h
    src/FileChooserPortal.h
    src/filechooserportal.cpp
    src/IdleHolds.h
    src/idleholds.cpp
    src/KeepAwakeController.h
    src/keepawakecontroller.cpp
    src/phosphoridle.cpp
    src/LockScreenEnd.h
    src/lockscreenend.cpp
    src/SessionEnd.h
    src/sessionend.cpp
    src/SessionPower.h
    src/sessionpower.cpp
    src/InhibitPortal.h
    src/inhibitportal.cpp
    src/GlobalShortcutsPortal.h
    src/globalshortcutsportal.cpp
    src/ScreenshotPortal.h
    src/screenshotportal.cpp
    src/ScreenCastPortal.h
    src/screencastportal.cpp
    # The (ddd) color of the Screenshot and Settings portals.
    src/PortalColor.h
    src/portalcolor.cpp
    src/SettingsPortal.h
    src/settingsportal.cpp
    # The appearance that other programs follow: the snapshot (plain data),
    # its owner, the feed from the appearance store, the IPC target, the
    # template fan-out runner, and the session D-Bus service.
    src/DesktopFollow.h
    src/AppearanceSnapshot.h
    src/appearancesnapshot.cpp
    src/AppearancePublisher.h
    src/appearancepublisher.cpp
    src/AppearanceFeed.h
    src/appearancefeed.cpp
    src/AppearanceIpcTarget.h
    src/appearanceipctarget.cpp
    src/AppearanceTemplateFanout.h
    src/appearancetemplatefanout.cpp
    # What follows each settings file that the user can edit, and sends its messages.
    src/SettingsFiles.h
    # The targets of `lambentctl`: one file for each group of targets, the
    # function that registers them, and what they know of the QML scene.
    src/ipc/ShellScene.h
    src/ipc/shellscene.cpp
    src/ipc/ShellIpcTarget.h
    src/ipc/shellipctarget.cpp
    src/ipc/ShellIpc.h
    src/ipc/shellipc.cpp
    src/ipc/AppearanceControlTarget.h
    src/ipc/appearancecontroltarget.cpp
    src/ipc/ConfigIpcTarget.h
    src/ipc/configipctarget.cpp
    src/ipc/ShellControlTarget.h
    src/ipc/shellcontroltarget.cpp
    src/ipc/DockIpcTarget.h
    src/ipc/dockipctarget.cpp
    src/ipc/NotificationsIpcTarget.h
    src/ipc/notificationsipctarget.cpp
    src/ipc/PanelIpcTargets.h
    src/ipc/panelipctargets.cpp
    src/ipc/PortalIpcTargets.h
    src/ipc/portalipctargets.cpp
    src/ipc/BluetoothIpcTarget.h
    src/ipc/bluetoothipctarget.cpp
    src/ipc/NetworkIpcTarget.h
    src/ipc/networkipctarget.cpp
    src/ipc/PowerIpcTargets.h
    src/ipc/poweripctargets.cpp
    src/ipc/RadiosIpcTarget.h
    src/ipc/radiosipctarget.cpp
    src/ipc/StatusIpcTarget.h
    src/ipc/statusipctarget.cpp
    src/ipc/IdleIpcTarget.h
    src/ipc/idleipctarget.cpp
    src/ipc/SessionIpcTargets.h
    src/ipc/sessionipctargets.cpp
    src/ipc/SurfaceIpcTargets.h
    src/ipc/surfaceipctargets.cpp
    src/ipc/TrayIpcTargets.h
    src/ipc/trayipctargets.cpp
    src/ipc/AudioIpcTarget.h
    src/ipc/audioipctarget.cpp
    src/ipc/BrightnessIpcTarget.h
    src/ipc/brightnessipctarget.cpp
    src/ipc/MediaIpcTarget.h
    src/ipc/mediaipctarget.cpp
    src/PendingValue.h
    src/AudioControl.h
    src/audiocontrol.cpp
    # Optional live Phosphor compositor IPC bridge (inert when PHOSPHOR_SOCKET is unset).
    src/PhosphorLiveController.h
    src/phosphorlivecontroller.cpp
    # Idle ladder and zwlr_output_power_manager_v1 DPMS owner.
    src/IdleController.h
    src/idlecontroller.cpp
    # AC/battery profile switching, idle auto-suspend, and critical-battery power policy.
    src/PowerPolicyController.h
    src/powerpolicycontroller.cpp
    # System bell controller (xdg_system_bell_v1 forwarded over Phosphor IPC).
    src/SystemBellController.h
    src/systembellcontroller.cpp
    # The settings of the desktop icons.
    src/DesktopSettings.h
    src/desktopsettings.cpp
    # The desktop icons: what they show, where they stand, and how they open.
    src/DesktopItems.h
    src/desktopitems.cpp
    src/DesktopMonitors.h
    src/desktopmonitors.cpp
    src/DesktopOpener.h
    src/desktopopener.cpp
    src/DesktopEntryApps.h
    src/desktopentryapps.cpp
    src/DesktopProperties.h
    src/desktopproperties.cpp
    src/DesktopTrash.h
    src/desktoptrash.cpp
    src/DesktopWallpaper.h
    src/desktopwallpaper.cpp
    # The questions of the desktop, and who asks them.
    src/DesktopDialogs.h
    src/desktopdialogs.cpp
    src/DesktopDrops.h
    src/desktopdrops.cpp
    src/DesktopApprovals.h
    src/desktopapprovals.cpp
    src/DesktopAppChoice.h
    src/desktopappchoice.cpp
    # The copies and moves that run, and what failed.
    src/FileTaskValues.h
    src/filetaskvalues.cpp
    src/DesktopTasks.h
    src/desktoptasks.cpp
    src/DesktopClipboard.h
    src/desktopclipboard.cpp
    src/DesktopNewFiles.h
    src/desktopnewfiles.cpp
    src/DesktopLauncherApps.h
    src/desktoplauncherapps.cpp
    src/DesktopNewLinks.h
    src/desktopnewlinks.cpp
    src/DesktopParts.h
    src/desktopparts.cpp
    # Release notes and unseen-update state for WhatsNewPanel and startup toast.
    src/WhatsNewController.h
    src/whatsnewcontroller.cpp
)

qt_add_resources(lambent "lambent_whatsnew"
    PREFIX "/"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/data"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/data/whatsnew.json"
)

target_link_libraries(lambent
    PRIVATE
        # Lambent's folder of the suite: every config and data path.
        PhosphorPaths::PhosphorPaths
        PhosphorFsLoader::PhosphorFsLoader
        # The settings files with plain values and their tables.
        lambent_settings
        Qt6::QuickControls2
        PhosphorControl::PhosphorControl
        PhosphorShell::PhosphorShell
        # Registry core (Registry<IBarWidgetFactory> + RegistryNotifier)
        # for BarController, and the Phosphor.Bar QML module + its plugin
        # registrar so the bar delegates resolve at runtime.
        PhosphorRegistry::PhosphorRegistry
        PhosphorDesign::PhosphorDesignQml
        PhosphorDesignQmlplugin
        PhosphorShellBar::PhosphorShellBarQml
        PhosphorShellBarQmlplugin
        PhosphorShellPower::PhosphorShellPowerQml
        PhosphorShellPowerQmlplugin
        # Phosphor.ControlCenter + its registrar, so shell.qml's
        # control-center popout resolves the surface and its tiles.
        # The tiles import Phosphor.Service.* modules, which the
        # registerQmlTypes() block in src/main.cpp already publishes.
        PhosphorShellControlCenter::PhosphorShellControlCenterQml
        PhosphorShellControlCenterQmlplugin
        # The launcher: its core (LauncherModel + the built-in providers
        # LauncherController materializes), the Phosphor.Launcher module
        # + registrar for shell.qml's launcher popout. The clipboard
        # service the controller owns for the clipboard provider is
        # already listed with the other services below.
        PhosphorShellLauncher::PhosphorShellLauncher
        PhosphorShellLauncher::PhosphorShellLauncherQml
        PhosphorShellLauncherQmlplugin
        # Phosphor.Notifications + its registrar, for the notification
        # panel of the bar.
        PhosphorShellNotifications::PhosphorShellNotificationsQml
        PhosphorShellNotificationsQmlplugin
        # Phosphor.Dashboard + its registrar: the cheatsheet popout
        # shell.qml opens, and the ShortcutCatalog the sheet reads its
        # chords through.
        PhosphorShellDashboard::PhosphorShellDashboardQml
        PhosphorShellDashboardQmlplugin
        # Phosphor.Desktop + its registrar: the icons of the desktop, their
        # menus and their dialogs. The files and the actions behind them come
        # from Phosphor.Service.Files, which src/main.cpp registers.
        PhosphorShellDesktop::PhosphorShellDesktopQml
        PhosphorShellDesktopQmlplugin
        # Phosphor.Lock + its registrar, for the per-screen lock
        # surfaces shell.qml mounts (LockSurface windows + LockScreen).
        PhosphorShellLock::PhosphorShellLockQml
        PhosphorShellLockQmlplugin
        # Phosphor.Picker (the wallpaper and theme strip, whose C++
        # types ride in the module) and Phosphor.Polkit (the prompt)
        # + their registrars, for the per-screen strips and the polkit
        # popout shell.qml mounts. The picker's committed palette is
        # loaded at startup through PaletteStore (see main.cpp).
        PhosphorShellPicker::PhosphorShellPickerQml
        PhosphorShellPickerQmlplugin
        PhosphorShellFilePicker::PhosphorShellFilePicker
        # ShellChrome: the decoration tree + pack registry (PhosphorSurface), the
        # preset store it flattens through (PhosphorShaders — declared rather than
        # taken transitively, because ShellChrome.h includes ShaderPresetStore.h and
        # holds one by unique_ptr), and the org.phosphor.surface module: the
        # SurfaceDecoration.qml host that draws a pack chain on the chrome and
        # the SurfaceShaderItem stages it runs.
        PhosphorShaders::PhosphorShaders
        PhosphorSurface::PhosphorSurface
        PhosphorSurfaceQuick::PhosphorSurfaceQuickQml
        PhosphorSurfaceQuickQmlplugin
        # ShellMotion owns the profile registry behind SettleAnimation
        # and publishes the QML-side motion defaults.
        PhosphorAnimation::PhosphorAnimation
        PhosphorAnimation::PhosphorAnimationQml
        PhosphorAnimationQmlplugin
        PhosphorShellPolkit::PhosphorShellPolkitQml
        PhosphorShellPolkitQmlplugin
        PhosphorTheme::PhosphorTheme
        # IpcRouter + the Phosphor.Ipc module that publishes IpcTarget.
        # The router has to be installed on each engine (see main.cpp)
        # or every IpcTarget logs a warning and stays inert.
        PhosphorIpc::PhosphorIpc
        PhosphorIpc::PhosphorIpcQml
        PhosphorIpcQmlplugin
        # Popout policy + the QML host it drives. Static QML modules ship
        # both a library and a plugin registrar; the registrar is what
        # publishes the module to a QQmlEngine, so without it the
        # transport's PopoutHost.qml load would fail at runtime.
        PhosphorPopout::PhosphorPopout
        PhosphorPopout::PhosphorPopoutQml
        PhosphorPopoutQmlplugin
        PhosphorServiceIconTheme::PhosphorServiceIconTheme
        PhosphorServiceSni::PhosphorServiceSni
        PhosphorServiceUPower::PhosphorServiceUPower
        PhosphorServiceMpris::PhosphorServiceMpris
        PhosphorServicePipeWire::PhosphorServicePipeWire
        PhosphorServiceNetwork::PhosphorServiceNetwork
        PhosphorServiceBluetooth::PhosphorServiceBluetooth
        PhosphorServiceBrightness::PhosphorServiceBrightness
        PhosphorServiceNotifications::PhosphorServiceNotifications
        PhosphorServicePolkit::PhosphorServicePolkit
        PhosphorServiceIdle::PhosphorServiceIdle
        # The quick settings' night light (wlr-gamma-control).
        PhosphorServiceNightLight::PhosphorServiceNightLight
        PhosphorServiceClipboard::PhosphorServiceClipboard
        PhosphorServiceFiles::PhosphorServiceFiles
        PhosphorServiceLock::PhosphorServiceLock
        PhosphorServiceSession::PhosphorServiceSession
        PhosphorLayer::PhosphorLayer
        # The wlr-layer-shell transport main.cpp builds (PhosphorWaylandTransport),
        # in its own target since phosphor-libs#3.
        PhosphorLayer::Wayland
        PhosphorWayland::PhosphorWayland
        Wayland::Client
        PkgConfig::PipeWire
        PkgConfig::XKBCOMMON
        # Linked from shell/ (the bundled shell QML module): bakes the default shell.qml
        # tree into the binary as a qt-qml-module resource. Two effects:
        # (1) qmlcachegen / qmlsc run at build time (faster cold start,
        # typed bindings compile to C++); (2) when no user config exists
        # under XDG paths, ShellLoader falls back to qrc:/qt/qml/Lambent/Shell
        # so the binary works without the optional DATADIR install.
        lambent_shellplugin
        # PhosphorLiveController builds canonical composite window IDs.
        PhosphorIdentity::PhosphorIdentity
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::Qml
        Qt6::DBus
)

install(TARGETS lambent DESTINATION ${KDE_INSTALL_BINDIR})
# The embedded Phosphor libraries that it links are installed with it.
phosphor_install_embedded(FOR lambent)

# Desktop integration, under the application ID org.phosphor_works.Lambent:
# the .desktop file and AppStream metadata, and the systemd user unit a session
# starts the shell through.
configure_file(data/org.phosphor_works.Lambent.desktop.in
               "${PROJECT_BINARY_DIR}/org.phosphor_works.Lambent.desktop" @ONLY)
install(FILES "${PROJECT_BINARY_DIR}/org.phosphor_works.Lambent.desktop" DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES data/org.phosphor_works.Lambent.metainfo.xml DESTINATION ${KDE_INSTALL_METAINFODIR})
if(NOT DEFINED KDE_INSTALL_SYSTEMDUSERUNITDIR)
    set(KDE_INSTALL_SYSTEMDUSERUNITDIR "${KDE_INSTALL_LIBDIR}/systemd/user")
endif()
if(NOT DEFINED KDE_INSTALL_DBUSSERVICEDIR)
    set(KDE_INSTALL_DBUSSERVICEDIR "${KDE_INSTALL_DATADIR}/dbus-1/services")
endif()
configure_file(data/lambent.service.in "${PROJECT_BINARY_DIR}/lambent.service" @ONLY)
install(FILES "${PROJECT_BINARY_DIR}/lambent.service" DESTINATION ${KDE_INSTALL_SYSTEMDUSERUNITDIR})
configure_file(data/org.freedesktop.impl.portal.desktop.lambent.service.in
               "${PROJECT_BINARY_DIR}/org.freedesktop.impl.portal.desktop.lambent.service" @ONLY)
install(FILES "${PROJECT_BINARY_DIR}/org.freedesktop.impl.portal.desktop.lambent.service"
        DESTINATION ${KDE_INSTALL_DBUSSERVICEDIR})
install(FILES data/lambent.portal DESTINATION ${KDE_INSTALL_DATADIR}/xdg-desktop-portal/portals)
install(FILES data/whatsnew.json
        DESTINATION ${KDE_INSTALL_DATADIR}/${PHOSPHOR_SUITE_DIRECTORY_NAME}/${LAMBENT_APP_DIRECTORY_NAME})

# The icon, from the pinned branding release (cmake/LambentDependencies.cmake),
# installed under the application ID.
lambent_fetch_dependency(branding)
include(${branding_SOURCE_DIR}/cmake/PhosphorBranding.cmake)
phosphor_install_brand_icons(org.phosphor_works.Lambent lambent)

# The surface decoration packs the chrome draws, from the pinned
# phosphor-shader-packs commit (cmake/LambentDependencies.cmake), fetched in
# the top-level CMakeLists ahead of the libraries. They install to
# share/phosphor-works/shaders/surface, where every app of the suite looks for them,
# so a distribution that packages phosphor-shader-packs on its own turns the
# install off here. main.cpp hands that subdir to phosphor-surface at startup.
# The tests read the packs from the source tree, PHOSPHOR_SURFACE_PACKS_DIR.
option(LAMBENT_INSTALL_SURFACE_PACKS
       "Install the surface decoration packs (off when the distribution packages phosphor-shader-packs on its own)" ON)
if(LAMBENT_INSTALL_SURFACE_PACKS)
    phosphor_install_shader_packs(surface)
endif()
target_compile_definitions(lambent PRIVATE LAMBENT_SURFACE_PACKS_DATA_SUBDIR="${PHOSPHOR_SURFACE_PACKS_DATA_SUBDIR}")

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
