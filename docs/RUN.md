<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Run Lambent

This page tells how to start the shell and control it with `lambentctl`. It also tells how to bind shortcuts and
gestures in the compositor. Read it after you install Lambent.

## Start the shell

Lambent installs a systemd user unit. To start the shell, enable the unit in the session of the compositor that
Lambent draws the shell for:

```sh
systemctl --user enable --now lambent.service
```

## Control the shell

`lambentctl` controls a running shell through its IPC socket (`lambentctl list`, `lambentctl call <target>.<fn>`).
The page [lambentctl.md](lambentctl.md) and `man lambentctl` list each function, with its arguments and errors.
In bash, zsh and fish 4 or later, the Tab key completes the functions, arguments and values of the running Lambent.

| Subcommand | What it does |
| --- | --- |
| `call <target>.<fn> [value...]` | Calls a function on a target and prints the return value. `lambentctl <target> <fn> [value...]` does the same |
| `list` | Prints the id of each registered target. `list --all` prints each function with its arguments |
| `help <target>`, `help <target>.<fn>` | Describes a target, a function or an event |
| `schema <target>` | Prints the JSON Schema of a target |
| `subscribe <target>.<signal>` | Prints the JSON events of a signal until you push Ctrl+C |
| `batch` | Reads one call from each line of its input and makes them on one connection |
| `completion bash`, `completion zsh`, `completion fish` | Prints the script that completes `lambentctl` in the shell. The packages install it |

The exit code tells a script what happened:

| Exit code | Meaning |
| --- | --- |
| `0` | Success |
| `1` | An error from the shell, or another failure |
| `2` | A usage error |
| `3` | No connection to the shell. No call went out, so a script can safely do something else |
| `4` | No answer in time. The call can still run |

Lambent binds `$LAMBENT_SOCKET`, or `$XDG_RUNTIME_DIR/lambent.sock` when that variable is not set.
`lambentctl` finds the socket in the same order. The `--socket` option overrides both.

### Panels

Each command opens a surface on the focused monitor. To choose another monitor, give its name in the argument `output`,
such as `--arg output=DP-1`. `show` leaves an open surface open, `toggle` closes it, and `hide` only closes.

| Command | What it does |
| --- | --- |
| `lambentctl call panels.toggle power` | Opens or closes a panel. The panels are `quick-settings`, `power`, `status`, `whats-new`, `notifications`, `network`, `bluetooth`, `audio`, `battery`, `media`, `clock`, `tray`, `systemmetrics` and `appearance` |
| `lambentctl call panels.show quick-settings audio` | Opens a page of a panel. `quick-settings` has the pages `network`, `bluetooth`, `audio`, `microphone`, `nightlight`, `power`, `airplane`, `darkmode`, `wallpaper`, `battery`, `focus` and `awake`. `status` has `settings`, `overflow` and the ID of each status icon |
| `lambentctl call panels.hide` | Closes the open panel and Appearance. With an ID, it closes only that panel. Appearance with changes that are not saved asks first. `notifications` also closes each popup |
| `lambentctl call panels.list` | Prints the panels with their pages |
| `lambentctl call panels.status` | Prints the open panel, its page and its monitor. `launcher`, `cheatsheet` and `dashboard` count too. `lambentctl subscribe panels.changed` follows them |
| `lambentctl call launcher.toggle` | Opens or closes the launcher |
| `lambentctl call launcher.open --arg filter=emoji` | Opens the launcher with a search: `query`, `filter` and `category` |
| `lambentctl call launcher.filters` | Prints the values of `filter` and `category` |
| `lambentctl call bar.list` | Prints the widgets of each bar, with the region and the place in it |
| `lambentctl call bar.activate clock` | Activates a widget of the bar, as a click on it does |
| `lambentctl call dock.status` | Prints if the dock shows, its edge and the pinned apps |
| `lambentctl call dashboard.toggle` | Opens or closes the overview of Phosphor, on every monitor. Another compositor has no overview, and the command fails |
| `lambentctl call cheatsheet.toggle` | Opens or closes the sheet of the shortcuts |

The focused monitor is the one with the focused window. When no window has the focus, it is the one below the pointer,
which Phosphor names. With an older Phosphor or another compositor, it is the last monitor that had a focused window, or
else the primary one.

