<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Architecture

This page tells which modules make the shell, which surface each module draws, and how the data moves between them.
Read it before you change a controller in `lambent/src/`, the composition root `lambent/shell/shell.qml`, or the
libraries that Lambent builds on.

## Layers

The libraries are LGPL and own no policy. The shell process and its composition root are GPL and own all of it.

| Layer | Where | What it holds |
| --- | --- | --- |
| Libraries | [phosphor-libs](https://github.com/phosphorworks/phosphor-libs) and [phosphor-shell-libs](https://github.com/phosphorworks/phosphor-shell-libs) | The QML modules of the surfaces, the theme, the popout arbitration and the `phosphor-service-*` services |
| Shell process | `lambent/src/` | `main.cpp` (the composition: registries, transports, context properties) and the controllers |
| Settings files | `lambent/settings/` | The static library `lambent_settings`: `ConfigFile` and the tables of `idle.json`, `power-policy.json`, `bell.json`, `nightlight.json` and `desktop.json`, and `BellSound`. It does not depend on the shell, so another program can link it |
| Control module | `settings/` | The module `lambent` of PhosphorControl, for a settings app such as Facet: a draft over the settings files, the data, controllers and QML files of the pages, and their tests. It has the pages Bar, Dock and apps, Notifications, Lock screen and Night light below the heading Desktop. It adds the section When idle and the tab Battery to the page Session and power of Phosphor |
| Composition root | `lambent/shell/shell.qml` | Every surface, mounted for each screen |

## Libraries

| Library | Module or contents |
| --- | --- |
| `phosphor-theme` | `Phosphor.Theme`: `Theme`, `Tokens`, `Motion`, `StateLayer`, `Spectrum`, `Appearance`, and the C++ `PaletteStore`, `AppearanceStore`, `PaletteGenerator`, `TemplateEngine`, `TemplateFanout` |
| `phosphor-shell-widgets` | `Phosphor.Widgets`: `SpectrumRail`, `SpectrumStroke`, `SpectrumUnderline`, `TabularText`, `PlacementMiniature` (with `MiniatureEdges.js`), `SettleAnimation`, `DecorationSlot`, `ShellSurface`, `WorkspaceNavigator`, `SpectrumVisualizer` |
| `phosphor-shell` | `Phosphor.Shell`: `ShellEngine`, `PanelWindow`, `FloatingWindow`, `PerScreenPanels`, `PlacementMap` (the model of the placement engines over their socket), `Toplevels`, `Workspaces`, `WallpaperService`, `SystemStats` |
| `phosphor-shell-bar` | `Phosphor.Bar`: `BarHost`, `BarRegion`, `Slot`, `MapPane`, `OsdDrawerPanel`, `ToastDrawerCard`, `CalendarPanel`, the connection and audio panels, `BatteryPanel`, `Stats/*`, `Status/*`, `Tray/*`, `Widgets/*` |
| `phosphor-shell-control-center` | `Phosphor.ControlCenter`: `ControlCenter`, `Tile`, `SliderTile` and the tiles |
| `phosphor-shell-launcher` | `Phosphor.Launcher` and `PhosphorShellLauncher` (the providers and `FuzzyMatcher`, a port of the fzf matcher) |
| `phosphor-shell-notifications` | `Phosphor.Notifications`: `NotificationCenter`, `NotificationCard`, `NotificationRulesPanel`, `NotificationRulesModel` |
| `phosphor-shell-power` | `Phosphor.Power`: `PowerMenu`, the word column |
| `phosphor-shell-lock` | `Phosphor.Lock`: `LockScreen`, `LockController`, `LockCard`, `LockBackdrop`, `LockClock`, `LockAuthField`, `LockMedia`, `LockPowerMenu` |
| `phosphor-shell-dashboard` | `Phosphor.Dashboard`: `Cheatsheet` |
| `phosphor-shell-desktop` | `Phosphor.Desktop`: `DesktopIcons`, `DesktopPlaces`, `IconSelection`, `DesktopMenu`, `IconMenu`, `FileTasks` and the dialogs of the desktop |
| `phosphor-shell-picker` | `Phosphor.Picker`: `AppearanceWorkspace`, `AppearanceLibrary`, `WallpaperSurface`, `WallpaperCandidates`, `RetintController`, `ThemePresets` |
| `phosphor-shell-polkit` | `Phosphor.Polkit`: `PolkitSurface`, `PolkitPrompt`, `PolkitPasswordField`, `PolkitDim` |
| `phosphor-popout` | `PopoutController` and the `IPopoutTransport` interface, and `Phosphor.Popout`: `PopoutHost` |
| `phosphor-shell-patterns` | The layer roles: `Wallpaper`, `Hud`, `Modal`, `Floating`, `Panel(edge)` and `Toast(corner)` |
| `phosphor-layer`, `phosphor-surfaces`, `phosphor-wayland` | The layer-shell and session-lock surfaces, and the QPA plugin |
| `phosphor-ipc`, `phosphor-registry` | The IPC targets and `lambentctl`, and the typed factory registries |
| `phosphor-service-*` | `sni`, `upower`, `mpris`, `pipewire`, `network`, `bluetooth`, `brightness`, `notifications`, `polkit`, `idle`, `clipboard`, `files`, `lock`, `session`, `icontheme`, `nightlight` |

## Shell process

| Class | Job |
| --- | --- |
| `BarController` | Owns the `IBarWidgetFactory` registry. Tells the bar which widget has its panel open. |
| `ControlCenterController` | Owns the tile registry and the open state of the control center for each screen |
| `QuickSettingsController` | The night light (phosphor-service-nightlight) and the power profile (power-profiles-daemon) |
| `AirplaneController` | Turns the Wi-Fi and WWAN radios (NetworkManager) and Bluetooth (BlueZ) off and on. It never turns off global networking, so wired connections stay available. |
| `ColorModeController` | Dark mode: the color preference of the settings portal and the setting `colorMode` of `AppearanceStore` |
| `WindowGapController` | Keeps the setting `gap` of `AppearanceStore` and the gap between windows of the compositor (`innerGap` of its placement host) the same |
| `PlacementSettings` | The connection to the target `settings` of the placement host, for `WindowGapController` and `ShellChrome` |
| `AppearancePublisher`, `AppearanceFeed` | Own the appearance that other programs follow: one `AppearanceSnapshot` of what `AppearanceStore` has saved |
| `AppearanceIpcTarget` | The IPC target `appearance` on the appearance socket |
| `ShellIpcTarget` and its subclasses, `ShellScene` (`src/ipc/`) | The IPC targets of `lambentctl`, and their connection to the QML scene. See [IPC targets](#ipc-targets) |
| `AppearanceTemplateFanout` | Renders external application templates from `~/.config/phosphor-works/templates.json` off the UI thread when the published appearance or that file changes |
| `ConfigFile`, `SettingsTables.h` (`lambent/settings/`) | One settings file with plain values (`idle.json`, `power-policy.json`, `bell.json`, `nightlight.json` and `desktop.json`): the values and the saves, and the table of what each setting can be |
| `BellSound` (`lambent/settings/`) | Finds and plays the sound of the bell, for the shell and for the settings page |
| `followSettingsFile()` | Makes `AppearanceStore`, `NotificationRulesModel`, `AppearanceTemplateFanout` or a `ConfigFile` take the edits of the user in its file, and sends a notification for a mistake |
| `PortalDesktopHost` | Owns the bus name and the object of the portal backend, and gives each call to the backend of its interface |
| `FileChooserPortal`, `InhibitPortal`, `GlobalShortcutsPortal`, `ScreenshotPortal`, `SettingsPortal` | The portal backends: the file picker, idle inhibition, global shortcuts, screenshots and color picking, and `color-scheme` and `accent-color` |
| `IdleHolds` | What keeps the session awake: the apps of `InhibitPortal`, the target `idle` and `KeepAwakeController`. Each hold stops the idle timers of the shell and of the compositor |
| `KeepAwakeController` | The switch of the user that keeps the session awake, with an end time. It is one hold of `IdleHolds`, and it is on only after Phosphor confirmed the hold |
| `SessionPower` | Sleep, restart and power off through logind for the target `session` |
| `NotificationController` | The notification history: retained, bounded snapshots with read state, groups, replies, actions and Do not disturb, whose state and end time stay over a restart |
| `StatusIconsController` | The configurable status-icon group of the bar. It reads the services through a `StatusIconsSource`, which tests replace with a fake. |
| `LauncherController` | Owns the provider registry and the result model |
| `AppStarter` | Starts the apps of the launcher, the dock and the bar, and gives the desktop its tokens. Holds the terminal, the variables that no app gets and the source of the activation tokens |
| `DesktopParts` | The desktop icons: makes the parts below, connects them, and gives them to `DesktopLayer.qml`. They stay when the scene loads again |
| `DesktopItems` | What the desktop shows: the files of its folder and the trash, in the order of the settings |
| `DesktopMonitors` | The grid of each monitor, as its layer tells it |
| `DesktopOpener` | Opens the icons, with the values and the token of `AppStarter`. Tells which ones need a question first |
| `DesktopEntryApps` | What the menu of one icon shows about apps: those that open the file, or the actions of an app link and its app in the launcher |
| `DesktopWallpaper` | Makes a picture of the desktop the wallpaper |
| `DesktopTasks` | The copies and moves that run, what failed of each action, and the questions about a name that is taken. `DesktopCards.qml` shows them |
| `DesktopClipboard` | Cut, copy and paste of the desktop, connected to the clipboard of the session |
| `DesktopNewFiles` | The new folders and files of the menu, each in the cell where the menu opened |
| `DesktopDialogs` | The dialogs of the desktop that wait for the user, as plain values. `DesktopCards.qml` shows the first one |
| `DesktopApprovals` | Asks before an app link starts for the first time, and starts it after a yes |
| `DesktopAppChoice` | Asks which app opens a file |
| `DesktopTrash` | Tells if the trash is empty, and empties it after a question |
| `DesktopDrops` | What a drag does with the files: of the icons, and of another program. It also moves icons into a new folder |
| `DesktopNewLinks` | The new links to an app or a location, each in the cell where the menu opened |
| `DesktopLauncherApps` | The apps of the launcher that are on the desktop. Adds and removes their links |
| `DesktopProperties` | Collects the facts for the properties of the icons, and follows the files while the dialog is open |
| `SettingsPages` | The addresses of the pages of Facet that the desktop menu opens |
| `OsdController`, `ToastController` | Send the show request of an IPC call or a notification to the drawer of the bar. `OsdController` refuses an unknown kind of OSD. |
| `PolkitController`, `PickerController` | The authentication prompt, and the Appearance workspace with its navigation state |
| `LayerPopoutTransport` | Gives each popout a layer-shell surface of its own |
| `SocketPopoutTransport` | Paints the control center into the bar, with no surface of its own |
| `RoutingPopoutTransport` | One transport in front of the others, so that one `PopoutController` arbitrates every popout. It routes by popout id. |
| `IdleHeapTrim` | Gives freed heap pages back to the kernel (`malloc_trim`, glibc only) one second after the last popout surface is gone. The shell QML postpones it through `HeapTrim.postpone()` while a drawer or the lock screen builds. |
| `ShellEffects` | Asks the compositor for blur behind a region (ext-background-effect-v1) |
| `ShellMotion` | Owns the profile registry (`shell.settle`) and reads reduced motion from the settings portal |
| `ShellChrome` | Turns the decoration tree and the pack registry into the stage lists for `DecorationSlot` |

## Surfaces

| Surface | Module | Behavior |
| --- | --- | --- |
| Floating bar and placement miniature | `Phosphor.Bar` | The placement map of each output, a workspace caption, saved widget groups and bounded overflow |
| Navigator | `Phosphor.Bar.MapPane`, `Phosphor.Widgets.WorkspaceNavigator` | An anchored picture of the screen with the windows that float, the list of the window names and a picture of each workspace. It has drag, keyboard activation and a page for the layouts |
| Quick settings | `Phosphor.ControlCenter`, the detail panels of `Phosphor.Bar` | A compact panel anchored to the status area. It has pages for Wi-Fi, Bluetooth, Output, Input, Apps, Night light, Dark mode, Airplane mode, Power profiles, Wallpaper and Battery. |
| Status icons | `Phosphor.Bar.Status`, `StatusIconsController` | A group of nine icons. Each icon has an order, a policy (Always, When active or Hidden) and its own context menu. The group has a visible limit, overflow and a battery percentage. |
| Calendar | `Phosphor.Bar.CalendarPanel` | Local time and date, month navigation, Today, and day selection with the keyboard |
| Appearance | `Phosphor.Picker.AppearanceWorkspace` | Wallpaper, Style, Palettes, Bar, Dock and apps, and Presets pages, a preview for each display, atomic Apply, Revert, import and export |
| Media panel | `Phosphor.Bar.MediaPanel` | The MPRIS state and artwork, and a PipeWire audio visualization (Ribbon, Bars or Halo) |
| Launcher | `Phosphor.Launcher` | Search, provider filters, readable results and keyboard actions |
| OSD | `Phosphor.Bar.OsdDrawerPanel` | Value, state, power profile, track and text feedback in the drawer of the bar |
| Toasts and notification history | `Phosphor.Bar.ToastDrawerCard`, `Phosphor.Bar.NotificationPanel`, `Phosphor.Notifications` | Rich arrivals, a history with one stack for each app, rules for each app, replies, actions, and clear with undo. Quick settings has Do not disturb, which stops every popup but a critical one. A rule that mutes an app also stops its critical popups. |
| System stats | The `Stats` components of `Phosphor.Bar`, `Phosphor.Shell.SystemStats` | Live system metrics, history charts and configurable bar readouts |
| System tray | The `Tray` components of `Phosphor.Bar`, `Phosphor.Service.Sni` | Configurable SNI application icons, an overflow drawer and the native application menus. It is not the status-icon group. |
| Battery | `Phosphor.Bar.BatteryPanel`, `Phosphor.Service.UPower` | Charge, the charging, full and low states, time estimates, health, energy, draw and device readouts. It tells a service failure from a system with no battery, links to the power profiles and offers Power saver where the system has it. |
| Power menu | `Phosphor.Power` | The session actions, with their availability and confirmation |
| Session lock | `Phosphor.Lock` | The lock surface of the shell and PAM authentication |
| Shortcut reference | `Phosphor.Dashboard.Cheatsheet` | The effective bindings with search, alternative chords, and the states of services and capabilities |
| Authentication prompt | `Phosphor.Polkit` | A modal with account selection, request details, bounded retries and the keyboard state |
| Wallpaper surface | `Phosphor.Picker.WallpaperSurface` | The wallpaper on the background layer |

## Services

The `phosphor-service-*` libraries supply the data that the surfaces bind.

| Service | Source |
| --- | --- |
| SNI tray | StatusNotifierItem |
| UPower | UPower |
| MPRIS | MPRIS players |
| PipeWire | PipeWire |
| Network | NetworkManager |
| Bluetooth | BlueZ |
| Brightness | Backlight and DDC/CI |
| Notifications | The notification server |
| Polkit | The polkit agent |
| Idle | The idle stages and the idle inhibitor (the Wayland idle protocols) |
| Clipboard | The clipboard history (wlr-data-control) |
| Icon theme | The icon theme |
| Lock | PAM |
| Session | logind |
| Night light | wlr-gamma-control |

The night light is phosphor-service-nightlight. It warms the outputs through wlr-gamma-control on each compositor
that has that protocol. `QuickSettingsController` keeps its settings in
`~/.config/phosphor-works/lambent/nightlight.json` and follows the edits of that file.

Dark mode follows the color preference of the settings portal. The power profiles come from power-profiles-daemon.

Airplane mode turns off Wi-Fi and WWAN through NetworkManager and Bluetooth through BlueZ, and it can restore the
radios to their earlier state. Dark mode keeps the palette, the wallpaper and the material in
`AppearanceStore`. A change of dark mode joins an open Appearance preview. The Wallpaper page of quick settings opens
the Wallpaper or Style page of Appearance. `StatusIconsController` uses the same service hosts as the detail panels,
and the one PipeWire host of the process.

The gap between windows belongs to the compositor. `WindowGapController` sends each step of a preview to its placement
host with `settings.preview`, which writes no file, and an applied value with `settings.set`. Revert and Discard end
the preview. The preview also ends when the connection of the shell closes, for example after a crash. A value that
another program sets comes back to the setting. During a preview the draft of the user stays on the desktop, and the
other value comes at the end, when the user applies no other gap. The host takes no change while the session is locked,
so the shell sends it again after the unlock. Without a placement host, Appearance hides the control.

## Placement state

Phosphor IPC (`PHOSPHOR_SOCKET`) and the socket `phosphor-placement` of the placement host supply the live placement
state. `PHOSPHOR_PLACEMENT_SOCKET` gives another path. The shell uses these targets of the socket:

| Target | What the shell uses it for |
| --- | --- |
| `placement` | Windows, focus, urgency, tiles, the shortcuts (`ShortcutCatalog`) and the drop proxies |
| `strip` | The strip model and the view |
| `assignments` | The mode and the layout of each desktop, and the choice of another one |
| `layouts` | The layouts and their zones |
| `screens` | The monitors with their parts |
| `settings` | The gap between windows and the decoration of the chrome (`PlacementSettings`) |

`PlacementMap` in `phosphor-shell` puts these into one model for each screen (`PlacementMap.forScreen(name)`). The
bar miniature, Navigator and the shortcut reference read it. Actions go back through the same socket
(`activateWindow`, `moveColumnTo`, `switchDesktop`, the drop proxies). If no placement host runs, the bar shows no
window map and each popout opens at its anchor.

The decoration of the chrome and the gap between windows are settings of the host. `PlacementSettings` reads them from
the target `settings` on the socket `phosphor-placement`. The host leaves the decoration out while the session is
locked. A shell that starts then gets it at the unlock.

## Popouts

`PopoutController` arbitrates the transient surfaces and their exclusivity. `RoutingPopoutTransport` sends each
popout to the layer transport, except the popout ids that it routes to the socket transport. Quick settings uses the
layer transport and is anchored to its bar control. `PopoutHost` keeps it inside the output and outside the reserved
bar margins.

## Overview

The overview is a part of Phosphor. `PhosphorLiveController` opens and closes it over the socket of Phosphor. On another
compositor, the functions of `dashboard` fail with `NOT_SUPPORTED`, and the window map has no button for it.

## Feedback

`OsdController` (`OsdRegistry`) and `ToastController` (`ToastRegistry`) send a show request to the bridges in
`shell.qml` and `NotificationSurfaces.qml`. The bridges open `OsdDrawerPanel` or `ToastDrawerCard` in the drawer of the
bar. The IPC targets `audio` and `brightness` show what their functions change, and `osd` shows what a command gives it.
`AudioControl` gives `audio` the sound of PipeWire. The target `media` uses the `MprisHost` of `main.cpp`, and
`brightness` the `BrightnessHost` of `PowerPolicyController`. `OsdTriggers.qml` uses the same two. `OsdTriggers.qml`
opens the OSD for the keyboard light, the power profile and a new track. `OsdController::takeExpected()` tells it which
change a command shows itself. While a window or Appearance covers the bar, `TransientSurface` of `Phosphor.Bar` shows
the two panels instead of the drawer. `TransientDrawer.qml` keeps the time. An OSD that covers a toast holds the toast,
and the toast returns after it.

The kinds of OSD that the IPC target `osd` accepts are a fixed list (`OsdController::kinds()`). A package or a
configuration file cannot add a kind.

## Chrome packs

`ShellChrome` gets the decoration tree from the setting `decorationProfileTree` of the placement host, through
`PlacementSettings`. The tree starts with the defaults of the shell. `ShellChrome` resolves a surface path
against the pack registry and gives the stage list to the shared `SurfaceDecoration` host. The `DecorationSlot` of a
surface makes that host. The composition root supplies the host component through
`ShellChrome.decorationComponent`, because a delegate for one screen cannot see the ids in `shell.qml`.

## Gestures and shortcuts

The compositor owns the touchpad gestures and the keyboard shortcuts. Its binds run `lambentctl call
launcher.toggle`, `dashboard.toggle` or another IPC command. Lambent has no gesture relay of its own.

## Motion

`ShellMotion` owns the profile registry of the process and publishes it as the QML default. `SettleAnimation` (a
`PhosphorMotionAnimation` on `shell.settle`) resolves against it. `ShellMotion` reads reduced motion from the
settings portal and binds it to `Motion.reducedMotion`.

## Theme

`PickerController` opens `AppearanceWorkspace`. The `AppearanceStore` of the process holds one transaction for the
wallpaper, the palette, the fonts, the materials and the bar layout. The transaction stays through a QML reload. Apply
saves the full look. Revert and Discard restore the applied state. `AppearanceStore.roles` is the one source of the
colors. The shell gives the roles to `Theme.palette` of Phosphor.Design, and `Appearance` resolves the other choices
against them. `Spectrum` gives the stops as a coordinate. For a wallpaper palette, `AppearanceLibrary` runs
`PaletteGenerator` in-process with the scheme type of the setting, and the surface tint changes the chroma of the
grounds. A change of geometry rebuilds the surfaces. While the shell locks the session, the rebuild waits for the
unlock. Other appearance changes apply live. The source watcher ignores saves of other settings files.

The store follows `appearance.json` from the time when the scene is there (`followSettingsFile()`). It takes no file
while the session is locked, while the scene uses its lock, and during a preview. It reads the file after that. A
mistake in the file keeps the values that it concerns, and one notification tells the reason.

`idle.json`, `power-policy.json`, `bell.json`, `nightlight.json`, `desktop.json`, `notification-rules.json` and
`templates.json` work in the same way, without a preview. A save through `ConfigFile` keeps the other entries of the
file, also a mistake that the user wrote. The notification rules refuse a save while their file has a mistake.

`PaletteStore`, `RetintController`, `PaletteGenerator`, `TemplateEngine` and `TemplateFanout` stay as library services.

## IPC targets

The targets of the shell socket are C++ objects in `lambent/src/ipc/`. `registerShellIpcTargets()` makes all of them
before the QML engine. So a target, and each subscription to it, stays when the shell reloads its scene. A new target
is a file in this directory and a line in that function.

- **Function table**: each target gives its router one table (`PhosphorIpc::IpcFunctionInfo`) with the description, the
  arguments, the errors and the lock class of each function. The target checks its arguments against the same table.
- **Lock classes**: `registerShellIpcTargets()` sets a check that reads the lock class before each call. A function is
  allowed, reduced or refused while the session is locked. A function without a class is refused, and a test fails for
  it. No target checks the lock itself.
- **Events**: a target with a state has an event, `changed` in most targets. It has no private field, and its
  description tells which changes bring it. `session.status` has no event, because logind does not tell when its answer
  changes. When a target left out a private field while the session was locked, it sends its event once more after the
  unlock.
- **The scene**: `shell.qml` owns the drawer, the dialogs and the lock screen. It gives `ShellScene` one object with the
  functions that the targets call, and the lock state. `ShellScene::functions()` lists them. Each returns `false` when
  the scene refused, and the target makes an error of it.
- **Names**: `panels` opens each panel by its ID, and `appearance.set` changes each plain setting. A new panel or
  setting needs no new function. A function for one setting exists only when the setting has more steps.
- **Focused monitor**: `FocusedScreenProvider` gives the output of the focused window, then the one that Phosphor names
  (`activeOutput`), then the last output that had either, then the primary screen. A surface without a source opens
  there.
- **Tray**: the scene gives `ShellScene` the `TrayItems` of `TrayModel` only while the bar or the drawer shows the tray.
  The first use of `TrayModel` tells the apps that a tray is there, and an app can then close its window. So a target
  must not make a tray of its own.
- **The end of the session**: `SessionEnd` owns each logout, restart and shutdown, from a command and from the power
  menu. The apps get the time to save, and an app that then has an inhibitor of the logout holds the action. An app that
  has an ID and does not answer in time cannot hold it. A program that blocks the shutdown in logind holds a restart and
  a shutdown. A command then gets an error with the first holder. The power menu gets the message `SessionHold`, and
  only its "anyway" goes past a holder. The answer of a logout goes out before the request to end the session, because
  the socket ends with the session. The power menu of the lock screen uses `LockScreenEnd`. Its message has no name and
  no reason, and "anyway" is there only when no program blocks the action, because the lock screen cannot ask for a
  password.
- **Lock state**: the session is locked when the lock service of the scene or `session.status` of Phosphor says so.

`test_shell_ipc` compares the tables with `docs/lambentctl.schemas.json`. The build makes the man page from that file and
`lambent/cli/lambentctl/lambentctl.program.json`. After a change of a function, write the file and then the page
[lambentctl.md](lambentctl.md):

```sh
cmake --build build --target test_shell_ipc
LAMBENT_WRITE_SCHEMAS=1 ctest --test-dir build -R test_shell_ipc
cmake --build build --target lambentctl_page
```

A QML scene can still have an `IpcTarget`. It has no lock class, so it is refused while the session is locked.

## Published appearance

Other programs follow the look of the shell. `AppearanceFeed` turns `AppearanceStore` into one `AppearanceSnapshot`
(plain data: the mode, the role map, the focus choice, the interface font, the text scale, the corner radius, the
density and the animations), and `AppearancePublisher` owns it. A snapshot is what is
saved: a step of a preview in the picker is not published, and Apply is. A change outside the picker, such as a
wallpaper palette from `PaletteGenerator` or a wallpaper that `lambentctl` sets, is published at once. A wallpaper
palette for the saved wallpaper that arrives during a preview is saved when the preview ends, and is published then.

**Apps of the suite** read the IPC target `appearance`. It is on the shell socket, and on a second socket that has
only this target: `$PHOSPHOR_APPEARANCE_SOCKET`, else `$XDG_RUNTIME_DIR/phosphor-appearance.sock`
(`IpcRouter::socketPathForApp("phosphor-appearance")`). `Theme` of Phosphor.Design reads that socket when
`Theme.followDesktop` is true.

| Member | What |
| --- | --- |
| `get()` | The appearance, as the object below. An empty object when the shell publishes nothing. |
| event `changed` | The same object, when it changed. An empty object when the shell shuts down. |

On the shell socket the target is `AppearanceControlTarget`, which also has the commands that change the appearance.
On the appearance socket it is `AppearanceIpcTarget`. Both live as long as the process.

```json
{"version": 1, "mode": "dark", "roles": {"primary": "#ff8ab4f8", "background": "#ff101418"}, "focusStop": -1,
 "uiFont": "Manrope", "textScale": 100, "cornerRadius": 18, "density": "comfortable", "animations": true}
```

- `mode` is `dark` or `light`, the mode of the roles.
- `roles` is the role map of `AppearanceStore.roles`, which the README of phosphor-theme lists. Each value is a color
  as `#aarrggbb`: 9 characters, lower case, sRGB, alpha first.
- `focusStop` is 0 to 3 for a spectrum stop, and -1 when the focus follows the theme.
- `uiFont` is the family of the interface font that the shell shows. When the user selected none, or one that is not
  installed, it is `Manrope`, the font that Phosphor.Design brings.
- `textScale` is the size of text in percent (`AppearanceStore` key `textScale`).
- `cornerRadius` is the radius of the bar in logical pixels (key `radius`).
- `density` is `comfortable` or `compact`.
- `animations` is `false` when the user turned the animations of the shell off (key `motion`).
- The last five fields are newer than the others. A reader must not need them.
- A change that adds a field or a role keeps `version` 1, and a reader ignores what it does not know. A change of
  what a field means is version 2. A reader that does not know the version uses its own colors.
- After a crash the shell sends nothing. A reader keeps the last colors and connects again when the shell is back.

**Other apps** read the settings portal. `SettingsPortal` implements `org.freedesktop.impl.portal.Settings`
(version 1) with two keys of `org.freedesktop.appearance`: `color-scheme` (1 for dark, 2 for light) and `accent-color`
(the `primary` role). The Phosphor session lists Lambent first for this interface in its `portals.conf`, and the other keys
come from the next backend.

- While the shell follows the system color scheme, it serves no `color-scheme`. `ColorModeController` reads that key
  through the portal, so it must not get the value of the shell itself. This holds from the moment the user chooses
  "follow system", also in a preview. The controller then reads the key again and gives the draft the mode of the
  system. When no other backend has the key, it sets the mode back and reports that. There are two exceptions:
  - A Discard or a Revert that brings back a saved "follow system" keeps it, also when no backend has the key.
  - When the frontend does not answer, or its owner goes, the controller keeps the saved choice and writes nothing.
    Its next read finishes the choice.
- While the shell has a mode of its own, a value that the controller reads can be its own. It then knows no mode of
  the system (`systemKnown` is false), and the panel claims none.
- A preview that drafts the other choice serves no `color-scheme` and announces nothing until Apply. A client keeps
  the value that it was told. A client that reads the key gets the value of the next backend. Another backend can
  also announce its value. A Discard then announces the saved value again.
- xdg-desktop-portal forwards the `SettingChanged` signal of every backend to its clients. When a key stops,
  `SettingsPortal` reads the value that now applies and announces it. It does so on Apply, not for a step of a
  preview, and also at a clean shutdown.
  When no backend has the key, it announces the value of a key that is not set: `color-scheme` 0 and an
  `accent-color` out of range.
- When another backend announces a key that Lambent serves, `SettingsPortal` announces its own value again. It
  answers 5 times a second at most, and once more after a burst, so that its value is the last one.
- The portal bus name goes on the bus after the shell QML has loaded, when the event loop starts. Until then, the
  frontend gets no answer from Lambent at once and asks the next backend. At a clean shutdown, only `Settings`
  answers while `SettingsPortal` announces the values that now apply.

**External apps and scripts** can read templates or the appearance socket. `AppearanceTemplateFanout` follows
`AppearancePublisher` and runs `TemplateFanout` off the UI thread when `~/.config/phosphor-works/templates.json`
exists. It also runs after each edit of that file. Worker runs serialize per instance and skip superseded commits. If
the manifest file is absent, fan-out does nothing. Preview edits stay unpublished until Apply.

## Rules for the code

- A surface uses the module dependencies it declares and the service models it receives. The composition root
  supplies the registries of the application and the actions that cross services. Tests bind fakes at those points.
- A delegate for one screen reads only context properties. `PerScreenPanels` and the popout transports make their
  objects in new contexts, so an id in `shell.qml` does not resolve in them.
- Surfaces share the appearance tokens and support Paper and Ember. A surface keeps no private copy of a palette.
  [visual-identity.md](visual-identity.md) gives the material rules.

## See also

- [visual-identity.md](visual-identity.md): the look of the shell and its appearance settings
- [`design/mockups-v3/`](design/mockups-v3/): the approved visual reference
- [workspace#31](https://git.phosphor-works.org/phosphor-works-archive/workspace/issues/31): verification on real hardware
