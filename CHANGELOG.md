<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Changelog

All notable changes to Lambent are documented in this file. The format is based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and Lambent follows
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- The desktop shows the files of the desktop folder and the trash as icons on the wallpaper of each monitor. Each icon
  keeps its place, also after a rename. (phosphorworks/workspace#287)
- The desktop cuts, copies and pastes files with Ctrl+X, Ctrl+C and Ctrl+V, and moves them to the trash. Cards show a copy
  that runs and what did not work, and a name that is taken gives a question. (phosphorworks/workspace#287)
- A right click on the desktop opens its menu. It makes folders, text files and files from the Templates folder, and it
  changes the view and the order of the icons. It also opens the desktop folder in the file manager and in a terminal.
  Ctrl+Z undoes the last action, and Ctrl+Shift+N makes a folder. (phosphorworks/workspace#287)
- A right click on the icons of the desktop opens their menu. It opens, cuts, copies, duplicates, renames and packs files,
  and it moves them to the trash. It opens a file with another app, shows it in the file manager, opens a terminal in a
  folder, makes a picture the wallpaper, and starts the actions of an app or pins it. Ctrl+D duplicates, Delete moves to
  the trash, and Ctrl+Shift+C copies the path. (phosphorworks/workspace#287)
- The desktop asks before an app link starts for the first time, and it shows the whole command. It asks for an app when
  none opens the type of a file, and tells when a disk has no trash. "Make a link" makes a link beside the icon.
  (phosphorworks/workspace#287)
- "Empty the trash" in the menu of the trash shows how many items it deletes, and their size, before it deletes them. A
  card names what stays. (phosphorworks/workspace#287)
- The user can drag the icons of the desktop onto a folder, onto the trash and to other programs, and files of other
  programs onto the desktop. Ctrl copies, and Shift moves. The menu pastes into a folder and moves several icons into a
  new folder. (phosphorworks/workspace#287)
- "Add to desktop" and "Remove from desktop" in the menu of an app in the launcher make a link to the app on the desktop
  and move it to the trash. (phosphorworks/workspace#287)
- "Link to an app" and "Link to a location" in the menu of the desktop make a link to an app, a web address or a folder.
  (phosphorworks/workspace#287)
- "Properties" in the menu of the icons, and Alt+Enter, show the kind, the size, the folder and the rights of the selected
  icons. For an app link, the dialog shows its command and allows it to start. (phosphorworks/workspace#287)
- `desktop.json` has the settings of the desktop icons: their size, their order, the previews, and what the desktop
  shows. `lambentctl call config.set desktop.iconSize large` changes one of them. (phosphorworks/workspace#287)
- Quick Settings has a tile for keep awake. While it is on, the session does not lock, turn the screen off or sleep by
  itself. The button of the tile opens a page with the times: 30 minutes, 1 hour, 2 hours, or until the user turns it
  off. The bar shows a cup while it is on. (phosphorworks/workspace#210)
- Do not disturb has a page in Quick Settings with the same times and "Until tomorrow", which is 06:00. The tile shows
  the end. The notification center tells that do not disturb is on, with a button that turns it off.
  (phosphorworks/workspace#211)
- Log out, Restart and Shut down in the power menu ask the apps first. When an app has unsaved work, or a program such as
  a package update blocks the shutdown, a message names it. The user can cancel or go on. The message has the text size
  of the user. `lambentctl call session.reboot true` and `session.powerOff` ask the apps too, and give `BLOCKED` with the
  ID of the app that holds them. (phosphorworks/workspace#206)
- When a program blocks Sleep or Hibernate, a notification names it. The power menu keeps its rows during a block. Before,
  it hid Sleep, Hibernate, Restart and Shut down on systemd 263. (phosphorworks/workspace#206)
- Restart and Shut down in the power menu of the lock screen ask the apps first too. A message then tells that an app has
  unsaved work, or that a program blocks the action. It has no names, because anybody can read the lock screen. The
  message has the text size of the user. The menu keeps its rows during a block. (phosphorworks/workspace#206)
- When the night light, dark mode or airplane mode cannot change from its tile in Quick Settings, a message in the panel
  tells the reason, such as a mistake in `nightlight.json`. A notification tells it when Quick Settings is closed.
- The Wi-Fi and Bluetooth tiles tell the reason too, and so do the icons of the bar for Wi-Fi, Bluetooth, airplane mode,
  the night light and do not disturb.
- When do not disturb cannot be saved, the shell tells it, because the change is lost at a restart.
- A notification that the shell did not do what the user asked for, such as "Could not sleep", also shows during do not
  disturb. The next one takes its place.
- The window map can rename a workspace: with the pen button, or with F2 on a workspace. Enter keeps the name, and Escape
  discards it. (phosphorworks/workspace#229)
- `lambentctl call audio.setVolume 40` and the other functions of `audio` read and change the volume, the microphone,
  the default devices and the sound of each app. They also work while the session is locked, except for the sound of an
  app. `audio.changed` tells each change of the default output and input. (phosphorworks/workspace#205)
- `audio.setInputVolume` and `audio.changeInputVolume` show the level of the microphone on the screen. `osd.show` has the
  kind `micLevel` for it. (phosphorworks/workspace#205)
- `lambentctl call media.playPause` and the other functions of `media` control the media players. `media.changed` tells
  each change without the track. A command without a player goes to the one that the media panel shows. While the
  session is locked, `media.status` leaves the track out. (phosphorworks/workspace#205)
- `lambentctl call brightness.set 40`, `brightness.change` and `brightness.list` read and change the light of the
  built-in display and the keyboard. `brightness.changed` tells each change. (phosphorworks/workspace#205)
- `lambentctl call nightlight.toggle` and the other functions of `nightlight` control the night light, its schedule, its
  times and its location. `nightlight.changed` tells each change, without the location.
  (phosphorworks/workspace#206)
- `lambentctl call powerprofile.set performance` and `powerprofile.cycle` choose the power profile, and answer when the
  service has it. `battery.status` prints the state of the battery. `powerprofile.changed` and `battery.changed` tell
  each change. (phosphorworks/workspace#206)
- `lambentctl call radios.setAirplaneMode true` and the other functions of `radios` turn Wi-Fi, Bluetooth and mobile
  data on and off. They answer when the radios have the new state. (phosphorworks/workspace#206)
- `lambentctl call network.connect SSID` connects to a Wi-Fi network that is saved or open. `network` also lists the
  networks and the saved connections, searches and disconnects. No function takes a password.
  (phosphorworks/workspace#206)
- `lambentctl call bluetooth.connect ADDRESS` connects a paired device. `bluetooth` also lists the devices, searches,
  disconnects, and trusts or removes a device. (phosphorworks/workspace#206)
- `lambentctl call panels.status` prints the open panel, its page and its monitor, and `panels.changed` tells each
  change. `panels.list` prints the panels and their pages. The panels of the network, Bluetooth, the sound, the battery,
  the media, the clock, the tray and the system metrics have an ID too. (phosphorworks/workspace#207)
- `lambentctl call bar.list` prints the widgets of each bar, and `bar.activate` takes the monitor. `dock.status` and
  `dock.changed` tell the state of the dock. `launcher.filters` prints the filters and the groups of emoji.
  (phosphorworks/workspace#207)
- The shell follows the edits of `appearance.json` at once. A value that is not valid keeps the value from before, and
  the other changes count. A file that cannot be read changes nothing. A notification tells the file and the reason.
  The shell does not take the file while the session is locked or Appearance is open. It takes it after that.
  (phosphorworks/workspace#207, phosphorworks/workspace#251)
- `lambentctl call config.set idle.battery.lockTimeoutSec 300` and the other functions of `config` read and change the
  idle times, the battery policy and the bell. `config.validate` and `config.diagnostics` print the mistakes in the
  settings files, and `config.changed` tells each change. (phosphorworks/workspace#207)
- `lambentctl call tray.list`, `tray.activate` and `tray.menu` reach the background apps in the tray, and `tray.changed`
  tells their number. `clipboard.show` opens the clipboard history, and `clipboard.clear true` removes it. No command
  prints a text of the clipboard. (phosphorworks/workspace#207)
- `lambentctl call shell.status` prints the version of the shell and what it is connected to, and `shell.reload` loads
  the scene again. (phosphorworks/workspace#207)
- The shell also follows the edits of `idle.json`, `power-policy.json`, `bell.json` and `notification-rules.json`, with
  the same notification for a mistake. While the shell runs, a wrong value keeps the value from before. It no longer
  gives the default or the nearest value that is possible.
  (phosphorworks/workspace#207, phosphorworks/workspace#251)
- The shell also follows the edits of `nightlight.json` and `templates.json`, with the same notification for a mistake.
  Before, an edit of the night light counted after the next start, and an edit of the templates with the next change of
  the colors. A wrong entry in `templates.json` is left out. (phosphorworks/workspace#251)
- `lambentctl call appearance.settings` and `appearance.setting` print the saved settings, and
  `appearance.settingsChanged` tells the names of those that changed. (phosphorworks/workspace#207)
- `lambentctl call appearance.setWallpaper` takes a monitor and a fit, and answers when the image is read.
  `appearance.clearWallpaper` goes back to the first wallpaper, and `appearance.wallpapers` lists the images.
  (phosphorworks/workspace#207)
- `lambentctl call appearance.presets`, `savePreset`, `removePreset`, `exportPreset` and `importPreset` manage the saved
  presets, and `applyPreset` takes them too. `appearance.resetBarLayout` puts the widgets of the bar back.
  (phosphorworks/workspace#207)
- `lambentctl call appearance.toggleColorMode` changes between dark and light. (phosphorworks/workspace#206)
- `lambentctl call idle.inhibit REASON` keeps the session awake until `idle.release`, or for some minutes.
  `idle.status` prints the idle times and what holds them, and `idle.changed` tells each change.
  (phosphorworks/workspace#206)
- `lambentctl call idle.setKeepAwake true 30` keeps the session awake for 30 minutes, and without a time until the user
  turns it off or the shell ends. `idle.toggleInhibit` turns the same switch on or off for a key. A script cannot end it
  with `idle.release`. (phosphorworks/workspace#210)
- `lambentctl call lock.status` prints the state of the lock, and `lock.lockedChanged` tells each change.
  (phosphorworks/workspace#206)
- `lambentctl call session.suspend`, `session.hibernate`, `session.logout true`, `session.reboot true` and
  `session.powerOff true` let the computer sleep, end the session, start the computer again and turn it off. An app can
  stop the logout. When a program blocks one of the others, the error gives its name if the program has one.
  (phosphorworks/workspace#206)
- On Phosphor, an app that keeps the session awake through the portal holds the idle time over the socket of Phosphor.
  The hold comes back when Phosphor starts again. `phosphorctl call session.inhibitors` prints the reason of each app.
  (phosphorworks/workspace#206)
- The bar, Quick Settings and the lock screen show the player that you select in the media panel.
  (phosphorworks/workspace#205)
- `man lambentctl` and [docs/lambentctl.md](docs/lambentctl.md) list each command, function and event of the shell, with
  the arguments, the errors and the exit codes. (phosphorworks/workspace#208)
- The Tab key completes the functions, arguments and values of `lambentctl` in bash, zsh and fish 4 or later. The CMake
  option `LAMBENT_ZSH_COMPLETION_DIR` sets the folder of the zsh script. (phosphorworks/workspace#208)
- `osd.show` takes `muted` and `output`, and `osd.showText` shows a line of text with an icon.
  (phosphorworks/workspace#205)
- A choice of the mode or the layout in the map panel turns the placement of the desktop on again. When
  the desktop cannot get the mode, a message near the choice tells why, for example "Tiling is off for this screen".
  This needs a placement host that has the call `assignments.choose`.
- The window map and the shortcut reference use the socket `phosphor-placement` of the placement host, not D-Bus. A host
  that has only the D-Bus service gives no map. (phosphorworks/workspace#200)
- `lambentctl schema` describes each function of the shell: its arguments with their values, its errors, and what it
  does while the session is locked. (phosphorworks/workspace#204)
- `lambentctl call panels.show`, `panels.toggle` and `panels.hide` open and close each panel by its ID, also on a page.
  `show` never closes a panel. (phosphorworks/workspace#204)
- The functions that open a surface take the monitor in `output`. (phosphorworks/workspace#204)
- `lambentctl call appearance.set KEY VALUE` changes each plain setting of the appearance. The error of a wrong value
  names the values that are possible. (phosphorworks/workspace#204)
- `lambentctl call notifications.send` takes an icon, an urgency, a timeout and the ID of a notification to replace.
  (phosphorworks/workspace#204)
- `lambentctl` lists, removes and brings back notifications, runs their actions, and sets do not disturb and the rules
  of the apps. `notifications.changed` tells each change, without the text of a notification.
  (phosphorworks/workspace#207)
- `notifications.rulesChanged` tells each change of the rules of the apps, with only their number. The schema now also
  marks the fields of `media.status` and `idle.status` that are absent while the session is locked.
  (phosphorworks/workspace#199)
- Each list of `lambentctl` that can change has an event: `outputsChanged`, `inputsChanged` and `streamsChanged` of
  `audio`, `media.playersChanged`, `bluetooth.devicesChanged`, `accessPointsChanged` and `connectionsChanged` of
  `network`, `notifications.listChanged`, `tray.listChanged`, `presetsChanged` and `wallpapersChanged` of `appearance`,
  and `config.diagnosticsChanged`. None of them has a field that an answer in a locked session leaves out.
  `lock.stateChanged` tells the step of the lock screen, and `media.changed` also has `canSeek`, `canGoNext` and
  `canGoPrevious`. The description of a query without an event tells the reason. (phosphorworks/workspace#199)
- `lambent --test-mode` adds the functions that only a test needs. (phosphorworks/workspace#204)
- The shell also publishes its interface font on the IPC target `appearance` (`uiFont`). The text scale, the corner
  radius, the density and the animations are there too. Afterglow draws its window chrome with that font.
- Do not disturb keeps its state when the shell or the computer restarts. The state is in
  `~/.local/state/phosphor-works/lambent/notifications.json`. `NotificationController` can also turn it on until a time
  (`setDoNotDisturbFor`, `setDoNotDisturbUntilTomorrow`, `doNotDisturbUntil`). The panels do not use the time yet.
  (phosphorworks/workspace#211)
- `WhatsNewController`, `WhatsNewPanel`, and `lambent/data/whatsnew.json` add release notes to the shell. After an
  upgrade, the shell shows a non-modal update toast with a "What is new" action. The narrow panel opens from the
  toast, the launcher actions list, or `lambentctl call panels.show whats-new`. (phosphorworks/workspace#60)
- `AppearanceTemplateFanout` gives the saved palette to other apps and scripts, without a wait in the shell. It renders
  the templates that `~/.config/phosphor-works/templates.json` names. A preview in Appearance writes no template.
  (phosphorworks/workspace#190)
- Appearance has a Color mode control (Dark, Light, Follow system), a page for the dock and the apps, and a control for
  each stored option of the bar. The Bar page shows the real bar and has a switch for each app in the tray. The window
  has the size of the design and opens on the Style page.
- "Gap between windows" in Appearance sets the gap of the compositor. `WindowGapController` keeps the setting and
  `innerGap` of its placement host the same. A preview shows on the desktop at once and is not saved, so it also goes
  when the shell stops. On a compositor without a placement host, the control does not show.
  (phosphorworks/workspace#200)
- `CompositorLive.windowFramesSettled` comes once after a window of Phosphor was moved or resized. The window map of the
  bar draws the floating windows from it.
- The notification popup shows the action buttons of a notification and runs the chosen action. Its time stops while
  the pointer is on it, and the notification does not expire then.
- The popup of a critical notification stays until the user acts on it, also when the app sets a time. A newer popup, a
  panel or the lock screen can cover it, and then it comes back. A time in a notification rule still applies.
- The warning for a critical battery goes when its countdown stops. The next countdown sends a new warning. When
  an app holds off the sleep or the sleep fails, the warning names no countdown. The countdown starts when the app ends.
- A critical notification shows its popup also while do not disturb is on, as in KDE and GNOME. Its popup stays when
  do not disturb comes on, and it shows after the lock screen. A notification rule that mutes the app also stops its
  critical popups. (phosphorworks/workspace#211)
- Small displays for the keyboard light, a change of the power profile and the start of a track.
- The launcher finds shell actions, such as "Lock the screen" and "Open quick settings".
- `SystemBellController` (`SystemBellRegistry`) and `SystemBellSurface` handle `xdg_system_bell_v1` bell events from
  Phosphor (`session.systemBell`). The controller loads `~/.config/phosphor-works/lambent/bell.json` and enforces a
  configurable minimum interval. It respects Do Not Disturb and reduced motion, plays non-blocking alerts, and shows a
  subtle visual cue. (phosphorworks/workspace#188)
- `PowerPolicyController` (`PowerPolicyRegistry`) and `IdleController` add daily-driver power management. `IdleController`
  adds screen dim and auto-suspend stages with separate AC and battery timeout profiles in
  `~/.config/phosphor-works/lambent/idle.json`. `PowerPolicyController` tracks UPower `OnBattery` state to switch active
  idle profiles live. Idle auto-suspend respects `InhibitPortal` suspend and idle inhibitors. On low or critical battery,
  `PowerPolicyController` warns once per discharge cycle with hysteresis. After a cancelable grace countdown at critical
  battery, it suspends or hibernates through `logind` while `SessionLockCoordinator` locks the session before sleep.
  (phosphorworks/workspace#182)
- `GlobalShortcutsPortal` upgrades `org.freedesktop.impl.portal.GlobalShortcuts` to version 2 with `ConfigureShortcuts`
  and `ShortcutsChanged`. The shell opens a modal `GlobalShortcutsDialog` in the Phosphor design language to record,
  clear, or reset session shortcuts with conflict detection. Saved changes update Phosphor shortcut sessions over IPC.
  Lambent installs `org.freedesktop.impl.portal.desktop.lambent.service` and sets `Type=dbus` in `lambent.service` so
  `xdg-desktop-portal` activates version 2 on demand. (phosphorworks/workspace#168)
- Other programs follow the colors of the shell. The IPC target `appearance` gives the saved appearance: the mode, the
  role map and the focus choice. It is on the shell socket (`lambentctl call appearance.get`, `lambentctl subscribe
  appearance.changed`). It is also on a read-only socket: `$PHOSPHOR_APPEARANCE_SOCKET`, else
  `$XDG_RUNTIME_DIR/phosphor-appearance.sock`. The apps of the suite read that socket through `Theme.followDesktop` of
  Phosphor.Design. A change goes out on Apply, not for each step of a preview.
- Lambent implements `org.freedesktop.impl.portal.Settings` with `color-scheme` and `accent-color`. GTK and Qt apps
  and browsers follow the mode, and an app that reads the accent follows the accent, where `portals.conf` lists `lambent` for
  `org.freedesktop.impl.portal.Settings`, as the Phosphor session does.
- `lambentctl call appearance.setWallpaper FILE` sets the wallpaper from an absolute path, and `appearance.setColorMode
  dark` (or `light`, `system`) sets the color mode, for a compositor bind. While Appearance is open, `appearance.apply`
  saves its preview and `appearance.discard` drops it.
- Lambent is its own repository. It was split out of PlasmaZones with its history, where it was the `phosphor-shell`
  tier, and builds against pinned commits of phosphor-libs and phosphor-shell-libs rather than in-tree copies.
- A Nix flake that builds Lambent and runs its tests, and CI on Arch, Fedora and Nix.
- Optional live Phosphor compositor IPC integration (`PhosphorLiveController`) connects over `PHOSPHOR_SOCKET`. When
  connected to Phosphor, it subscribes to `workspaces` and `windows` events and reads `workspaces.liveSnapshot()`.
- Bar `appstrip` widget (`AppStripWidget`), standalone `DockHost` layer surface, and `AppWindowsPanel` share one
  persisted `pinnedApps` list with the launcher and expose `dock` IPC commands.
- `FileChooserPortal` implements `org.freedesktop.impl.portal.FileChooser` (`OpenFile`, `SaveFile`, `SaveFiles`),
  portal `choices` (`a(ssa(ss)s)` / `a(ss)`), `parent_window` tracking, and `org.freedesktop.impl.portal.Request`
  (`Close`). Lambent installs `lambent.portal`, mounts `FilePickerSurface` with bookmarks, device eject and `saveFiles`
  conflict warnings, and exposes `filepicker` IPC commands.
- `LauncherController` registers `EmojiProvider` with the Unicode CLDR RGI catalog, category grid, fuzzy search and
  Fitzpatrick skin-tone cycling (`Alt+T`). It copies emoji through `ClipboardService` and saves recent picks and tone
  state in `~/.config/phosphor-works/lambent/emoji-state.json`. The launcher IPC target adds `launcher.open`,
  which opens them with the filter `emoji`.
- Notification rules editor in the Notification Center (`NotificationRulesRegistry`, persisted to
  `~/.config/phosphor-works/lambent/notification-rules.json`) lets each app suppress popups while keeping history
  or override popup duration.
- `IdleController` (`IdleRegistry`) configures `IdleService` stages from `~/.config/phosphor-works/lambent/idle.json`
  and controls display DPMS through `PhosphorWayland::OutputPowerManager` (`zwlr_output_power_manager_v1`), waking
  outputs on activity resume.
- `PhosphorLiveController` delegates overview toggles to Phosphor `effects.toggleOverview` and `effects.setOverview` and
  invokes `session.quit` for graceful logout. It also bridges Phosphor `binds.list` and `binds.reloaded` into the
  shortcut cheatsheet. (phosphorworks/workspace#151)
- `InhibitPortal` implements `org.freedesktop.impl.portal.Inhibit` alongside `FileChooserPortal` on a shared
  `PortalDesktopHost`, and `lambent.portal` advertises the interface. Idle inhibitions acquire reference-counted
  cookies on `IdleController` and forward to `org.freedesktop.ScreenSaver`. `SessionLockCoordinator.qml` forwards lock
  and logout transitions to active monitors. (phosphorworks/workspace#149)
- `PhosphorLiveController` forwards `iconName`, `appId`, `title`, and validated `frameGeometry` from Phosphor IPC into
  active `PlacementMap` instances for inactive-desktop previews. It also supplies live window metadata to
  `LauncherController`'s `WindowsProvider`. (phosphorworks/workspace#151)
- `GlobalShortcutsPortal` implements `org.freedesktop.impl.portal.GlobalShortcuts` v1 on `PortalDesktopHost`, and
  `lambent.portal` advertises it. It bridges `CreateSession`, `BindShortcuts`, `ListShortcuts`, and shortcut signals to
  Phosphor `shortcuts` IPC over `PHOSPHOR_SOCKET`. (phosphorworks/workspace#151)
- `ScreenshotPortal` implements `org.freedesktop.impl.portal.Screenshot` (`Screenshot` and `PickColor`) on
  `PortalDesktopHost` over `ext-image-copy-capture-v1`. `lambent.portal` advertises the interface.
  (phosphorworks/workspace#151)
- `ScreenCastPortal` implements `org.freedesktop.impl.portal.ScreenCast` v4 on `PortalDesktopHost`, capturing outputs
  and windows over `ext-image-copy-capture-v1` and publishing raw SHM video streams to PipeWire. `lambent.portal`
  advertises the interface. (phosphorworks/workspace#151)
- `bar.changed`, `clipboard.changed`, `filepicker.changed`, `globalshortcuts.changed` and `shell.changed` tell the new
  state of these targets. They have no name of an app and no text of the user. (phosphorworks/workspace#199)
- Facet has the first pages of Lambent: Bar, Dock and apps, Notifications, Lock screen and Night light, and the
  section When idle and the tab Battery on the page Session and power of Phosphor. They change the settings files of
  the shell, and the shell follows them. The five pages are below the heading Desktop. (phosphorworks/workspace#28,
  phosphorworks/workspace#57)

### Changed

- The button at the bottom right of Quick Settings is "Settings" and opens Facet. Before, it was "Appearance". A computer
  with no battery has the same button. (phosphorworks/workspace#28)
- A held Space, Return or Enter is one press on each button of the shell. Before, each repeat of the key pressed most
  buttons again. The buttons for the month before and after of the calendar go on while the user holds the key or the
  pointer.
- The launcher, the Bluetooth page, the file picker, the wallpapers, the palettes and the sound outputs in the menu of
  the volume icon sort names as a person expects: 2 comes before 10, and a letter with an accent is beside the plain
  one. Pictures that the user added sort by the name that they show. The connected Bluetooth devices come first.
- **Breaking:** in a Phosphor session, Lambent now always runs the idle times, also without a value in `idle.json`. So
  an idle computer now also dims and suspends. The two idle times of Phosphor run only while Lambent has no connection to
  it. This needs a Phosphor with `session.claimIdle`. With an older one, Phosphor keeps its times.
  (phosphorworks/workspace#28)
- New default idle times: plugged in, the screen dims after 5 minutes and the computer suspends after 15. On battery, the
  session locks after 5 minutes. (phosphorworks/workspace#28)
- The window map, mode selector and shortcut cheatsheet discover placement modes from the placement host at runtime.
  Mode-scoped compositor shortcuts keep their canonical placement mode in the cheatsheet, and invalid or reserved modes
  fall back to `general`. (phosphorworks/workspace#195)
- All texts and controls of the shell follow the text size of the user. Before, Quick Settings, the bar, the map of the
  windows and others kept their size.
- The menu that pins or unpins an app in the launcher has the look of the design. Before, it was a white box.
- In the light mode, the bar and its panels are almost opaque. A dark wallpaper made them gray, and a resting button was
  almost not visible. The dark mode and the wallpaper palette do not change. (phosphorworks/workspace#251)
- A screen reader reads the popup of a message of the system when it shows. It reads the full text, and only the title
  when the previews are hidden. Only a critical message interrupts the speech. (phosphorworks/workspace#251)
- The popup of a message of the system has the button "Read full message" when its text does not fit in three lines. The
  button opens the notification center with that message open. (phosphorworks/workspace#251)
- The popup of a message of the system keeps its full time, and the next popups wait for its end. At most three messages
  of the system and the newest popup of an app wait. A critical message still comes at once and keeps its place for at
  least the time of a normal popup. The message of the system that it covers returns after it.
  A critical popup of an app with a time from a rule also keeps its time and returns.
  (phosphorworks/workspace#251)
- The popup of a message of Lambent itself or of Phosphor, such as "Mistake in a settings file", shows up to three lines
  of its text. The process of the sender tells this, and not its name. (phosphorworks/workspace#251)
  The popup of an app, and of a message that `lambentctl call notifications.send` sends, keeps one line.
- The frames of the bar and the panels read their decoration from the socket of the placement host
  (`phosphor-placement`) and not over D-Bus. A shell that starts while the session is locked gets the decoration after
  the unlock. (phosphorworks/workspace#200)
- **Breaking:** the IPC targets `control-center`, `power`, `status-icons`, `whats-new` and `picker` are now `panels`
  with the IDs `quick-settings`, `power`, `status`, `whats-new` and `appearance`. `notify.toggle` and `notify.hide`
  are `panels` with the ID `notifications`, and `appearance.show` is `panels.show appearance`. Change the binds that
  call them. (phosphorworks/workspace#204)
- **Breaking:** `notify.send` is now `notifications.send`, and it returns `{id}`. (phosphorworks/workspace#204)
- **Breaking:** `appearance.set` replaces the functions of `appearance` and `dock` that set one setting, such as
  `appearance.edge` and `dock.iconSize`. `colorMode`, `palette`, `wallpaper`, `preset` and `widget` are now
  `setColorMode`, `setPalette`, `setWallpaper`, `applyPreset` and `moveWidget`. (phosphorworks/workspace#204)
- **Breaking:** `launcher.open` with the filter `emoji` replaces `launcher.showEmoji` and `launcher.toggleEmoji`.
  (phosphorworks/workspace#204)
- **Breaking:** while Appearance is open, each function that changes the appearance or a pin fails with `BUSY`. Before,
  it changed the preview. (phosphorworks/workspace#204)
- **Breaking:** `dashboard.show`, `dashboard.toggle` and `dashboard.hide` work only on Phosphor. On another compositor they
  fail with `NOT_SUPPORTED`, the window map has no button for the overview, and the shortcut reference does not list it.
- The window map of the bar shows a red dot on the front window of a tab group when a window behind it wants
  attention. (phosphorworks/phosphor-shell-libs#154)
- A surface that a key or a command opens goes to the focused monitor, not to the primary one. A toggle closes it on
  each monitor. (phosphorworks/workspace#204)
- When no window has the focus, such a surface opens on the monitor below the pointer. It needs a Phosphor that names
  that monitor. (phosphorworks/workspace#205)
- A function of `lambentctl` that does not do its work now fails with a code and a reason, and `lambentctl` exits with
  1. Before, many functions returned `false` or nothing, and the exit code was 0. A setter returns nothing when it
  works. `docs/RUN.md` lists the codes. (phosphorworks/workspace#204)
- While the session is locked, `lambentctl` can no longer change the settings, except for the color mode. Only the
  functions that `docs/RUN.md` lists still work. (phosphorworks/workspace#204)
- `globalshortcuts.setTrigger` and `globalshortcuts.save` exist only with `lambent --test-mode`, because they answer
  the dialog in place of the user. `filepicker.status` no longer gives the names of files, the title or the app.
  (phosphorworks/workspace#204)
- Lambent works with a Phosphor that keeps the binds and the window titles private while the session is locked. After
  the unlock, the shell reads the binds again, so a shell that starts behind the lock screen has them. The visual bell
  takes the title of the window from the window list, because `session.systemBell` no longer has it.
  (phosphorworks/workspace#201)
- The controls of the shell show the pointer, and a disabled control is at half opacity as a whole. A disabled control
  does not show the pointer. An empty check box has an edge.
- The keyboard and a screen reader can change the style of the visualizer in the media panel.
- With the colors of a wallpaper, the logo in the bar has the first color of the spectrum. Before, it was always cyan.
- The build needs CMake 3.24 or later, because the libraries need it.
- The window map of the bar has a new design: the screen in its real shape, the names of the windows, and a small
  picture of each workspace. It also shows the windows that float. A drag moves a window to a workspace, and the wheel
  moves the strip of a scrolling workspace.
- The notification center has one stack for each app, also over days, and no date headings. A notification that the user
  saw shows its popup again when it becomes critical.
- The shell shows Manrope and JetBrains Mono by default, from its own resources, so they need no installation. Before,
  it used the first installed font of a list. A font that the user selects in Appearance still wins, and each text
  follows a change at once.
- A percentage has no space before the sign, as in "58%". The pictures of the media panel, the notifications, the window
  map and the Appearance window have smooth corners. The popup of a notification shows its picture.
- The page of the status icons has the order, the words and the defaults of the design. A saved order or choice stays.
- The status icons show that do not disturb is on when the bar has no bell, or no room for it.
- The audio spectrum of the media panel captures desktop audio over PipeWire through
  `PhosphorAudio::PipeWireSpectrumProvider`. It no longer requires an external `cava` binary.
  (phosphorworks/workspace#191)
- The pages of Appearance follow the design language: settings rows, smaller cards, no slogans, and the Apply and Revert
  buttons only during a preview. Paper is a preset and no longer a material.
- Quick settings has eight tiles, two sliders and one battery row, and its pages are plain rows in the same panel. The
  dark mode and the airplane mode change with one press on their tile.
- The system numbers panel has one row for each resource, and its details open in the row. The tray panel has only the
  grid, and the menu of an app is a page of the panel. The settings of the readings, the tray and the status icons have
  short names and no slogans.
- The power menu lights a row only for the keyboard. A click on its chip opens it with no row lit.
- The launcher starts with the pinned apps and then the open windows.
- The notifications of one app are a stack that a press opens. The center has a title only for the days
  before today. A critical notification has its place in the order of time, and no stack hides it.
- The list of shortcuts has no workspace card.
- The display of a power profile shows its name only, and not the power source.
- The light mode reads each ground one role higher, as the dark mode does (phosphor-components#87,
  phosphor-shell-libs#83). The light grounds of the built-in palettes keep their colors. A saved light library palette,
  look or palette file of the first format moves to the new roles once, with the same colors. The light danger, success
  and warning have 4.5:1 on the window and the card, and so do the status colors of the picker preset "Light".
- The shell follows the wallpaper more closely. The wallpaper palette tints its grounds toward the key color of the
  picture, the dark grounds are one step lighter so that the hue shows, and the glass lets the wallpaper show through
  as far as the text stays readable over its lightest part. A dark picture with a little color gets a colored scheme,
  and a gray picture no longer gets a blue stop. The quick settings stand on the card, lighter than their drawer.
  (phosphorworks/phosphor-components#85, phosphorworks/phosphor-shell-libs#81)
- The tray gives a status item an activation token when the item asks for one (`ProvideXdgActivationToken`), shows a
  menu that the item replaces (`NewMenu`), and reads a window id of 32 bits. These come with the phosphor-shell-libs
  pin.
- `ScreenCastPortal` upgrades `org.freedesktop.impl.portal.ScreenCast` to version 6 and adds stable `mapping_id` and
  64-bit `pipewire-serial` stream properties. `ScreenshotPortal` upgrades `org.freedesktop.impl.portal.Screenshot` to
  version 3 with `AvailableTargets` and `target` handling for screen, window, area, and active window captures.
  `SettingsPortal` exposes `contrast` and `reduced-motion` under `org.freedesktop.appearance`. Settings portal clients
  call `ReadOne` first and fall back to `Read` only on `UnknownMethod`. (phosphorworks/workspace#169)
- The dark mode panel shows the mode of the system only while the shell follows the system. When no settings backend
  has a color scheme, "follow system" goes back to the mode before it, and the panel tells why. A Discard or a Revert
  that brings back a saved "follow system" keeps it. When the portal frontend does not answer, the saved choice
  stays, and the next read finishes the choice.
- Shell surfaces render theme and app icons with native `ThemeIcon` through `Qt6::Svg` instead of `KF6::Kirigami`.
  (phosphorworks/workspace#152)
- `CheatsheetSurface` passes live compositor `shellBindings` to `Cheatsheet`, so shell actions display their bound
  keycaps. The cheatsheet stays available when only compositor shell bindings exist. (phosphorworks/workspace#151)
- The brand is a part of the theme. The shell gives the roles of its appearance to Phosphor.Design, so every surface,
  the focus ring and the spectrum follow the palette. With a wallpaper palette, `PaletteGenerator` builds the roles
  in-process in the scheme type of the Scheme setting (auto by default). It does not require an external `matugen`
  binary. The Surface tint setting tints the grounds. The focus choice follows the theme by default, and glass keeps
  text contrast over a light or a dark wallpaper. (phosphorworks/workspace#190)
- An app that starts from the launcher, the dock or the bar gets an activation token of the compositor. With it, the
  window of the app can take the focus. When no token comes within 1.5 seconds, the app starts without one. Lambent looks
  for the program in another thread, so a disk that does not answer does not hold the shell. The launcher closes when the
  program is found, and it stays open when the program is missing. (phosphorworks/workspace#287)
- Notification actions ask the compositor for an xdg-activation token through phosphor-wayland, so the app that an
  action opens can take focus. When no token comes within 1.5 seconds, the action runs without one. A second click
  while the token is pending does nothing. The request names the app by the `desktop-entry` hint only when the hint
  is a desktop file ID. The build no longer needs KF6 WindowSystem.
- Shell bar and panels now use the unified `Phosphor.Design` `ShellBody` one-drawer host. Switching chips moves and
  resizes one drawer instead of opening separate popouts.
- Power, OSD, and arrival notifications now open from their chips in the bar drawer.
- `BarController` removes standalone `network`, `bluetooth`, `audio`, and `battery` widget registrations in favor of
  the unified status chip, and adds `compositor` for live compositor status.
- **Breaking:** Lambent's IPC socket is `$LAMBENT_SOCKET`, or `$XDG_RUNTIME_DIR/lambent.sock`. The name `phosphor.sock`
  and `PHOSPHOR_SOCKET` belong to the Phosphor compositor. Binds and scripts call `lambentctl call ...`.
  (phosphor-works-archive/workspace#76)
- `lambentctl` is the command-line client of Lambent's socket, with the subcommands `call`, `list`, `schema`,
  `subscribe` and `batch`. `lambentctl <target> <fn> [value...]` is the short form of `call`. It is built on
  phosphor-ipc's `PhosphorIpcCli`. The name `phosphorctl` belongs to the compositor. It exits with 0 for success, 1 for
  an error, 2 for a usage error, 3 when it has no connection to the shell and 4 when no answer comes in time.
  (phosphor-works-archive/workspace#76)
- The IPC router accepts at most 64 connections at once. (phosphor-works-archive/workspace#36)
- The bundled shell QML module is `Lambent.Shell`, at `qrc:/qt/qml/Lambent/Shell/`.
- The application's sources are in `lambent/`, and the Nix package in `packaging/nix/`.
- Lambent no longer assumes KWin. It needs a Wayland compositor with wlr-layer-shell, and reads window placement from
  any host of the `org.phosphor_works.Placement` D-Bus API.
- The nested test session is a headless labwc or sway compositor with its own session bus and runtime dir, and takes
  screenshots with grim. It no longer needs a PlasmaZones checkout.

- The surface decoration packs come from phosphor-shader-packs (formerly phosphor-surface-packs) and install to
  `share/phosphor-works/shaders/surface`, shared with the suite's other apps. They were PlasmaZones' before.
- Lambent keeps its files in its own folder of the suite, beside the other Phosphor apps' files:
  `~/.config/phosphor-works/lambent/` for the shell tree, appearance, wallpapers, night light and launcher pins,
  `~/.local/share/phosphor-works/lambent/` for the appearance library, and `share/phosphor-works/lambent/` for the
  installed shell tree. Saved shader presets go in the suite's shared `~/.local/share/phosphor-works/shaders/presets/`.

- Blur behind the bar, popouts and other glass surfaces uses the standard ext-background-effect-v1 protocol, so
  any compositor that offers it blurs them.
- Night light warms the screen through the standard wlr-gamma-control protocol rather than KWin's Night Light, and
  keeps its settings in `~/.config/phosphor-works/lambent/nightlight.json`. The sunset schedule needs a latitude and
  longitude saved there, and until one is set the quick settings say a location is needed.
- Lambent keeps its copy of the Phosphor libraries that it uses in its own folder: the shared libraries and their
  Wayland plugin in `lib/phosphor-works/lambent`, and the notices of the code they compile in, in
  `share/licenses/lambent`. It installs nothing in the system library folder, Qt's plugin and QML folders or the
  header folder, so it installs beside the other Phosphor apps, each with the library versions it was built with.

- Lambent needs Qt 6.11 or later. Every distribution that it supports has Qt 6.11 or newer.
- `ShellMotion` reads the standard freedesktop `org.freedesktop.appearance` `reduced-motion` portal key alongside
  `org.gnome.desktop.interface` `enable-animations`, and no longer queries `org.kde.kdeglobals.KDE`.
- The desktop entry uses the standard freedesktop `StartupNotify=false` key instead of `X-KDE-StartupNotify=false`.
- The fallback icon theme uses standard freedesktop `hicolor` instead of `breeze`.

### Removed

- The IPC function `cheatsheet.toggleForScreen`. Use `cheatsheet.toggle` with the name of the monitor. An older Phosphor
  or PlasmaZones shows its own sheet of the shortcuts with this version. (phosphorworks/workspace#199)
- The D-Bus service `org.phosphor_works.Appearance`. `lambentctl subscribe appearance.changed` and the socket
  `phosphor-appearance.sock` give the same colors. (phosphorworks/workspace#207)
- The section "All shortcuts" of the shortcut list. Each shortcut is in one of the other sections, and the search still
  looks in all of them.
- The decoration paths `shell.phosphor.osd` and `shell.phosphor.notification`. The drawer of the bar draws both, so the
  paths had no effect. A configuration that has them still loads.
- The overview of Lambent. Phosphor has the only overview.
- The IPC function `appearance.presentation` and its setting. The design has one overview.
- The text "PHOSPHOR" and "your windows, in place" on the default wallpaper.
- "Surface effects" and "Match desktop windows" in Appearance, which had no effect.
- The `KF6::Kirigami` dependency from Lambent and its CI and Nix packages. (phosphorworks/workspace#152)
- Unused engine-placed pane code (`PanePopoutTransport` and `PaneRules`) and the `phosphor-engine-libs` dependency.
  (phosphorworks/workspace#145)
- Eleven unused shell QML files (`TopPanel`, `Taskbar`, `PanelPopupHost`, `PanelPopup`, `MenuContent`,
  `CalendarContent`, `MprisContent`, `MprisWidget`, `MprisPlayerState`, `TrayMenuPopup`, and `SettingsWindow`).
  (phosphorworks/workspace#62)
- The registration of the old volume, brightness, keyboard light, microphone and Caps Lock displays, which the shell did
  not draw. The binary no longer contains the `Phosphor.OSD` module, so a `shell.qml` of your own cannot import it.
- The unused `IdleTile` registration from `ControlCenterController`. (phosphorworks/workspace#62)
- The "Match desktop windows" style, which wrote KWin's window decoration and PlasmaZones' gaps.
- The touchpad gesture relay from the KWin effect. Bind the compositor's gestures to `lambentctl call launcher.toggle`
  instead.

### Fixed

- The panel "What is new" scrolls with Up, Down, Page Up and Page Down as soon as it opens.
  (phosphorworks/workspace#448)
- The dock, the "Sign in" button of a network and the release notes open an address with no wait, and the new window gets
  the focus. Before, the shell could stop for up to 25 s while the desktop portal started. A card tells when nothing opens.
  (phosphorworks/workspace#424)
- A translation can give each count and each spoken percent of the bar, the lock screen and the dashboard the plural form
  of its language. (phosphorworks/workspace#388)
- Lambent quits in order when the terminal that started it closes. Before, SIGHUP ended it at once. Under `nohup` it
  still goes on. One SIGTERM or SIGINT then ends an exit that hangs, whatever signal asked for the exit.
  (phosphorworks/workspace#287)
- The inner edge of a round border that a decoration pack draws is smooth. Before, the background showed through it.
  (phosphorworks/workspace#363)
- The grain of the decoration pack Glass looks the same on each graphics driver. (phosphorworks/workspace#365)
- The calendar names the months and the days in the language of the user. Before, they were always in English. The year
  comes first in the languages that write it so, such as Japanese. (phosphorworks/workspace#358,
  phosphorworks/workspace#373)
- The tooltip of the clock has the right date west of UTC. Before, it showed the day before.
  (phosphorworks/workspace#357)
- The pages of Lambent in the settings have their icons in the sidebar.
- A Qt program that Lambent starts, such as from the launcher or the dock, opens. Before, it got
  `QT_WAYLAND_SHELL_INTEGRATION=phosphorwayland` from Lambent, and it stopped at once or used X11.
- A `polkitd` that does not answer no longer stops the start of Lambent. When Lambent cannot become the agent for the
  password dialog, it tries again at once when a new `polkitd` starts. Without one, it tries again after 5 s and then
  less often, at least every 5 minutes.
- Lambent no longer stops for some seconds when it reads a large text that it copied itself, and the text is complete.
  Before, the part after 64 KiB could be lost.
- Return and Enter press each button that has the keyboard focus. Before, only Space pressed some of them.
- A change in a list no longer takes the keyboard focus from its row. When the row goes away, the next one gets the focus.
  This now applies to the other lists of the bar, the launcher and the notifications too, to the lists of the Appearance
  pages and to the power menu of the lock screen.
- A tray app that does not answer no longer stops the shell. Its icon shows when the app answers.
- When Lambent takes over the tray from a different shell, an app that waits for a tray, such as Chromium, shows its
  icon.
- A new notification no longer takes the keyboard focus from the button that has it in the notification center.
- "Undo" in a full notification list no longer leaves a notification open for its app when the list drops it.
- The first Tab in an open panel of the bar goes to the first control of the panel. In the quick settings, the
  notifications, the calendar and the media panel, it went to the bar.
- The media panel takes the keyboard when it opens, as the other panels of the bar do. Escape closes it, and Tab goes to
  its controls. Before, the keys went to the window behind it.
- The sound of the bell no longer writes a Qt warning to the log each time.
- The default wallpaper shows after an install. The installed shell had no picture files, so a desktop without a
  wallpaper of the user stayed plain dark.
- Return in the field for a new folder of the file picker only makes the folder. Before, it could also answer the picker.
  A held key that opens a folder no longer also chooses it, and a held Escape no longer closes the field and the picker.
- A held Escape is one press in each window of the shell. Before, its repeats could close more than one thing.
- At the start of UPower, a battery that is there no longer looks missing for a moment.
- A scan on the Bluetooth or Wi-Fi page no longer takes the keyboard focus from its row. When the row goes away, the next
  one gets the focus.
- The Sound, Bluetooth, Battery and Wi-Fi pages sort their devices and apps by name, so 2 comes before 10. Wi-Fi networks
  sort by name only when their signal is the same.
- Some icons of an icon theme, such as the large trash of Adwaita, no longer have a black ground.
- In a Phosphor that is a window of another session, the shell no longer lets the computer sleep at a critical battery.
  It still warns the user. (phosphorworks/workspace#28)
- `network.changed` also comes when the Wi-Fi network, the cable or the mobile connection changes. It has the state of
  `network.status` without the name of the network. (phosphorworks/workspace#199)
- `network.changed`, `bluetooth.changed` and `idle.changed` come once more after the unlock, when an answer left out a
  name or a reason while the session was locked. (phosphorworks/workspace#199)
- Undo no longer brings a password back after the authentication dialog or the Wi-Fi page cleared its field, or the code
  of a Bluetooth device. That code also no longer goes to the accessibility bus as a whole when the page changes.
- The Return key no longer accepts the pairing of a Bluetooth device from the hidden field of its PIN. Before, a key that
  stayed down after the PIN also answered the next question of the device.
- A right-click in a text field of the shell opens the text menu of the design, with Undo, Redo, Cut, Copy, Paste, Delete
  and Select all. Before, it opened the menu of Qt or no menu. The menu closes at once when its panel starts to close.
- The window map also uses an answer that the compositor gives after more than 5 seconds. Before, it showed no windows
  until the next connection. (phosphorworks/workspace#200)
- A Bluetooth adapter that the user plugs in during airplane mode stays on after it, when the user turned Bluetooth on.
  After Bluetooth off, it goes off again when its service turns it on by itself.
- The end of airplane mode no longer waits 10 seconds and fails when a Bluetooth adapter comes on during it.
- When airplane mode fails and the user then changes a radio, the way back keeps that choice.
- When the network service starts during airplane mode with its radio on, the other radios can still go back on.
- An answer of a radio that comes after airplane mode failed no longer counts as a choice of the user.
- Airplane mode stays on when a Bluetooth adapter comes on by itself after it appears. The adapter goes off again, and
  a new one is on after airplane mode.
- A Bluetooth adapter that was away when airplane mode ended gets its state from before when it comes back.
- During do not disturb, an update that makes a critical notification normal takes its popup away.
- `lambentctl call panels.status` names the monitor of the open shortcut sheet. Before, the name was empty.
- The Wallpaper page of Quick Settings shows the wallpaper of its own monitor, and "Choose wallpaper" opens that monitor.
  Before, it always showed the shared one.
- A change of a setting or of the night light does not write over an empty file. It is refused, and the error names the
  file. Before, every other setting of that file went to its default. (phosphorworks/workspace#251)
- Appearance no longer tells the background apps that there is a tray when the bar has none. An app that finds a tray can
  close its window and leave nothing to open it again. (phosphorworks/workspace#207)
- `lambentctl call notifications.invoke` and `tray.activate` bring the window of the app to the front, as a click does.
  Before, a window that was open behind another one only asked for attention. It needs the function
  `windows.createActivationToken` of Phosphor. (phosphorworks/workspace#207)
- A change of the night light that cannot be saved changes nothing, and the Night light page of Quick Settings shows the
  reason. Before, the change was gone after the next start. (phosphorworks/workspace#206)
- A pause of the night light also ends when the user changes from the manual schedule to another one: at the next change
  of that schedule. (phosphorworks/workspace#206)
- A `nightlight.json` with a mistake stays as it is. Before, the next change in Quick Settings replaced it. A change
  writes only its own setting into the file, so what the user wrote there stays. (phosphorworks/workspace#206)
- The notice about settings that were not valid at the start stays until the user applies a change in Appearance. The
  answer of the system to "follow system" cleared it.
- A change of the volume keeps the balance between the left and the right channel, also over 0.
  (phosphorworks/workspace#205)
- A subscription to `appearance.changed` stays when the shell reloads, for example after a change of the bar edge.
  (phosphorworks/workspace#204)
- `dock.pin` and `dock.unpin` refuse an app that the shell does not know. (phosphorworks/workspace#204)
- A lock request during the unlock fade locks the session again, and the lock screen then comes back. Before, the shell
  dropped the request. When the computer went to sleep during the fade, the new lock had no lock screen.
  (phosphorworks/workspace#204)
- A reload of the shell waits while the session is locked, and runs after the unlock. Before, a change of the bar edge
  just before a lock left a black screen with no password field. Nobody could unlock the session.
- The small preview of a scrolling workspace has no frame that cuts through a window.
- On a compositor that gives no list of workspaces, the window map shows no workspace parts.
- A lock request during the check of a password is no longer lost. When the password is right, the session locks again.
  Sleep during the check or during the unlock fade does the same when the session locks before sleep. Before, the
  session stayed unlocked, or the computer went to sleep unlocked.
- Sleep waits for a lock that you asked for, also when the compositor does not lock before sleep.
- A display or a toast no longer closes the window map or the More menu of the bar. Before, the map closed when a media
  player started or a track changed.
- The window map selects the focused window when it opens. With many workspaces, the row of the workspaces shows the
  whole focus ring at its edge.
- A screen reader can move the sliders of the shell, such as the volume and the position of the media panel. Before, a
  slider moved and nothing else changed.
- A slider for the volume, the brightness or the media position keeps the last value of the user while the device is late.
  It goes back when the device refuses the value or gives no answer. A new sound device or display ends a drag.
- After a reload of the shell, the title of a window that was open before the reload stays current.
- The shell tells the window map which window has the focus. Before, the map marked the first window of a workspace in
  snapping mode.
- A screen reader can read the shell. Before, the start of the shell took the windows of the bar, its panels and the
  lock screen away from it.
- The position slider of the media panel tells a screen reader the correct time when the panel opens.
- The lock screen covers each monitor. With two monitors, both lock surfaces went to one of them. The compositor then ended
  Lambent, and the session stayed locked with no lock screen.
- The launcher shows an action of the shell above the emoji of the same name. The query "lock" showed only emoji in the
  first rows, and not "Lock the screen".
- The bar "Previewing your desktop" has no line of four colors at the top. The design shows that line only on the edge
  of the shell body.
- The desktop behind the file picker, the dialog for global shortcuts, the shortcut list and the password dialog has the
  shade of the design in both color modes. Before, the file picker had a darker one, and the shortcut list made the desktop
  lighter in the light mode.
- An icon that leaves its color to the desktop has the text color of the shell in the launcher, the window map and the
  tray. Before, a small folder icon could be white on a white surface.
- A panel shows its scroll bar only when its content is taller than the panel.
- To open Appearance no longer changes the wallpaper of a user who chose none.
- The default wallpaper shows with a palette from the list. The shell looked for a picture that does not exist.
- The desktop preview of Appearance shows the default wallpaper for a user who chose none. It was empty.
- The desktop preview of the appearance page starts at the bar for each "Screen inset". It used the space of one fixed
  distance, so a bar far from the edge covered the start of the preview.
- Quick settings shows no battery on a computer with none, and airplane mode and the power profiles are dim when their
  service is not available. The wallpaper page shows the default picture when the user has chosen none.
- The OSD, the arrival toasts and the drawers of the bar show over a fullscreen window. There, the OSD and the toasts use
  a surface of their own on the Overlay layer, so they show alone and the bar stays hidden. The bar rises to the
  Overlay layer only while it shows a panel that the user opened, and it keeps its exclusive zone, so no window moves.
  At rest it stays on the Top layer, under fullscreen windows.
- An arrival toast that an OSD covers, such as the volume indicator, returns for the rest of its time after the OSD.
  An update of its notification waits for the end of the OSD. Before, the toast and its notification were lost.
- Small texts of the shell, such as those of the workspace map, the shortcut list and the lock screen, have weight 500
  and no longer 400.
- The tooltips of the calendar and the notifications look like the other tooltips. They were white boxes with a black
  border.
- An open notification popup follows "Notification previews" at once. A critical popup has no time limit, and it kept
  its text and its buttons on the screen after the user turned the previews off.
- `SessionLockCoordinator.qml` coordinates `PrepareForSleep` with Phosphor `SessionManager` to prevent duplicate
  sleep lock attempts and falls back to logind `terminateSession()` outside Phosphor or when `session.quit` fails.
- Polkit output targeting replaces the missing `WindowTracking.findWindowByPid` lookup with
  `PolkitController::findWindowByPid`, matching requester PID ancestry, compositor windows, and foreign toplevels.
- `LauncherController` connects `AppsProvider` to `WindowsProvider` so open windows resolve desktop entry icons in the
  launcher.
- With a Qt before 6.12.2, Lambent turns off the incremental garbage collector of the QML engine
  (`QV4_GC_TIMELIMIT=0`). That Qt can destroy the QML wrapper of an object that is still in use (QTBUG-152364). The
  properties and functions of the object then read as undefined. The apps and commands that Lambent starts do not get
  this setting. A number that you set in `QV4_GC_TIMELIMIT` stays.
- A configure tries the download of CPM.cmake again after a network fault, and the fetch script
  (`-DPHOSPHOR_DEPS_FETCH=<dir>`) does the same for each archive. Each makes three tries at most. A 404 or a wrong
  hash still stops it at once.