### Notifications

`lambentctl call notifications.send "Build" "done"` sends a notification and prints `{"id": N}`. With
`--field id`, it prints only the number. `options` is a JSON object
with `icon`, `urgency` (`low`, `normal` or `critical`), `timeout` (milliseconds, 0 for no limit) and `replacesId`:

```sh
lambentctl call notifications.send "Build" "failed" '{"urgency": "critical", "icon": "dialog-error"}'
```

| Command | What it does |
| --- | --- |
| `lambentctl call notifications.list` | Lists the notifications, the newest one first. The argument is the maximum number, from 1 to 50. Without it, the maximum is 20 |
| `lambentctl call notifications.dismiss ID` | Removes one notification. `notifications.dismissLatest` removes the newest one |
| `lambentctl call notifications.clear` | Removes each notification. `notifications.undoClear` brings back what the last command removed |
| `lambentctl call notifications.markAllRead` | Marks each notification as read |
| `lambentctl call notifications.invoke ID` | Runs the action `default`, which opens the notification in most apps. A second argument is the key of another action |
| `lambentctl call notifications.setDoNotDisturb true 45` | Turns do not disturb on for 45 minutes. The maximum is 1440 minutes. Without the minutes, it has no end. `false` turns it off |
| `lambentctl call notifications.toggleDoNotDisturb` | Turns do not disturb off, or on with no end |
| `lambentctl call notifications.setRule APP true` | Shows no popup of an app. `APP` is the `app` of `notifications.list`. The third argument is the time of its popup, from 0 to 3600000 milliseconds. 0 is no limit, and -1 is the time that the app sets. `notifications.rules` lists the rules, and `notifications.removeRule APP` removes one |
| `lambentctl call notifications.status` | Prints the number of notifications, how many are not read, and do not disturb with its end |
| `lambentctl subscribe notifications.changed` | Prints each change of that state. It does not tell the text of a notification |
| `lambentctl subscribe notifications.rulesChanged` | Prints the number of the rules at each change of a rule. It does not tell the apps |
| `lambentctl subscribe notifications.listChanged` | Prints the number of the notifications and of those that are not read at each change of the list. It does not tell their text |

### Sound

| Command | What it does |
| --- | --- |
| `lambentctl call audio.status` | Prints the default output and the default input, each with its name, its volume in percent and `muted` |
| `lambentctl call audio.setVolume 40` | Sets the volume of the default output, from 0 to 100 |
| `lambentctl call audio.changeVolume -- -5` | Changes the volume by a step. It stops at 0 and 100. A step up keeps a volume that is above 100 |
| `lambentctl call audio.toggleMuted` | Turns the sound off, or on again. `audio.setMuted true` turns it off |
| `lambentctl call audio.setInputVolume 60` | The same for the microphone, with `changeInputVolume`, `setInputMuted` and `toggleInputMuted` |
| `lambentctl call audio.outputs` | Lists the outputs. `audio.setOutput ID` chooses one. `audio.inputs` and `audio.setInput` are for the microphone |
| `lambentctl call audio.streams` | Lists the sound of each app. `audio.setStreamVolume`, `setStreamMuted` and `setStreamOutput` change it |
| `lambentctl subscribe audio.changed` | Prints each change of the default output and input |
| `lambentctl subscribe audio.outputsChanged` | Prints the IDs of the outputs at each change of the list, and which one is the default. `audio.inputsChanged` is for the microphones |
| `lambentctl subscribe audio.streamsChanged` | Prints the volume of each sound at each change. It does not tell the app |

A volume is `null` until the audio service tells it. Each command that sets something prints the new state. The commands
for the volume and the microphone also show it on the screen for a short time, as a key does. For a silent script, add
`--arg showOsd=false`.

### Night light and power

| Command | What it does |
| --- | --- |
| `lambentctl call nightlight.toggle` | Turns the night light on or off. `nightlight.setEnabled true` turns it on |
| `lambentctl call nightlight.setPaused true` | Pauses the night light. With a schedule, the pause ends at the next change |
| `lambentctl call nightlight.setTemperature 3400` | Sets the color temperature of the night, from 1000 to 6500 kelvin. A lower one is warmer |
| `lambentctl call nightlight.setTimes 06:30 21:00` | Sets the end and the start of the night, and chooses the schedule `custom` |
| `lambentctl call nightlight.setSchedule automatic` | Follows sunset and sunrise. It needs a location. `manual` runs the night light while it is on, and `custom` between two times |
| `lambentctl call nightlight.setLocation 52.5 13.4` | Sets the latitude and the longitude for `automatic`. No command prints them |
| `lambentctl call powerprofile.set performance` | Chooses a power profile: `power-saver`, `balanced` or `performance`. `powerprofile.cycle` chooses the next one |
| `lambentctl call battery.status` | Prints the charge in percent, the time that is left in seconds and the warning of the shell |
| `lambentctl call appearance.toggleColorMode` | Changes between dark and light |

`nightlight.status` and `powerprofile.status` print the state. `lambentctl subscribe nightlight.changed` prints each
change, and `powerprofile` and `battery` have the same event. All of these commands also work while the session is
locked. A negative number needs `--` before the values, such as `nightlight.setLocation -- -33.9 18.4`.

### Radios, network and Bluetooth

Some of these commands can end a remote session, or disconnect a Bluetooth keyboard. Each command answers when the
change is done, or with an error.

| Command | What it does |
| --- | --- |
| `lambentctl call radios.setAirplaneMode true` | Turns each radio off. `false` sets each one as it was before |
| `lambentctl call radios.setWifi false` | Turns Wi-Fi off. `radios.setBluetooth` and `radios.setWwan` do the same for Bluetooth and mobile data |
| `lambentctl call radios.restore` | Sets the radios as they were before airplane mode, also after a change that failed |
| `lambentctl call network.accessPoints` | Lists the Wi-Fi networks. `network.scan` searches first |
| `lambentctl subscribe network.accessPointsChanged` | Prints the networks at each change, without their names. A change of the signal strength alone prints nothing |
| `lambentctl subscribe network.connectionsChanged` | Prints the number of the saved connections when one of them changes, or a device starts or ends a connection. The start or the end of a VPN connection alone prints nothing |
| `lambentctl call network.connections` | Lists the saved connections of NetworkManager |
| `lambentctl call network.connect SSID` | Connects to a Wi-Fi network that is saved or open. For another one, use the network panel. No command takes a password |
| `lambentctl call network.disconnect` | Disconnects Wi-Fi. The computer joins no network by itself until you connect one |
| `lambentctl call bluetooth.devices` | Lists the Bluetooth devices. `bluetooth.scan 20` searches for 20 seconds first |
| `lambentctl subscribe bluetooth.devicesChanged` | Prints the devices at each change, without their names and addresses |
| `lambentctl call bluetooth.connect ADDRESS` | Connects a paired device. Pair a new one in the Bluetooth panel. `bluetooth.disconnect` disconnects it |
| `lambentctl call bluetooth.setTrusted ADDRESS true` | Lets a device connect by itself |
| `lambentctl call bluetooth.forget ADDRESS true` | Removes a device. Without `true`, it only tells the name |

`radios.status`, `network.status` and `bluetooth.status` print the state, and each target has the event `changed`.
`network.changed` tells no name of a network, and a change of the signal strength alone brings no event.

### Tray and clipboard

| Command | What it does |
| --- | --- |
| `lambentctl call tray.list` | Lists the background apps with their key, title and status, and if they send a menu |
| `lambentctl subscribe tray.listChanged` | Prints the number of the apps at each change of the list, also of a title or a status. It does not tell the app |
| `lambentctl call tray.activate KEY` | Activates an app, as a click on its icon does. An app that has only a menu opens it |
| `lambentctl call tray.menu KEY` | Opens the menu of an app. The second argument is the monitor |
| `lambentctl call tray.status` | Prints the number of apps. It is 0 when the bar has no tray and its panel is closed. `lambentctl subscribe tray.changed` follows it |
| `lambentctl call clipboard.show` | Opens the clipboard history in the launcher |
| `lambentctl call clipboard.status` | Prints the number of entries in the history |
| `lambentctl call clipboard.clear true` | Removes each entry. This cannot be undone. The text that was copied last can still be pasted |

No command prints a text of the clipboard. The history never keeps a text that a password manager marks.

### Media players

| Command | What it does |
| --- | --- |
| `lambentctl call media.playPause` | Pauses the player, or starts it again. `media.play`, `media.pause` and `media.stop` do one of them |
| `lambentctl call media.next` | Goes to the next track. `media.previous` goes back |
| `lambentctl call media.seek -- -10` | Moves in the track by seconds. `media.setPosition 60` goes to a time from the start |
| `lambentctl call media.setVolume 40` | Sets the volume of the player. `media.setShuffle true` and `media.setLoop track` set the order. `setLoop` takes `none`, `track` or `playlist` |
| `lambentctl call media.status` | Prints the state, the position and the track of the player |
| `lambentctl call media.list` | Lists the players with their IDs |
| `lambentctl subscribe media.changed` | Prints each change of the player. It does not tell the track |
| `lambentctl subscribe media.playersChanged` | Prints the players when one comes, goes, or has another name or state |

Each command takes the ID of a player in `player`, such as `--arg player=firefox`. Without it, the command goes to the
player that the media panel shows. That is the player that you selected there. A player that starts takes its place, but
only while the shown one does not play.

### Brightness

| Command | What it does |
| --- | --- |
| `lambentctl call brightness.set 40` | Sets the light of the display, from 0 to 100 |
| `lambentctl call brightness.change -- -5` | Changes the light by a step. It stops at 100, and at 1 for a display |
| `lambentctl call brightness.list` | Lists the displays and keyboards with a light, each with its ID and its brightness in percent |
| `lambentctl subscribe brightness.changed` | Prints each change of a light |

Without `device`, a command changes the built-in display. The commands do not change an external monitor. They also
show the new value on the screen for a short time. For a silent script, add `--arg showOsd=false`.

### Displays on the screen

| Command | What it does |
| --- | --- |
| `lambentctl call osd.show volume 40` | Shows a value: `volume`, `brightness`, `keyboard`, `mic`, `micLevel` or `caps`. `--arg muted=true` shows `volume`, `mic` or `micLevel` as off |
| `lambentctl call osd.showText camera "Saved"` | Shows a line of text with an icon |

Both show on every monitor, or on the one in `output`.

### Appearance

The target `appearance` changes the look of the shell. A compositor bind can run these commands. While Appearance is
open, each command that sets something fails with `BUSY`, because the user edits the same settings.

| Command | What it does |
| --- | --- |
| `lambentctl call appearance.set edge bottom` | Changes one setting, such as `edge`, `uiFont`, `motion`, `density`, `dockEnabled` or `dockIconSize`. `lambentctl schema appearance` lists the settings. The error of a wrong value names the values that are possible. A text that looks like a number needs `--arg key=NAME --string value=2024` |
| `lambentctl call appearance.setColorMode dark` | Sets the color mode: `dark`, `light` or `system` to follow the system. `system` fails with `UNAVAILABLE` when the settings portal does not answer. When no backend has a color scheme, the shell keeps the mode that it had |
| `lambentctl call appearance.setPalette wallpaper` | Sets the palette: `spectrum`, `midnight`, `ember-bright`, `paper`, `fjord`, `ember`, `wallpaper` or `library`. `midnight`, `ember-bright`, `paper` and `fjord` also set the color mode that they are made for |
| `lambentctl call appearance.setWallpaper /path/to/image.png` | Sets the wallpaper of every monitor. The path must be absolute. `--arg output=DP-1 --arg fit=center` sets it on one monitor |
| `lambentctl call appearance.clearWallpaper` | Goes back to the wallpaper that the shell has while you chose none |
| `lambentctl call appearance.wallpapers` | Prints the images that Appearance offers, and the monitors that show them |
| `lambentctl call appearance.presets` | Prints the presets with their IDs |
| `lambentctl subscribe appearance.presetsChanged` | Prints the number of the presets when one comes, goes or has another name. `appearance.wallpapersChanged` is for the images |
| `lambentctl call appearance.applyPreset paper` | Sets the appearance to a preset: `phosphor`, `paper`, `ember` or the ID of a saved one |
| `lambentctl call appearance.savePreset Evening` | Saves the appearance as a preset, with the wallpapers and the bar. `--arg replace=true` replaces the preset with this name |
| `lambentctl call appearance.removePreset ID` | Removes a saved preset |
| `lambentctl call appearance.exportPreset ID /path/to/look.json` | Writes a preset into a file |
| `lambentctl call appearance.importPreset /path/to/look.json` | Adds the preset in the file to the saved ones |
| `lambentctl call appearance.moveWidget clock left 0` | Moves a widget of the bar. An empty region removes it |
| `lambentctl call appearance.resetBarLayout` | Puts the widgets of the bar back to their first places |
| `lambentctl call appearance.apply` | Saves the preview and closes Appearance. It fails when Appearance is not open |
| `lambentctl call appearance.discard` | Closes Appearance with what was saved |

`lambentctl call appearance.get` prints the saved appearance that other programs follow, and
`lambentctl subscribe appearance.changed` prints each change of it. `lambentctl call appearance.settings` prints each
saved setting, and `lambentctl subscribe appearance.settingsChanged` prints the names of those that changed.

You can also edit `~/.config/phosphor-works/lambent/appearance.json`. The shell takes each save at once. A value that is
not valid keeps the value from before, and the other changes count. A file that cannot be read changes nothing. In both
cases, a notification tells the reason. At the start of the shell, there are no values from before, so it uses the
defaults. The shell does not take the file while the session is locked or Appearance is open. It takes it after that.

`lambentctl schema <target>` describes each function: what it does, its arguments with their values, its errors, and
what it does while the session is locked.

### Settings files and the shell

`config` changes the idle times, the battery policy, the bell and the desktop. A path has the section and the setting:

```sh
lambentctl call config.list
lambentctl call config.get idle.battery.lockTimeoutSec
lambentctl call config.set idle.battery.lockTimeoutSec 300
lambentctl call config.unset idle.battery.lockTimeoutSec
```

`config.unset` takes the setting out of the file, so it has its default. `config.changed` gives the paths of the
settings that changed.

These are the idle times without a value of your own:

| Step | Plugged in | On battery |
| --- | --- | --- |
| Dim the screen | 5 minutes | 2 minutes |
| Lock the session | 5 minutes | 5 minutes |
| Turn the screens off | 10 minutes | 5 minutes |
| Suspend the computer | 15 minutes | 10 minutes |

In a Phosphor session, the shell runs the idle times, and the two times of Phosphor have no effect. Phosphor runs its
own two times only in these cases: the shell has no connection to it, the shell could not load its scene, or Phosphor
refuses. So one program at a time locks the session. In a Phosphor that is a window of another session, the shell does
not dim the screen or suspend the computer, also not at a critical battery. When Phosphor runs the times, `config.get`
has the owner `phosphor`, and `config.set` fails with `NOT_SUPPORTED` for the idle times. The error names the setting of
Phosphor for the lock and for the screens. Phosphor has no setting for the other two.

The shell takes your edits of these files in `~/.config/phosphor-works/lambent/` at once:

| File | Settings |
| --- | --- |
| `appearance.json` | The appearance |
| `idle.json` | The idle times |
| `power-policy.json` | The low battery |
| `bell.json` | The bell |
| `notification-rules.json` | The notification rules of the apps |
| `nightlight.json` | The night light |
| `desktop.json` | The icons of the desktop |

A mistake keeps the value from before, and a notification tells it. At the start of the shell, there is no such value,
so the default counts. While the session is locked, the shell waits with the change and the notification.
`config.validate` checks the sections `idle`, `power`, `bell` and `desktop`, and changes nothing. `config.diagnostics`
prints the mistakes in every file. An entry for `appearance.json` stays until you apply a change in Appearance.
`lambentctl subscribe config.diagnosticsChanged` prints their number at each change.

The shell follows `~/.config/phosphor-works/templates.json` in the same way. It renders the templates again after an
edit, and leaves a wrong entry out.

`shell.status` prints the version, the compositor, the monitors and the state of the portals. `shell.reload` loads the
scene again.

### Errors

A function that does not do its work answers with an error. The error has a code and a text that tells the reason.
These are the codes of the targets of Lambent:

| Code | Meaning |
| --- | --- |
| `INVALID_ARG` | An argument is not valid. `argument` in the detail of the error names it |
| `SESSION_LOCKED` | The session is locked |
| `DIALOG_OPEN` | An open dialog blocks the surface |
| `PANEL_OPEN` | A panel of the bar is open, so `osd.show` and `osd.showText` show nothing |
| `NO_OUTPUT` | No monitor has the name in `output` |
| `NO_APP` | The shell does not know the app, or the app has no rule |
| `NO_WIDGET` | The bar has no widget with this ID |
| `NO_DEVICE` | No sound device, light or Bluetooth device has the ID, or there is no default one |
| `NO_STREAM` | No app plays the stream with this ID |
| `NO_PLAYER` | No media player has the ID, or there is none |
| `NO_NETWORK` | The computer found no Wi-Fi network with this name, or the saved network has a password and the one that it found has none |
| `PASSWORD_REQUIRED` | The Wi-Fi network needs a password or a login that is not saved, or the saved one is not correct |
| `NOT_PAIRED` | The Bluetooth device is not paired |
| `NOT_CONFIRMED` | `bluetooth.forget` needs `true` as its second argument, and `clipboard.clear` as its first one |
| `CANCELED` | `network.disconnect` came before the network was connected, or another wallpaper or the end of a preview came before the image was read |
| `LOCATION_REQUIRED` | The schedule `automatic` of the night light has no location. Set it with `nightlight.setLocation` |
| `NO_NOTIFICATION` | The list has no notification with this ID, or there is nothing to bring back |
| `NO_TRAY_APP` | The tray has no app with this key. `tray.list` prints them |
| `NO_PALETTE` | There is no saved palette for `appearance.setPalette library` |
| `NO_PRESET` | No preset has this ID. `appearance.presets` prints them |
| `ALREADY_EXISTS` | The name of the preset or the file exists. Set `replace` to `true` to replace it |
| `NO_PREVIEW` | Appearance is not open, so `appearance.apply` has nothing to save |
| `BUSY` | Appearance is open, the shell still reads an image, an app uses the file dialog, an action of the notification still starts, or another change of the radios, the network or the Bluetooth device waits for its answer |
| `WRITE_FAILED` | The settings, the presets or the file of a preset were not saved, or the files of the clipboard history were not cleared |
| `UNAVAILABLE` | Something that the function needs is not there, such as a display, a wallpaper of the preset, the audio service, the settings portal or a radio that is on. The system can also refuse a change of the light. The error also comes when the file of the saved presets cannot be read |
| `NOT_SUPPORTED` | The compositor cannot lock the session, `appearance.removePreset` has the ID of a preset of the shell, the app does not let its sound move, the media player cannot do the action, the app of the notification waits for no answer anymore, the action needs a text, `radios.restore` has no earlier state, or `config.set` has an idle time that Phosphor runs |
| `CALL_FAILED` | The function failed for another reason, which the text tells |

### While the session is locked

Most functions fail with `SESSION_LOCKED` while the session is locked. These functions still work:

- `notifications.send`, `notifications.status`, `appearance.get`, `appearance.setColorMode`,
  `appearance.toggleColorMode` and `filepicker.status`
- `session.status`, `session.suspend` and `session.hibernate`
- `bar.list`, `panels.status`, `panels.list` and `launcher.filters`
- the functions that close a surface: each `hide`
- every function of `lock`
- every function of `idle`. `idle.status` leaves out the reasons
- every function of `audio`, without a display on the screen, except those for the sound of an app
- every function of `brightness`, without a display on the screen
- every function of `media`. `media.status` leaves out the track
- every function of `nightlight`, `powerprofile` and `battery`
- `radios.status`, `bluetooth.status` and `shell.status`
- `network.status`, `network.accessPoints`, `network.connections` and `bluetooth.devices`, without the names, the IDs
  and the addresses
- `globalshortcuts.status`, without the app and the text of an open dialog

No function unlocks the session.

### Test mode

`lambent --test-mode` adds `globalshortcuts.setTrigger` and `globalshortcuts.save`. They answer the shortcuts dialog
of an app in place of the user. Use this option only for a test in a session of its own.

## Bind shortcuts and gestures

The compositor owns the keyboard shortcuts and the touchpad gestures. It runs `lambentctl` for them. For example,
in sway:

```
bindsym $mod+d exec lambentctl call launcher.toggle
bindgesture swipe:3:up exec lambentctl call launcher.toggle
bindgesture swipe:3:down exec lambentctl call launcher.hide
```

## See also

- [architecture.md](architecture.md): the modules of the shell and how the data moves between them
