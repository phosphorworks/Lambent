<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# lambentctl reference

This page lists the commands of `lambentctl` and each function and event of the shell. It is for the writers of scripts and of compositor binds.

<!-- phosphor-ipc-reference makes this page. Do not edit it. -->

## Synopsis

```text
lambentctl [--socket PATH] TARGET FUNCTION [VALUE...] [options]
lambentctl [--socket PATH] COMMAND [args]
```

## Description

`lambentctl` controls a running Lambent shell through its IPC socket. A compositor bind can run it, and so can a script.

Lambent has the functions in groups, which are the targets. `lambentctl list` prints them, and `lambentctl help TARGET` describes one.

Most functions fail with `SESSION_LOCKED` while the session is locked. The text of a function tells when it still works. No function unlocks the session.

TARGET FUNCTION invokes a function on a target and prints its return value. Events the target sends to the call go to stderr.

## Commands

| Command | Meaning |
| --- | --- |
| `call <target>.<fn> [VALUE...] [options]` | The same as TARGET FUNCTION. |
| `list [--all]` | Print every registered target id, one per line. With --all, print each function with its arguments. |
| `schema <target>` | Pretty-print the target's JSON Schema. |
| `subscribe <target>.<event>... [options]` | Print each event as one line of JSON until Ctrl+C. '\<target\>.\*' is each event of the target. |
| `batch [--keep-going]` | Read one call from each line of stdin, as TARGET FUNCTION \[VALUE...\]. Stop at the first error, or go on with --keep-going. |
| `help [<target>[.<name>]]` | Describe a target, a function or an event. Without one, print the usage text. |
| `completion bash\|zsh\|fish` | Print the script that completes this program in the shell. |

## Options

### Options of a call

| Option | Meaning |
| --- | --- |
| `--arg NAME=VALUE, -a NAME=VALUE` | Give an argument by its name. |
| `--string NAME=VALUE` | The same, and VALUE is text. |
| `--timeout SECONDS` | Wait that long, 0 without a limit. The default is the time of the function, else 2 seconds. |
| `--` | The words after it are values. |
| `--help, -h` | Describe the function. It does not run. |

### Options of subscribe

| Option | Meaning |
| --- | --- |
| `--count N` | End after N events. |
| `--timeout SECONDS` | End after that time. It is an error when the N events did not come. |
| `--initial` | Print the state first, for events whose schema has a query. |
| `--reconnect` | Wait for the server, and subscribe again after an end. |

### Options of the output

| Option | Meaning |
| --- | --- |
| `--compact` | Print JSON on one line. |
| `--field PATH` | Print a part of the result, such as items.0.name. |
| `--quiet` | Print only errors. |

### Other options

| Option | Meaning |
| --- | --- |
| `--socket PATH, -s PATH` | Talk to the socket at PATH. |

## Functions and events

### appearance

#### appearance.get

```text
lambentctl appearance get
```

Gives the saved appearance that other programs follow.

Result: object. The appearance, or an empty object when the shell publishes none.

| Field | Value | Description |
| --- | --- | --- |
| `version` | integer | The version of the format, 1. |
| `mode` | string | dark or light. |
| `roles` | object | The colors by name, as \#aarrggbb. |
| `focusStop` | integer | The brand color of the focus, from 0 to 3, or -1 for the primary one. |
| `uiFont` | string | The font family of the interface. |
| `textScale` | integer in % | The size of the text. |
| `cornerRadius` | integer in px | The radius of the corners. |
| `density` | string | comfortable or compact. |
| `animations` | boolean | The animations are on. |

The function also works while the session is locked.

#### appearance.settings

```text
lambentctl appearance settings
```

Gives each saved setting, without the values that the shell computes.

Result: object. The settings by their names. colorMode is dark, light or system.

While the session is locked, the call fails.

#### appearance.setting

```text
lambentctl appearance setting <key>
```

Gives one saved setting. The event settingsChanged names the settings that changed.

| Argument | Value | Description |
| --- | --- | --- |
| `key` | string; one of: accent, appsBadges, appsCounts, appsFocusPill, appsGrouping, appsIndicators, appsLines, appsLively, appsNames, appsScope, barInset, barLayout, colorMode, density, dockAutoHide, dockDownloads, dockEdge, dockEnabled, dockIconSize, dockMagnify, dockTrash, drawerFused, edge, focusStop, gap, glow, includedPalette, libraryPalette, libraryPaletteName, lockLayout, lockMedia, lockNotifications, material, media, monoFont, motion, notificationGrouping, notificationPreviews, palette, pinnedApps, radius, statsGpuId, statsInterval, statsMemoryUnit, statsMetrics, statsStyle, statusBatteryPercent, statusLimit, statusOrder, statusVisibility, surfaceTint, textScale, trayAttention, trayIcons, trayLimit, trayOrder, trayVisibility, uiFont, visualizer, wallpaperScheme, wallpapers | The setting. |

Result: any value. The value of the setting.

While the session is locked, the call fails.

#### appearance.set

```text
lambentctl appearance set <key> <value>
```

Changes one setting.

| Argument | Value | Description |
| --- | --- | --- |
| `key` | string; one of: accent, appsBadges, appsCounts, appsFocusPill, appsGrouping, appsIndicators, appsLines, appsLively, appsNames, appsScope, barInset, barLayout, density, dockAutoHide, dockDownloads, dockEdge, dockEnabled, dockIconSize, dockMagnify, dockTrash, drawerFused, edge, focusStop, gap, glow, libraryPalette, libraryPaletteName, lockLayout, lockMedia, lockNotifications, material, media, monoFont, motion, notificationGrouping, notificationPreviews, pinnedApps, radius, statsGpuId, statsInterval, statsMemoryUnit, statsMetrics, statsStyle, statusBatteryPercent, statusLimit, statusOrder, statusVisibility, surfaceTint, textScale, trayAttention, trayIcons, trayLimit, trayOrder, trayVisibility, uiFont, visualizer, wallpaperScheme | The setting. |
| `value` | any value | The value. The error of a wrong one names those that are possible. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |

The value is saved. While the session is locked, the call fails.

#### appearance.setPalette

```text
lambentctl appearance setPalette <name>
```

Sets the palette. An included palette also sets its color mode.

| Argument | Value | Description |
| --- | --- | --- |
| `name` | string; one of: spectrum, midnight, ember-bright, paper, fjord, ember, wallpaper, library | The palette. With wallpaper, the colors come from the wallpaper, and library is the saved palette. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `NO_PALETTE` | There is no saved palette. |

The value is saved. While the session is locked, the call fails.

#### appearance.setColorMode

```text
lambentctl appearance setColorMode <mode>
```

Sets the color mode.

| Argument | Value | Description |
| --- | --- | --- |
| `mode` | string; one of: dark, light, system | The mode. With system, it follows the color preference of the system. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `UNAVAILABLE` | The system gives no color preference. |

The value is saved. The function also works while the session is locked.

#### appearance.toggleColorMode

```text
lambentctl appearance toggleColorMode
```

Changes between dark and light. With system, it chooses the opposite of the mode that shows.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `mode` | string | The new mode, dark or light. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |

The value is saved. The function also works while the session is locked.

#### appearance.setWallpaper

```text
lambentctl appearance setWallpaper <path> [output] [fit]
```

Sets the wallpaper, with the colors of the image for the wallpaper palette. It answers when the image is read. When Appearance opens before that, the wallpaper is a part of its preview.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string | The absolute path of an image file. |
| `output` | string; default "" | The monitor. An empty text means every monitor. |
| `fit` | string; one of: fill, fit, stretch, center; default "fill" | How the image fills the monitor. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `CANCELED` | Another change of the wallpaper, or the end of a preview, came before the image was read. |

The value is saved. While the session is locked, the call fails. The answer can take 30 seconds.

#### appearance.clearWallpaper

```text
lambentctl appearance clearWallpaper [output]
```

Goes back to the wallpaper that the shell has while the user chose none.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The monitor. An empty text means every monitor. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `NO_OUTPUT` | No monitor has the name. |

The value is saved. While the session is locked, the call fails.

#### appearance.wallpapers

```text
lambentctl appearance wallpapers
```

Lists the images that Appearance offers, and the monitors that show them.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `path` | string | The path of the image. |
| `outputs` | array | The connected monitors with this wallpaper. |

While the session is locked, the call fails.

#### appearance.presets

```text
lambentctl appearance presets
```

Lists the presets.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string | The ID of the preset. |
| `name` | string | The name that Appearance shows. |
| `included` | boolean | True for a preset of the shell, false for a saved one. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The file of the saved presets cannot be read. |

While the session is locked, the call fails.

#### appearance.applyPreset

```text
lambentctl appearance applyPreset <id>
```

Sets the appearance to a preset. A saved preset also sets its wallpapers and its bar.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The preset, such as paper. appearance.presets lists the IDs. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `NO_PRESET` | No preset has the ID. |
| `UNAVAILABLE` | A wallpaper of the preset, or the file of the saved presets, cannot be read. |

The value is saved. While the session is locked, the call fails. The answer can take 30 seconds.

#### appearance.savePreset

```text
lambentctl appearance savePreset <name> [replace]
```

Saves the appearance as a preset, with the wallpapers and the bar.

| Argument | Value | Description |
| --- | --- | --- |
| `name` | string | The name, up to 60 characters. |
| `replace` | boolean; default false | Replaces the saved preset that has the name, and keeps its ID. |

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string | The ID of the preset. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `ALREADY_EXISTS` | A saved preset has the name. |

The value is saved. While the session is locked, the call fails.

#### appearance.removePreset

```text
lambentctl appearance removePreset <id>
```

Removes a saved preset. The appearance does not change.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The saved preset. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `NO_PRESET` | No preset has the ID. |
| `NOT_SUPPORTED` | The preset is a part of the shell. |

The value is saved. While the session is locked, the call fails.

#### appearance.exportPreset

```text
lambentctl appearance exportPreset <id> <path> [replace]
```

Writes a preset into a file.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The preset. |
| `path` | string | The absolute path of the file. |
| `replace` | boolean; default false | Writes over a file that exists. |

| Error | Meaning |
| --- | --- |
| `NO_PRESET` | No preset has the ID. |
| `ALREADY_EXISTS` | The file exists. |
| `WRITE_FAILED` | The file was not written. |

While the session is locked, the call fails.

#### appearance.importPreset

```text
lambentctl appearance importPreset <path> [replace]
```

Adds the preset in a file to the saved presets. The appearance does not change.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string | The absolute path of the file. |
| `replace` | boolean; default false | Replaces the saved preset that has the name, and keeps its ID. |

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string | The ID of the preset. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `ALREADY_EXISTS` | A saved preset has the name. |

The value is saved. While the session is locked, the call fails.

#### appearance.moveWidget

```text
lambentctl appearance moveWidget <id> <region> <index>
```

Moves a widget of the bar, or removes it.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The ID of the widget, such as clock. |
| `region` | string; one of: left, center, right,  | The part of the bar. An empty text removes the widget. |
| `index` | integer | The place in the region from 0. With -1, the widget goes to the end. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |
| `NO_WIDGET` | No widget has the ID. |

The value is saved. While the session is locked, the call fails.

#### appearance.resetBarLayout

```text
lambentctl appearance resetBarLayout
```

Puts the widgets of the bar back to their first places.

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved. |
| `BUSY` | Appearance is open. |

The value is saved. While the session is locked, the call fails.

#### appearance.apply

```text
lambentctl appearance apply
```

Saves the preview and closes Appearance.

| Error | Meaning |
| --- | --- |
| `BUSY` | The library still reads an image. |
| `NO_PREVIEW` | Appearance is not open. |
| `WRITE_FAILED` | The settings were not saved. |

The value is saved. While the session is locked, the call fails.

#### appearance.discard

```text
lambentctl appearance discard
```

Closes Appearance and drops the preview.

While the session is locked, the call fails.

#### appearance.changed

```text
lambentctl subscribe appearance.changed
```

The appearance that other programs follow changed.

| Argument | Value | Description |
| --- | --- | --- |
| `appearance` | object | The new appearance, as get gives it. |

This is an event. With `--initial`, the state comes from `appearance.get`.

#### appearance.settingsChanged

```text
lambentctl subscribe appearance.settingsChanged
```

Saved settings changed.

| Argument | Value | Description |
| --- | --- | --- |
| `keys` | array of string | The names of the settings that changed. |

This is an event. With `--initial`, the state comes from `appearance.settings`.

#### appearance.presetsChanged

```text
lambentctl subscribe appearance.presetsChanged
```

A preset comes, goes or has another name. A change of the file by another program counts when the shell reads the file, for example for presets.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | count, the number of the presets. |

This is an event. With `--initial`, the state comes from `appearance.presets`.

#### appearance.wallpapersChanged

```text
lambentctl subscribe appearance.wallpapersChanged
```

An image comes or goes, or a monitor shows another one. A change of the folder by another program counts when the shell reads the folder, for example for wallpapers.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | count, the number of the images that the shell knows. Before its first look into the folder, these are only the ones in use. |

This is an event. With `--initial`, the state comes from `appearance.wallpapers`.

### audio

#### audio.status

```text
lambentctl audio status
```

The default output and the default input.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The audio service answers. |
| `output` | object | id, name, volume and muted. null: there is none, or it is not known yet. |
| `input` | object | As output, for the microphone. |

The function also works while the session is locked.

#### audio.outputs

```text
lambentctl audio outputs
```

Every output.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `default` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer. |

The function also works while the session is locked.

#### audio.inputs

```text
lambentctl audio inputs
```

Every input.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `default` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer. |

The function also works while the session is locked.

#### audio.streams

```text
lambentctl audio streams
```

The sound of each app.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `app` | string |  |
| `title` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |
| `outputId` | string | Empty when the stream goes to the default output. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer. |

While the session is locked, the call fails.

#### audio.setVolume

```text
lambentctl audio setVolume <percent> [showOsd]
```

Sets the volume of the default output.

| Argument | Value | Description |
| --- | --- | --- |
| `percent` | integer in %; from 0 to 100 | The volume. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.changeVolume

```text
lambentctl audio changeVolume <delta> [showOsd]
```

Changes the volume of the default output.

| Argument | Value | Description |
| --- | --- | --- |
| `delta` | integer in %; from -100 to 100 | The step. The volume stops at 0 and 100. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.setMuted

```text
lambentctl audio setMuted <muted> [showOsd]
```

Turns the default output off or on.

| Argument | Value | Description |
| --- | --- | --- |
| `muted` | boolean | True turns the sound off. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.toggleMuted

```text
lambentctl audio toggleMuted [showOsd]
```

Turns the default output off, or on again.

| Argument | Value | Description |
| --- | --- | --- |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.setInputVolume

```text
lambentctl audio setInputVolume <percent> [showOsd]
```

Sets the volume of the default input.

| Argument | Value | Description |
| --- | --- | --- |
| `percent` | integer in %; from 0 to 100 | The volume. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.changeInputVolume

```text
lambentctl audio changeInputVolume <delta> [showOsd]
```

Changes the volume of the default input.

| Argument | Value | Description |
| --- | --- | --- |
| `delta` | integer in %; from -100 to 100 | The step. The volume stops at 0 and 100. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.setInputMuted

```text
lambentctl audio setInputMuted <muted> [showOsd]
```

Turns the default input off or on.

| Argument | Value | Description |
| --- | --- | --- |
| `muted` | boolean | True turns the sound off. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.toggleInputMuted

```text
lambentctl audio toggleInputMuted [showOsd]
```

Turns the default input off, or on again.

| Argument | Value | Description |
| --- | --- | --- |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.setOutput

```text
lambentctl audio setOutput <id>
```

Makes an output the default one.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The ID of the device. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.setInput

```text
lambentctl audio setInput <id>
```

Makes an input the default one.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The ID of the device. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `name` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_DEVICE` | There is no such device, or no default one. |

The function also works while the session is locked.

#### audio.setStreamVolume

```text
lambentctl audio setStreamVolume <streamId> <percent>
```

Sets the volume of an app.

| Argument | Value | Description |
| --- | --- | --- |
| `streamId` | string | The ID of a stream. |
| `percent` | integer in %; from 0 to 100 | The volume. |

Result: object. The new state of the stream.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `app` | string |  |
| `title` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |
| `outputId` | string | Empty when the stream goes to the default output. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_STREAM` | No stream has the ID. |

While the session is locked, the call fails.

#### audio.setStreamMuted

```text
lambentctl audio setStreamMuted <streamId> <muted>
```

Turns the sound of an app off or on.

| Argument | Value | Description |
| --- | --- | --- |
| `streamId` | string | The ID of a stream. |
| `muted` | boolean | True turns the sound off. |

Result: object. The new state of the stream.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `app` | string |  |
| `title` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |
| `outputId` | string | Empty when the stream goes to the default output. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_STREAM` | No stream has the ID. |

While the session is locked, the call fails.

#### audio.setStreamOutput

```text
lambentctl audio setStreamOutput <streamId> [outputId]
```

Moves the sound of an app to an output.

| Argument | Value | Description |
| --- | --- | --- |
| `streamId` | string | The ID of a stream. |
| `outputId` | string; default "" | The ID of an output. An empty text is the default one. |

Result: object. The new state of the stream.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `app` | string |  |
| `title` | string |  |
| `volume` | integer in % | null: it is not known yet. |
| `muted` | boolean |  |
| `outputId` | string | Empty when the stream goes to the default output. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The audio service does not answer, has not told the volume yet, or cannot make the change now. |
| `NO_STREAM` | No stream has the ID. |
| `NO_DEVICE` | There is no such device, or no default one. |
| `NOT_SUPPORTED` | The app does not let its sound move. |

While the session is locked, the call fails.

#### audio.changed

```text
lambentctl subscribe audio.changed
```

The default output or input is another one, or has another volume.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | output and input, each with id, volume and muted. null: there is none, or it is not known yet. |

This is an event. With `--initial`, the state comes from `audio.status`.

#### audio.outputsChanged

```text
lambentctl subscribe audio.outputsChanged
```

An output comes, goes, has another name or is the default one now.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | array | The outputs, each with id and default. Empty: there is none, or the audio service does not answer. |

This is an event. With `--initial`, the state comes from `audio.outputs`.

#### audio.inputsChanged

```text
lambentctl subscribe audio.inputsChanged
```

An input comes, goes, has another name or is the default one now.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | array | The inputs, each with id and default. Empty: there is none, or the audio service does not answer. |

This is an event. With `--initial`, the state comes from `audio.inputs`.

#### audio.streamsChanged

```text
lambentctl subscribe audio.streamsChanged
```

The sound of an app comes, goes or changes. The event does not tell the app.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | array | The sounds, each with id, volume, muted and outputId. Empty: there is none, or the audio service does not answer. |

This is an event. With `--initial`, the state comes from `audio.streams`.

### bar

#### bar.list

```text
lambentctl bar list
```

The widgets of each bar.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `region` | string | left, center or right. |
| `index` | integer | The place in the region from 0, as appearance.moveWidget takes it. |
| `output` | string | The name of the monitor of the bar. |

The function also works while the session is locked.

#### bar.activate

```text
lambentctl bar activate <id> [output]
```

Activates a widget of the bar, as a click on it does.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The ID of the widget, such as clock. list gives them. |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | Another dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |
| `NO_WIDGET` | The bar has no such widget that a click activates. |

While the session is locked, the call fails.

#### bar.changed

```text
lambentctl subscribe bar.changed
```

A bar has other widgets, or a bar came or went.

| Argument | Value | Description |
| --- | --- | --- |
| `widgets` | array | The widgets of each bar, as list gives them. |

This is an event. With `--initial`, the state comes from `bar.list`.

### battery

#### battery.status

```text
lambentctl battery status
```

The state of the battery.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `present` | boolean | The machine has a battery. |
| `onBattery` | boolean | No power supply is connected. |
| `charging` | boolean |  |
| `percent` | integer in % | null: not known. |
| `secondsToEmpty` | integer in s | null: not known. |
| `secondsToFull` | integer in s | null: not known. |
| `warning` | string | none, low or critical, as the shell warns the user. |

The function also works while the session is locked.

#### battery.changed

```text
lambentctl subscribe battery.changed
```

The battery has another state.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `battery.status`.

### bluetooth

#### bluetooth.status

```text
lambentctl bluetooth status
```

The state of Bluetooth.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The computer has Bluetooth. |
| `enabled` | boolean |  |
| `discovering` | boolean | A search for devices runs. |
| `connectedCount` | integer | The number of connected devices. |

The function also works while the session is locked.

#### bluetooth.devices

```text
lambentctl bluetooth devices
```

The paired devices, and the ones that a search found.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `address` | string; not in a reduced answer | The address, such as 00:1A:7D:DA:71:13. |
| `name` | string; not in a reduced answer |  |
| `kind` | string | The kind as BlueZ tells it, such as audio-headset. null: not known. |
| `paired` | boolean |  |
| `trusted` | boolean | The device can connect by itself. |
| `connected` | boolean |  |
| `battery` | integer in % | null: not known. |

While the session is locked, the function does less.

#### bluetooth.scan

```text
lambentctl bluetooth scan [seconds]
```

Searches for devices, and answers when the time is over.

| Argument | Value | Description |
| --- | --- | --- |
| `seconds` | integer in s; from 1 to 60; default 10 | How long the search runs. |

Result: array. The devices, as devices gives them.

| Field | Value | Description |
| --- | --- | --- |
| `address` | string; not in a reduced answer | The address, such as 00:1A:7D:DA:71:13. |
| `name` | string; not in a reduced answer |  |
| `kind` | string | The kind as BlueZ tells it, such as audio-headset. null: not known. |
| `paired` | boolean |  |
| `trusted` | boolean | The device can connect by itself. |
| `connected` | boolean |  |
| `battery` | integer in % | null: not known. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | Bluetooth is off or not there. |
| `BUSY` | Another search of a command runs. |
| `CALL_FAILED` | The Bluetooth service refused the search. |

While the session is locked, the call fails. The answer can take 62 seconds.

#### bluetooth.connect

```text
lambentctl bluetooth connect <address>
```

Connects a paired device, and answers when it is connected.

| Argument | Value | Description |
| --- | --- | --- |
| `address` | string | The address of the device, as devices gives it. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `address` | string; not in a reduced answer | The address, such as 00:1A:7D:DA:71:13. |
| `name` | string; not in a reduced answer |  |
| `kind` | string | The kind as BlueZ tells it, such as audio-headset. null: not known. |
| `paired` | boolean |  |
| `trusted` | boolean | The device can connect by itself. |
| `connected` | boolean |  |
| `battery` | integer in % | null: not known. |

| Error | Meaning |
| --- | --- |
| `NO_DEVICE` | There is no device with this address. |
| `BUSY` | Another change of the device waits for its answer. |
| `CALL_FAILED` | The device did not answer, or the Bluetooth service refused. |
| `UNAVAILABLE` | Bluetooth is off or not there. |
| `NOT_PAIRED` | The device is not paired. Pair it in the Bluetooth panel. |

While the session is locked, the call fails. The answer can take 32 seconds.

#### bluetooth.disconnect

```text
lambentctl bluetooth disconnect <address>
```

Disconnects a device. This can be the keyboard or the mouse of the computer.

| Argument | Value | Description |
| --- | --- | --- |
| `address` | string | The address of the device, as devices gives it. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `address` | string; not in a reduced answer | The address, such as 00:1A:7D:DA:71:13. |
| `name` | string; not in a reduced answer |  |
| `kind` | string | The kind as BlueZ tells it, such as audio-headset. null: not known. |
| `paired` | boolean |  |
| `trusted` | boolean | The device can connect by itself. |
| `connected` | boolean |  |
| `battery` | integer in % | null: not known. |

| Error | Meaning |
| --- | --- |
| `NO_DEVICE` | There is no device with this address. |
| `BUSY` | Another change of the device waits for its answer. |
| `CALL_FAILED` | The device did not answer, or the Bluetooth service refused. |

While the session is locked, the call fails. The answer can take 32 seconds.

#### bluetooth.setTrusted

```text
lambentctl bluetooth setTrusted <address> <trusted>
```

Lets a device connect by itself, or stops it.

| Argument | Value | Description |
| --- | --- | --- |
| `address` | string | The address of the device, as devices gives it. |
| `trusted` | boolean | true lets the device connect by itself. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `address` | string; not in a reduced answer | The address, such as 00:1A:7D:DA:71:13. |
| `name` | string; not in a reduced answer |  |
| `kind` | string | The kind as BlueZ tells it, such as audio-headset. null: not known. |
| `paired` | boolean |  |
| `trusted` | boolean | The device can connect by itself. |
| `connected` | boolean |  |
| `battery` | integer in % | null: not known. |

| Error | Meaning |
| --- | --- |
| `NO_DEVICE` | There is no device with this address. |
| `BUSY` | Another change of the device waits for its answer. |
| `CALL_FAILED` | The device did not answer, or the Bluetooth service refused. |

While the session is locked, the call fails. The answer can take 32 seconds.

#### bluetooth.forget

```text
lambentctl bluetooth forget <address> [confirm]
```

Removes a device. Pair it again before you can use it.

| Argument | Value | Description |
| --- | --- | --- |
| `address` | string | The address of the device, as devices gives it. |
| `confirm` | boolean; default false | true removes the device. Without it, nothing changes. |

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `address` | string |  |

| Error | Meaning |
| --- | --- |
| `NO_DEVICE` | There is no device with this address. |
| `BUSY` | Another change of the device waits for its answer. |
| `CALL_FAILED` | The device did not answer, or the Bluetooth service refused. |
| `NOT_CONFIRMED` | confirm is not true. |
| `UNAVAILABLE` | Bluetooth is off or not there. |

While the session is locked, the call fails. The answer can take 32 seconds.

#### bluetooth.changed

```text
lambentctl subscribe bluetooth.changed
```

Bluetooth has another state. It also comes after an unlock, when devices left out the names.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `bluetooth.status`.

#### bluetooth.devicesChanged

```text
lambentctl subscribe bluetooth.devicesChanged
```

A device comes, goes or changes. It also comes after an unlock, when devices left out the names.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | array | The devices, as devices gives them, but without the address and the name. |

This is an event. With `--initial`, the state comes from `bluetooth.devices`.

### brightness

#### brightness.list

```text
lambentctl brightness list
```

Every built-in display and keyboard with a light. The shell finds them when it starts, so no event tells another device.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `device` | string |  |
| `kind` | string | display or keyboard. |
| `percent` | integer in % |  |

The function also works while the session is locked.

#### brightness.set

```text
lambentctl brightness set <percent> [device] [showOsd]
```

Sets the light. 0 makes a display dark.

| Argument | Value | Description |
| --- | --- | --- |
| `percent` | integer in %; from 0 to 100 | The brightness. |
| `device` | string; default "" | The ID of a device. An empty text is the first built-in display. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `device` | string |  |
| `percent` | integer in % |  |

| Error | Meaning |
| --- | --- |
| `NO_DEVICE` | No device has the ID, or there is no built-in display. |
| `UNAVAILABLE` | The system does not let the shell change the light. |

The function also works while the session is locked.

#### brightness.change

```text
lambentctl brightness change <delta> [device] [showOsd]
```

Changes the light by a step.

| Argument | Value | Description |
| --- | --- | --- |
| `delta` | integer in %; from -100 to 100 | The step. A display stops at 1 and 100, and a keyboard at 0 and 100. |
| `device` | string; default "" | The ID of a device. An empty text is the first built-in display. |
| `showOsd` | boolean; default true | Also shows the new state for a short time, when no panel is open. |

Result: object. The new state of the device.

| Field | Value | Description |
| --- | --- | --- |
| `device` | string |  |
| `percent` | integer in % |  |

| Error | Meaning |
| --- | --- |
| `NO_DEVICE` | No device has the ID, or there is no built-in display. |
| `UNAVAILABLE` | The system does not let the shell change the light. |

The function also works while the session is locked.

#### brightness.changed

```text
lambentctl subscribe brightness.changed
```

The light of a device has another brightness.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | device and percent. |

This is an event. With `--initial`, the state comes from `brightness.list`.

### cheatsheet

#### cheatsheet.show

```text
lambentctl cheatsheet show [output]
```

Opens the sheet of the shortcuts.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | Another dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### cheatsheet.toggle

```text
lambentctl cheatsheet toggle [output]
```

Opens the sheet of the shortcuts, or closes it when it is open.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | Another dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### cheatsheet.hide

```text
lambentctl cheatsheet hide
```

Closes the sheet of the shortcuts.

The function also works while the session is locked.

### clipboard

#### clipboard.status

```text
lambentctl clipboard status
```

The size of the clipboard history. No function gives a text of it.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `count` | integer | The number of entries. A text that a password manager marks is never one of them. |

While the session is locked, the call fails.

#### clipboard.show

```text
lambentctl clipboard show [output]
```

Opens the clipboard history in the launcher.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `NO_OUTPUT` | No monitor has the name. |
| `DIALOG_OPEN` | A dialog is open. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### clipboard.clear

```text
lambentctl clipboard clear [confirm]
```

Removes each entry of the clipboard history. This cannot be undone. The text that was copied last can still be pasted.

| Argument | Value | Description |
| --- | --- | --- |
| `confirm` | boolean; default false | Must be true. |

| Error | Meaning |
| --- | --- |
| `NOT_CONFIRMED` | confirm is not true. |
| `WRITE_FAILED` | The files of the history were not cleared. |

The value is saved. While the session is locked, the call fails.

#### clipboard.changed

```text
lambentctl subscribe clipboard.changed
```

The clipboard history has another number of entries. No text of it is in the event.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `clipboard.status`.

### config

#### config.list

```text
lambentctl config list
```

Lists the settings of the idle times, the battery, the bell and the desktop.

Result: object. One object for each section, with the value of each setting.

While the session is locked, the call fails.

#### config.get

```text
lambentctl config get <path>
```

Gives one setting. The event changed names the settings that changed.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string; one of: idle.ac.dimTimeoutSec, idle.ac.lockTimeoutSec, idle.ac.dpmsTimeoutSec, idle.ac.suspendTimeoutSec, idle.battery.dimTimeoutSec, idle.battery.lockTimeoutSec, idle.battery.dpmsTimeoutSec, idle.battery.suspendTimeoutSec, power.lowBatteryThresholdPct, power.criticalBatteryThresholdPct, power.criticalGraceSec, power.criticalAction, power.overrideSuspendInhibitOnCritical, bell.enabled, bell.audible, bell.visual, bell.respectDoNotDisturb, bell.soundPath, bell.minIntervalMs, desktop.iconSize, desktop.sortBy, desktop.reverseOrder, desktop.foldersFirst, desktop.arrangeAutomatically, desktop.alignToGrid, desktop.lockPlaces, desktop.previews, desktop.showTrash, desktop.showIcons | The section and the setting. |

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `value` | any value | The value in use: a number, true, false or a text. |
| `default` | any value | The value without a setting in the file. |
| `saved` | boolean | The value comes from the file. |
| `owner` | string | The program that uses such a setting now, lambent or phosphor. With phosphor, the idle times of Phosphor count, and this value has no effect. |

While the session is locked, the call fails.

#### config.set

```text
lambentctl config set <path> <value>
```

Changes one setting and saves it.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string; one of: idle.ac.dimTimeoutSec, idle.ac.lockTimeoutSec, idle.ac.dpmsTimeoutSec, idle.ac.suspendTimeoutSec, idle.battery.dimTimeoutSec, idle.battery.lockTimeoutSec, idle.battery.dpmsTimeoutSec, idle.battery.suspendTimeoutSec, power.lowBatteryThresholdPct, power.criticalBatteryThresholdPct, power.criticalGraceSec, power.criticalAction, power.overrideSuspendInhibitOnCritical, bell.enabled, bell.audible, bell.visual, bell.respectDoNotDisturb, bell.soundPath, bell.minIntervalMs, desktop.iconSize, desktop.sortBy, desktop.reverseOrder, desktop.foldersFirst, desktop.arrangeAutomatically, desktop.alignToGrid, desktop.lockPlaces, desktop.previews, desktop.showTrash, desktop.showIcons | The section and the setting. |
| `value` | any value | The value. The error of a wrong one names those that are possible. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The file was not written, or it has a mistake that the shell cannot read over. |
| `NOT_SUPPORTED` | Phosphor runs the idle times. |

The value is saved. While the session is locked, the call fails.

#### config.unset

```text
lambentctl config unset <path>
```

Takes one setting out of the file, so it has its default.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string; one of: idle.ac.dimTimeoutSec, idle.ac.lockTimeoutSec, idle.ac.dpmsTimeoutSec, idle.ac.suspendTimeoutSec, idle.battery.dimTimeoutSec, idle.battery.lockTimeoutSec, idle.battery.dpmsTimeoutSec, idle.battery.suspendTimeoutSec, power.lowBatteryThresholdPct, power.criticalBatteryThresholdPct, power.criticalGraceSec, power.criticalAction, power.overrideSuspendInhibitOnCritical, bell.enabled, bell.audible, bell.visual, bell.respectDoNotDisturb, bell.soundPath, bell.minIntervalMs, desktop.iconSize, desktop.sortBy, desktop.reverseOrder, desktop.foldersFirst, desktop.arrangeAutomatically, desktop.alignToGrid, desktop.lockPlaces, desktop.previews, desktop.showTrash, desktop.showIcons | The section and the setting. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The file was not written, or it has a mistake that the shell cannot read over. |

The value is saved. While the session is locked, the call fails.

#### config.validate

```text
lambentctl config validate [section]
```

Reads the files and gives their mistakes. It changes no setting. No event tells another answer, because the shell reads the files only for this call.

| Argument | Value | Description |
| --- | --- | --- |
| `section` | string; one of: , idle, power, bell, desktop; default "" | One section. An empty text means each one. |

Result: array. The list is empty when nothing is wrong.

| Field | Value | Description |
| --- | --- | --- |
| `section` | string | The settings that the file has. |
| `file` | string | The path of the file. |
| `line` | integer | The line of the mistake, or 0 when it has none. |
| `reason` | string | What is wrong. |

While the session is locked, the call fails.

#### config.diagnostics

```text
lambentctl config diagnostics
```

Gives the mistakes that the shell found when it read its settings files. The sections appearance, nightlight, notifications and templates are there too.

Result: array. The list is empty when nothing is wrong.

| Field | Value | Description |
| --- | --- | --- |
| `section` | string | The settings that the file has. |
| `file` | string | The path of the file. |
| `line` | integer | The line of the mistake, or 0 when it has none. |
| `reason` | string | What is wrong. |

While the session is locked, the call fails.

#### config.changed

```text
lambentctl subscribe config.changed
```

Settings changed, by a command or in the file.

| Argument | Value | Description |
| --- | --- | --- |
| `paths` | array of string | The paths of the settings. |

This is an event. With `--initial`, the state comes from `config.list`.

#### config.diagnosticsChanged

```text
lambentctl subscribe config.diagnosticsChanged
```

The mistakes in the settings files are other ones. A correction in the file of the notification rules that changes no rule brings no event.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | count, the number of the mistakes. |

This is an event. With `--initial`, the state comes from `config.diagnostics`.

### dashboard

#### dashboard.show

```text
lambentctl dashboard show [output]
```

Opens the overview of Phosphor.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The name of a monitor. The overview is on every monitor, so the name changes nothing. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | Another dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |
| `NOT_SUPPORTED` | The shell is not connected to Phosphor. No other compositor has the overview. |

While the session is locked, the call fails.

#### dashboard.toggle

```text
lambentctl dashboard toggle [output]
```

Opens the overview of Phosphor, or closes it when it is open.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The name of a monitor. The overview is on every monitor, so the name changes nothing. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | Another dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |
| `NOT_SUPPORTED` | The shell is not connected to Phosphor. No other compositor has the overview. |

While the session is locked, the call fails.

#### dashboard.hide

```text
lambentctl dashboard hide
```

Closes the overview of Phosphor.

| Error | Meaning |
| --- | --- |
| `NOT_SUPPORTED` | The shell is not connected to Phosphor. No other compositor has the overview. |

The function also works while the session is locked.

### dock

#### dock.status

```text
lambentctl dock status
```

The dock and the apps that are pinned.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | The shell shows the dock. |
| `edge` | string | bottom, top, left or right. |
| `pinned` | array | The IDs of the apps, in their order. The app strip of the bar has them too. |

While the session is locked, the call fails.

#### dock.pin

```text
lambentctl dock pin <appId>
```

Pins an app.

| Argument | Value | Description |
| --- | --- | --- |
| `appId` | string | The ID of the desktop file of the app. |

| Error | Meaning |
| --- | --- |
| `NO_APP` | The shell does not know the app. |
| `BUSY` | Appearance is open. |
| `WRITE_FAILED` | The settings were not saved. |

The value is saved. While the session is locked, the call fails.

#### dock.unpin

```text
lambentctl dock unpin <appId>
```

Removes the pin of an app.

| Argument | Value | Description |
| --- | --- | --- |
| `appId` | string | The ID of the desktop file of the app. |

| Error | Meaning |
| --- | --- |
| `NO_APP` | The shell does not know the app. |
| `BUSY` | Appearance is open. |
| `WRITE_FAILED` | The settings were not saved. |

The value is saved. While the session is locked, the call fails.

#### dock.openApp

```text
lambentctl dock openApp <appId>
```

Opens the panel with the windows of an app.

| Argument | Value | Description |
| --- | --- | --- |
| `appId` | string | The ID of the desktop file of the app. |

| Error | Meaning |
| --- | --- |
| `NO_APP` | The app is not pinned and has no window. |
| `DIALOG_OPEN` | A dialog is open. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### dock.changed

```text
lambentctl subscribe dock.changed
```

The dock goes on or off or to another edge, or the pinned apps change.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `dock.status`.

### filepicker

#### filepicker.status

```text
lambentctl filepicker status
```

Tells if the dialog is open. The answer has no file names.

Result: object. The state of the dialog.

| Field | Value | Description |
| --- | --- | --- |
| `active` | boolean | The dialog is open. |
| `mode` | string | The kind of the dialog: open, save, saveFiles or folder. |
| `lastOutcome` | string | How the last dialog ended. |

The function also works while the session is locked.

#### filepicker.open

```text
lambentctl filepicker open <path> <title> <multiple>
```

Opens the dialog that selects files to open.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string | The folder to start in, or an empty text for the home folder. |
| `title` | string | The title of the dialog, or an empty text for the usual one. |
| `multiple` | boolean | The user can select more than one file. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The shell shows no surfaces now. |
| `BUSY` | An app uses the file dialog. |

While the session is locked, the call fails.

#### filepicker.save

```text
lambentctl filepicker save <path> <fileName> <title>
```

Opens the dialog that selects where to save a file.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string | The folder to start in, or an empty text for the home folder. |
| `fileName` | string | The proposed name of the file, or an empty text. |
| `title` | string | The title of the dialog, or an empty text for the usual one. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The shell shows no surfaces now. |
| `BUSY` | An app uses the file dialog. |

While the session is locked, the call fails.

#### filepicker.saveFiles

```text
lambentctl filepicker saveFiles <path> <files> <title>
```

Opens the dialog that selects the folder for several files.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string | The folder to start in, or an empty text for the home folder. |
| `files` | array of string | The names of the files, without folders. |
| `title` | string | The title of the dialog, or an empty text for the usual one. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The shell shows no surfaces now. |
| `BUSY` | An app uses the file dialog. |

While the session is locked, the call fails.

#### filepicker.folder

```text
lambentctl filepicker folder <path> <title>
```

Opens the dialog that selects a folder.

| Argument | Value | Description |
| --- | --- | --- |
| `path` | string | The folder to start in, or an empty text for the home folder. |
| `title` | string | The title of the dialog, or an empty text for the usual one. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The shell shows no surfaces now. |
| `BUSY` | An app uses the file dialog. |

While the session is locked, the call fails.

#### filepicker.close

```text
lambentctl filepicker close
```

Closes the dialog, as its Cancel button does.

While the session is locked, the call fails.

#### filepicker.changed

```text
lambentctl subscribe filepicker.changed
```

The dialog of the files opened or closed, or another one took its place.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `filepicker.status`.

### globalshortcuts

#### globalshortcuts.status

```text
lambentctl globalshortcuts status
```

Tells about the shortcuts portal and its dialog.

Result: object. The state of the portal.

| Field | Value | Description |
| --- | --- | --- |
| `version` | integer | The version of the portal interface. |
| `registered` | boolean | The portal is on the session bus. |
| `ipcAvailable` | boolean | The compositor has a socket for shortcuts. |
| `ipcConnected` | boolean | The shell is connected to that socket. |
| `sessionCount` | integer | The number of sessions of apps. |
| `pendingRequestCount` | integer | The number of requests without an answer. |
| `configureOpen` | boolean | The dialog is open. |
| `configureSaving` | boolean | The dialog saves the shortcuts now. |
| `configureSessionHandle` | string; not in a reduced answer | The session that the dialog is for. |
| `configureAppId` | string; not in a reduced answer | The app that the dialog is for. |
| `configureError` | string; not in a reduced answer | The error that the dialog shows. |

While the session is locked, the function does less.

#### globalshortcuts.shortcuts

```text
lambentctl globalshortcuts shortcuts
```

Lists the shortcuts in the open dialog. The event changed also comes when they are other ones.

Result: array. The shortcuts, or an empty list without a dialog.

While the session is locked, the call fails.

#### globalshortcuts.cancel

```text
lambentctl globalshortcuts cancel
```

Closes the dialog and refuses the request of the app.

While the session is locked, the call fails.

#### globalshortcuts.changed

```text
lambentctl subscribe globalshortcuts.changed
```

The shortcuts portal or its dialog has another state, or the dialog shows another error or other shortcuts. It also comes after an unlock, when status left out private fields.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it while the session is locked. |

This is an event. With `--initial`, the state comes from `globalshortcuts.status`.

### idle

#### idle.status

```text
lambentctl idle status
```

The state of the idle time.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `idle` | boolean | The first idle time ended, with no input since. |
| `stage` | string | The last step of the shell: dim, lock, dpms or suspend. Empty: there was none, or the compositor owns the idle times. |
| `inhibited` | boolean | Something stops the idle time. In a Phosphor session, it can be a window or an app that inhibitors does not have. phosphorctl call session.inhibitors gives all of them. |
| `keepAwake` | object | Keep awake of the user, with enabled and until. until is the end in UTC, as ISO 8601, or null when it is off or has no end. |
| `inhibitors` | array | The holds of the shell, each with id, app, kind and reason. kind is command for idle.inhibit, keepAwake for keep awake of the user, or portal for an app. |
| `inhibitors.reason` | string; not in a reduced answer | Why the session must stay awake. |
| `timeouts` | object | The idle times in seconds, as dim, lock, dpms and suspend. 0: never. |
| `owner` | string | Who has the idle times: compositor or shell. |

While the session is locked, the function does less.

#### idle.inhibit

```text
lambentctl idle inhibit <reason> [minutes]
```

Keeps the session awake: it does not lock, turn the monitors off or sleep by itself. The hold ends with idle.release, after its time, or with the shell.

| Argument | Value | Description |
| --- | --- | --- |
| `reason` | string | Why the session must stay awake, for idle.status. The first 256 characters count. |
| `minutes` | integer in min; from 0 to 10080; default 0 | The hold ends after this time. 0: no limit. |

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string | The ID for idle.release. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | Phosphor refused the hold or did not answer, or there are too many holds. |

The value is temporary. The function also works while the session is locked. The answer can take 7 seconds.

#### idle.setKeepAwake

```text
lambentctl idle setKeepAwake <enabled> [minutes]
```

Turns keep awake of the user on or off. While it is on, the session does not lock, turn the monitors off or sleep by itself. It ends with the shell. The holds of idle.inhibit do not change.

| Argument | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | true turns it on. |
| `minutes` | integer in min; from 0 to 1440; default 0 | It ends by itself after this time. 0 is no end. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `enabled` | boolean |  |
| `until` | string | The end in UTC, as ISO 8601. null when it is off or has no end. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | Phosphor refused the hold or did not answer, or there are too many holds. |

The value is temporary. The function also works while the session is locked. The answer can take 7 seconds.

#### idle.toggleInhibit

```text
lambentctl idle toggleInhibit
```

Turns keep awake of the user off, or on with no end. It is for a key, and it changes the same state as idle.setKeepAwake.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `inhibited` | boolean | Keep awake is on. A hold of idle.inhibit can be on when it is off. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | Phosphor refused the hold or did not answer, or there are too many holds. |

The value is temporary. The function also works while the session is locked. The answer can take 7 seconds.

#### idle.release

```text
lambentctl idle release <id>
```

Ends one hold of a command. The other holds stay. An app ends its own holds.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string | The ID that idle.inhibit gave. |

| Error | Meaning |
| --- | --- |
| `NO_IDLE_HOLD` | There is no such hold, or it ended. |

The value is temporary. The function also works while the session is locked.

#### idle.changed

```text
lambentctl subscribe idle.changed
```

The session became idle or active, or another hold counts. It also comes after an unlock, when status left out the reasons.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | idle, stage, inhibited and keepAwake, as status gives them, and inhibitorCount, the number of the inhibitors. |

This is an event. With `--initial`, the state comes from `idle.status`.

### launcher

#### launcher.show

```text
lambentctl launcher show [output]
```

Opens the launcher.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | A dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### launcher.open

```text
lambentctl launcher open [query] [filter] [category] [output]
```

Opens the launcher with a search.

| Argument | Value | Description |
| --- | --- | --- |
| `query` | string; default "" | The text of the search. |
| `filter` | string; default "" | The kind of result that the launcher shows, such as emoji. An empty text is every kind. filters lists them. |
| `category` | string; default "" | The group of emoji to start with. An empty text is the recent ones. filters lists them. |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | A dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### launcher.toggle

```text
lambentctl launcher toggle [output]
```

Opens the launcher, or closes it when it is open.

| Argument | Value | Description |
| --- | --- | --- |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | A dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### launcher.hide

```text
lambentctl launcher hide
```

Closes the launcher.

The function also works while the session is locked.

#### launcher.filters

```text
lambentctl launcher filters
```

The filters and the groups of emoji that open takes. No event tells another answer, because they stay the same while the shell runs.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `filters` | array |  |
| `categories` | array |  |

The function also works while the session is locked.

### lock

#### lock.lock

```text
lambentctl lock lock
```

Locks the session.

| Error | Meaning |
| --- | --- |
| `NOT_SUPPORTED` | The compositor cannot lock the session. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

The function also works while the session is locked.

#### lock.status

```text
lambentctl lock status
```

The state of the lock.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `locked` | boolean | The session is locked, or the lock starts. |
| `state` | string | The step of the lock screen: unlocked, locking, locked, authenticating or releasing. |
| `supported` | boolean | The compositor can lock the session. |

The function also works while the session is locked.

#### lock.lockedChanged

```text
lambentctl subscribe lock.lockedChanged
```

The session locked or unlocked.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | locked, as status gives it. |

This is an event. With `--initial`, the state comes from `lock.status`.

#### lock.stateChanged

```text
lambentctl subscribe lock.stateChanged
```

The lock screen is at another step, or the compositor can lock the session now, or cannot.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | state and supported, as status gives them. |

This is an event. With `--initial`, the state comes from `lock.status`.

### media

#### media.list

```text
lambentctl media list
```

Every player.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `player` | string |  |
| `name` | string |  |
| `state` | string | playing, paused or stopped. |

The function also works while the session is locked.

#### media.status

```text
lambentctl media status [player]
```

The state of a player and its track.

| Argument | Value | Description |
| --- | --- | --- |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `player` | string |  |
| `state` | string | playing, paused or stopped. |
| `position` | number in s |  |
| `length` | number in s | 0: the player does not tell it. |
| `shuffle` | boolean |  |
| `loop` | string | none, track or playlist. |
| `volume` | integer in % |  |
| `canSeek` | boolean |  |
| `canGoNext` | boolean |  |
| `canGoPrevious` | boolean |  |
| `title` | string; not in a reduced answer |  |
| `artist` | string; not in a reduced answer |  |
| `album` | string; not in a reduced answer |  |
| `artUrl` | string; not in a reduced answer | The address of the picture. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |

While the session is locked, the function does less.

#### media.play

```text
lambentctl media play [player]
```

Starts the player.

| Argument | Value | Description |
| --- | --- | --- |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.pause

```text
lambentctl media pause [player]
```

Pauses the player.

| Argument | Value | Description |
| --- | --- | --- |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.playPause

```text
lambentctl media playPause [player]
```

Pauses the player, or starts it again.

| Argument | Value | Description |
| --- | --- | --- |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.stop

```text
lambentctl media stop [player]
```

Stops the player.

| Argument | Value | Description |
| --- | --- | --- |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.next

```text
lambentctl media next [player]
```

Goes to the next track.

| Argument | Value | Description |
| --- | --- | --- |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.previous

```text
lambentctl media previous [player]
```

Goes to the previous track.

| Argument | Value | Description |
| --- | --- | --- |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.seek

```text
lambentctl media seek <seconds> [player]
```

Moves in the track.

| Argument | Value | Description |
| --- | --- | --- |
| `seconds` | number in s; from -604800 to 604800 | The step. A negative number goes back. |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.setPosition

```text
lambentctl media setPosition <seconds> [player]
```

Goes to a position in the track.

| Argument | Value | Description |
| --- | --- | --- |
| `seconds` | number in s; from 0 to 604800 | The time from the start, up to the length of the track. |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.setShuffle

```text
lambentctl media setShuffle <shuffle> [player]
```

Turns the random order on or off.

| Argument | Value | Description |
| --- | --- | --- |
| `shuffle` | boolean | True turns it on. |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.setLoop

```text
lambentctl media setLoop <mode> [player]
```

Sets what the player repeats.

| Argument | Value | Description |
| --- | --- | --- |
| `mode` | string; one of: none, track, playlist | What it repeats. |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.setVolume

```text
lambentctl media setVolume <percent> [player]
```

Sets the volume of the player.

| Argument | Value | Description |
| --- | --- | --- |
| `percent` | integer in %; from 0 to 100 | The volume. |
| `player` | string; default "" | The ID of a player. An empty text is the player that the media panel shows. |

| Error | Meaning |
| --- | --- |
| `NO_PLAYER` | No player has the ID, or there is none. |
| `NOT_SUPPORTED` | The player cannot do this now. |

The function also works while the session is locked.

#### media.changed

```text
lambentctl subscribe media.changed
```

The player that an empty ID means is another one, or has another state or track. The event does not tell the track, and the position alone brings no event. It also comes after an unlock, when status left the track out.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | player, state, shuffle, loop, volume, canSeek, canGoNext and canGoPrevious. player is empty when there is none. |

This is an event. With `--initial`, the state comes from `media.status`.

#### media.playersChanged

```text
lambentctl subscribe media.playersChanged
```

A player comes, goes, or has another name or state.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | array | The players, as list gives them. |

This is an event. With `--initial`, the state comes from `media.list`.

### network

#### network.status

```text
lambentctl network status
```

The connections of the computer. No event tells a change of the signal strength alone, because it changes all the time.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `connectivity` | string | full, limited, portal (a page asks for a login), none or unknown. |
| `wifi` | object | The connected Wi-Fi network. null: none. |
| `wifi.ssid` | string; not in a reduced answer | The name of the network. |
| `wifi.strength` | integer in % |  |
| `wired` | boolean | A network cable is connected. |
| `wwan` | boolean | Mobile data is connected. |

While the session is locked, the function does less.

#### network.accessPoints

```text
lambentctl network accessPoints
```

The Wi-Fi networks that the computer found, the strongest one first. A network with several access points is one entry. scan searches again.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `ssid` | string; not in a reduced answer | The name of the network. |
| `strength` | integer in % |  |
| `secured` | boolean | The network needs a password or a login. |
| `saved` | boolean | NetworkManager has a connection for it, so connect needs no password. |
| `connected` | boolean |  |

While the session is locked, the function does less.

#### network.connections

```text
lambentctl network connections
```

The saved connections of NetworkManager.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string; not in a reduced answer | The UUID of the connection. |
| `name` | string; not in a reduced answer |  |
| `type` | string | The type of NetworkManager, such as 802-11-wireless. |
| `active` | boolean | The connection is in use. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | NetworkManager does not run or gave no answer. |

While the session is locked, the function does less. The answer can take 12 seconds.

#### network.scan

```text
lambentctl network scan
```

Searches for Wi-Fi networks, and answers when the search ends.

Result: array. The networks, as accessPoints gives them.

| Field | Value | Description |
| --- | --- | --- |
| `ssid` | string; not in a reduced answer | The name of the network. |
| `strength` | integer in % |  |
| `secured` | boolean | The network needs a password or a login. |
| `saved` | boolean | NetworkManager has a connection for it, so connect needs no password. |
| `connected` | boolean |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | NetworkManager does not run, or Wi-Fi is off or not there. |
| `BUSY` | Another search runs. |
| `CALL_FAILED` | NetworkManager refused the search, for example a short time after the last one, or it did not end in 10 seconds. |

While the session is locked, the call fails. The answer can take 12 seconds.

#### network.connect

```text
lambentctl network connect <ssid>
```

Connects to a Wi-Fi network that is saved or open, and answers when it is connected. It takes no password. This can end a remote session.

| Argument | Value | Description |
| --- | --- | --- |
| `ssid` | string | The name of the network, as accessPoints gives it. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `connectivity` | string | full, limited, portal (a page asks for a login), none or unknown. |
| `wifi` | object | The connected Wi-Fi network. null: none. |
| `wifi.ssid` | string; not in a reduced answer | The name of the network. |
| `wifi.strength` | integer in % |  |
| `wired` | boolean | A network cable is connected. |
| `wwan` | boolean | Mobile data is connected. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | NetworkManager does not run, or Wi-Fi is off or not there. |
| `BUSY` | Another change of the connection waits for its answer. |
| `NO_NETWORK` | The computer found no network with this name, or the saved network has a password and the one that it found has none. |
| `PASSWORD_REQUIRED` | The network needs a password or a login that is not saved, or the saved one is not correct. Connect in the network panel. |
| `CANCELED` | disconnect came before the network was connected. |
| `CALL_FAILED` | The network did not connect in 60 seconds, or NetworkManager refused. |

While the session is locked, the call fails. The answer can take 62 seconds.

#### network.disconnect

```text
lambentctl network disconnect
```

Disconnects Wi-Fi, also while it connects. Wi-Fi stays on, but the computer joins no network by itself until you connect one. This can end a remote session.

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `connectivity` | string | full, limited, portal (a page asks for a login), none or unknown. |
| `wifi` | object | The connected Wi-Fi network. null: none. |
| `wifi.ssid` | string; not in a reduced answer | The name of the network. |
| `wifi.strength` | integer in % |  |
| `wired` | boolean | A network cable is connected. |
| `wwan` | boolean | Mobile data is connected. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | NetworkManager does not run, or Wi-Fi is off or not there. |
| `BUSY` | Another disconnect waits for its answer. |
| `CALL_FAILED` | NetworkManager refused, or Wi-Fi was still connected after 10 seconds. |

While the session is locked, the call fails. The answer can take 12 seconds.

#### network.changed

```text
lambentctl subscribe network.changed
```

The computer has another connectivity, Wi-Fi network, cable or mobile connection. A change of the signal strength alone brings no event. It also comes after an unlock, when status, accessPoints or connections left out the names.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it, but without the name of the network, and connected, which is true while a connection carries the traffic. |

This is an event. With `--initial`, the state comes from `network.status`.

#### network.accessPointsChanged

```text
lambentctl subscribe network.accessPointsChanged
```

A network comes, goes or changes. A change of the signal strength alone brings no event. It also comes after an unlock, when accessPoints left out the names.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | array | The networks, as accessPoints gives them, but without the names. |

This is an event. With `--initial`, the state comes from `network.accessPoints`.

#### network.connectionsChanged

```text
lambentctl subscribe network.connectionsChanged
```

A saved connection comes, goes or changes, or a device starts or ends a connection. The shell does not follow the VPN connections, so the start or the end of one can bring no event. It also comes after an unlock, when connections left out the names.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | count, the number of the saved connections. |

This is an event. With `--initial`, the state comes from `network.connections`.

### nightlight

#### nightlight.status

```text
lambentctl nightlight status
```

The state of the night light. It does not tell the location.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

The function also works while the session is locked.

#### nightlight.setEnabled

```text
lambentctl nightlight setEnabled <enabled>
```

Turns the night light on or off.

| Argument | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | true turns the night light on. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved, so nothing changed. |
| `UNAVAILABLE` | The compositor does not let the shell change the colors. |

The value is saved. The function also works while the session is locked.

#### nightlight.toggle

```text
lambentctl nightlight toggle
```

Turns the night light on, or off.

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved, so nothing changed. |
| `UNAVAILABLE` | The compositor does not let the shell change the colors. |

The value is saved. The function also works while the session is locked.

#### nightlight.setPaused

```text
lambentctl nightlight setPaused <paused>
```

Pauses the night light, or continues it. With a schedule, the pause ends at the next change.

| Argument | Value | Description |
| --- | --- | --- |
| `paused` | boolean | true pauses the night light. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The compositor does not let the shell change the colors. |
| `NOT_SUPPORTED` | The night light is off, so there is nothing to pause. |

The value is temporary. The function also works while the session is locked.

#### nightlight.setTemperature

```text
lambentctl nightlight setTemperature <kelvin>
```

Sets how warm the colors of the night are.

| Argument | Value | Description |
| --- | --- | --- |
| `kelvin` | integer in K; from 1000 to 6500 | The color temperature. A lower one is warmer. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved, so nothing changed. |

The value is saved. The function also works while the session is locked.

#### nightlight.setSchedule

```text
lambentctl nightlight setSchedule <name>
```

Sets when the night light runs.

| Argument | Value | Description |
| --- | --- | --- |
| `name` | string; one of: manual, custom, automatic | manual: while it is on. custom: between two times. automatic: from sunset to sunrise. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved, so nothing changed. |
| `LOCATION_REQUIRED` | The schedule automatic needs a location. Set it with setLocation. |

The value is saved. The function also works while the session is locked.

#### nightlight.setTimes

```text
lambentctl nightlight setTimes <morning> <evening>
```

Sets the times of the schedule custom, and chooses it.

| Argument | Value | Description |
| --- | --- | --- |
| `morning` | string | The end of the night, such as 06:30. |
| `evening` | string | The start of the night, such as 21:00. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved, so nothing changed. |

The value is saved. The function also works while the session is locked.

#### nightlight.setLocation

```text
lambentctl nightlight setLocation <latitude> <longitude>
```

Sets the place for the times of sunset and sunrise.

| Argument | Value | Description |
| --- | --- | --- |
| `latitude` | number in deg; from -90 to 90 | The degrees north of the equator. |
| `longitude` | number in deg; from -180 to 180 | The degrees east of Greenwich. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The compositor lets the shell change the colors. |
| `enabled` | boolean |  |
| `running` | boolean | The screen has warm colors now. |
| `paused` | boolean |  |
| `temperature` | integer in K |  |
| `schedule` | string | manual, custom or automatic. |
| `morning` | string | The end of the night in the schedule custom, such as 06:00. |
| `evening` | string | The start of the night in the schedule custom, such as 18:00. |
| `needsLocation` | boolean | The schedule is automatic, but no location is set. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The settings were not saved, so nothing changed. |

The value is saved. The function also works while the session is locked.

#### nightlight.changed

```text
lambentctl subscribe nightlight.changed
```

The night light has another state.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `nightlight.status`.

### notifications

#### notifications.send

```text
lambentctl notifications send <summary> <body> [options]
```

Sends a notification.

| Argument | Value | Description |
| --- | --- | --- |
| `summary` | string | The title. |
| `body` | string | The text below the title, or an empty text. |
| `options` | object; default {} | icon is the name or the path of an icon. urgency is low, normal or critical. timeout is the time of the popup in milliseconds, and 0 is no limit. replacesId is the ID of the notification that this one replaces. |

Result: object. id is the ID of the notification.

The function also works while the session is locked.

#### notifications.status

```text
lambentctl notifications status
```

The number of notifications in the list, and do not disturb.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `count` | integer |  |
| `unread` | integer |  |
| `doNotDisturb` | boolean |  |
| `doNotDisturbUntil` | string | The end in UTC, as ISO 8601. null when it is off or has no end. |
| `canUndo` | boolean | undoClear can bring notifications back. |

The function also works while the session is locked.

#### notifications.list

```text
lambentctl notifications list [limit]
```

The notifications in the list. The newest one is first.

| Argument | Value | Description |
| --- | --- | --- |
| `limit` | integer; from 1 to 50; default 20 | The maximum number of notifications. |

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | integer |  |
| `app` | string | The ID of the app for setRule. |
| `name` | string | The name of the app. |
| `summary` | string |  |
| `body` | string |  |
| `time` | string | In UTC, as ISO 8601. |
| `urgency` | string | low, normal or critical. |
| `unread` | boolean |  |
| `actions` | array | key and label of each action. Empty when the app waits for no answer anymore. |

While the session is locked, the call fails.

#### notifications.setDoNotDisturb

```text
lambentctl notifications setDoNotDisturb <enabled> [minutes]
```

Turns do not disturb on or off. A critical notification always shows.

| Argument | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | true turns it on. |
| `minutes` | integer in min; from 0 to 1440; default 0 | It ends by itself after this time. 0 is no end. |

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `count` | integer |  |
| `unread` | integer |  |
| `doNotDisturb` | boolean |  |
| `doNotDisturbUntil` | string | The end in UTC, as ISO 8601. null when it is off or has no end. |
| `canUndo` | boolean | undoClear can bring notifications back. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The change was not saved, and nothing changed. |

The value is saved. While the session is locked, the call fails.

#### notifications.toggleDoNotDisturb

```text
lambentctl notifications toggleDoNotDisturb
```

Turns do not disturb off, or on with no end.

Result: object. The new state.

| Field | Value | Description |
| --- | --- | --- |
| `count` | integer |  |
| `unread` | integer |  |
| `doNotDisturb` | boolean |  |
| `doNotDisturbUntil` | string | The end in UTC, as ISO 8601. null when it is off or has no end. |
| `canUndo` | boolean | undoClear can bring notifications back. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The change was not saved, and nothing changed. |

The value is saved. While the session is locked, the call fails.

#### notifications.dismiss

```text
lambentctl notifications dismiss <id>
```

Removes a notification from the list. undoClear brings it back.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | integer; from 1 to 2147483647 | The ID of the notification. |

| Error | Meaning |
| --- | --- |
| `NO_NOTIFICATION` | The list has no notification with the ID, or it is empty. |

While the session is locked, the call fails.

#### notifications.dismissLatest

```text
lambentctl notifications dismissLatest
```

Removes the newest notification from the list. undoClear brings it back.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `id` | integer |  |

| Error | Meaning |
| --- | --- |
| `NO_NOTIFICATION` | The list has no notification with the ID, or it is empty. |

While the session is locked, the call fails.

#### notifications.markAllRead

```text
lambentctl notifications markAllRead
```

Marks each notification as read.

While the session is locked, the call fails.

#### notifications.clear

```text
lambentctl notifications clear
```

Removes each notification from the list. undoClear brings them back.

While the session is locked, the call fails.

#### notifications.undoClear

```text
lambentctl notifications undoClear
```

Brings back what the last clear or dismiss removed.

| Error | Meaning |
| --- | --- |
| `NO_NOTIFICATION` | There is nothing to bring back. |

While the session is locked, the call fails.

#### notifications.invoke

```text
lambentctl notifications invoke <id> [action]
```

Runs an action of a notification.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | integer; from 1 to 2147483647 | The ID of the notification. |
| `action` | string; default "default" | The key of the action, from list. Most apps use default to open the notification. |

| Error | Meaning |
| --- | --- |
| `NO_NOTIFICATION` | The list has no notification with the ID, or it is empty. |
| `NOT_SUPPORTED` | The app waits for no answer anymore, or the action needs a text. |
| `BUSY` | An action of the notification still starts. |

While the session is locked, the call fails.

#### notifications.rules

```text
lambentctl notifications rules
```

The rule of each app that has one.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `app` | string | The ID of the app. |
| `name` | string |  |
| `suppress` | boolean | The app shows no popup. |
| `timeout` | integer in ms | The time of the popup. -1 is the time of the app, and 0 is no limit. |

While the session is locked, the call fails.

#### notifications.setRule

```text
lambentctl notifications setRule <app> <suppress> [timeout]
```

Sets the rule of an app. It replaces the rule that the app has.

| Argument | Value | Description |
| --- | --- | --- |
| `app` | string | The ID of the app, from list, or the name in its rule. |
| `suppress` | boolean | true shows no popup of the app. |
| `timeout` | integer in ms; from -1 to 3600000; default -1 | The time of the popup. -1 is the time of the app, and 0 is no limit. |

Result: object. The rule from before, or an empty object.

| Field | Value | Description |
| --- | --- | --- |
| `app` | string | The ID of the app. |
| `name` | string |  |
| `suppress` | boolean | The app shows no popup. |
| `timeout` | integer in ms | The time of the popup. -1 is the time of the app, and 0 is no limit. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The change was not saved, and nothing changed. |
| `CALL_FAILED` | There are too many rules. |

The value is saved. While the session is locked, the call fails.

#### notifications.removeRule

```text
lambentctl notifications removeRule <app>
```

Removes the rule of an app.

| Argument | Value | Description |
| --- | --- | --- |
| `app` | string | The ID of the app, or the name in its rule. |

| Error | Meaning |
| --- | --- |
| `WRITE_FAILED` | The change was not saved, and nothing changed. |
| `NO_APP` | The app has no rule. |

The value is saved. While the session is locked, the call fails.

#### notifications.changed

```text
lambentctl subscribe notifications.changed
```

The list or do not disturb changed.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The same fields as status. |

This is an event. With `--initial`, the state comes from `notifications.status`.

#### notifications.rulesChanged

```text
lambentctl subscribe notifications.rulesChanged
```

The rules of the apps changed. The event does not tell the apps.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | count, the number of the rules. |

This is an event. With `--initial`, the state comes from `notifications.rules`.

#### notifications.listChanged

```text
lambentctl subscribe notifications.listChanged
```

A notification comes, goes, changes or is read. The event does not tell its text or its app.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | count, the number of the notifications, and unread, how many are not read. |

This is an event. With `--initial`, the state comes from `notifications.list`.

### osd

#### osd.show

```text
lambentctl osd show <kind> <value> [muted] [output]
```

Shows a value for a short time.

| Argument | Value | Description |
| --- | --- | --- |
| `kind` | string; one of: volume, brightness, keyboard, mic, micLevel, caps | What the value belongs to. |
| `value` | integer | The value in percent. For mic and caps, 0 is off and another number is on. |
| `muted` | boolean; default false | Shows volume, mic or micLevel as off. The other kinds ignore it. |
| `output` | string; default "" | The name of the monitor. An empty text is every monitor. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | Another dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `PANEL_OPEN` | A panel of the bar is open in the place of the display. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### osd.showText

```text
lambentctl osd showText <icon> <text> [output]
```

Shows a line of text for a short time.

| Argument | Value | Description |
| --- | --- | --- |
| `icon` | string | The name of an icon, such as camera or audio-headphones. An unknown name gives a general icon. |
| `text` | string | The text. |
| `output` | string; default "" | The name of the monitor. An empty text is every monitor. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | Another dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `PANEL_OPEN` | A panel of the bar is open in the place of the display. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

### panels

#### panels.status

```text
lambentctl panels status
```

The surface that the user opened. A display and a popup do not count.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `open` | string | The ID of the panel, or launcher, cheatsheet, dashboard, app-windows or more-apps. An empty text when nothing is open. |
| `page` | string | An empty text for a panel with no pages, and for the first page of quick-settings. |
| `output` | string | The name of the monitor. An empty text for the overview of Phosphor, which is on every monitor. |

The function also works while the session is locked.

#### panels.show

```text
lambentctl panels show <id> [page] [output]
```

Opens a panel. A panel that is open stays open.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string; one of: quick-settings, power, status, whats-new, notifications, network, bluetooth, audio, battery, media, clock, tray, systemmetrics, appearance | The panel. |
| `page` | string; default "" | The page of the panel. An empty text is the first one. quick-settings has the pages network, bluetooth, audio, microphone, nightlight, power, airplane, darkmode, wallpaper, battery, focus, awake. status has settings, overflow and the ID of each status icon. |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | A dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### panels.toggle

```text
lambentctl panels toggle <id> [page] [output]
```

Opens a panel, or closes it when it is open. An open panel on another monitor or with another page changes to the one that the call names.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string; one of: quick-settings, power, status, whats-new, notifications, network, bluetooth, audio, battery, media, clock, tray, systemmetrics, appearance | The panel. |
| `page` | string; default "" | The page of the panel. An empty text is the first one. quick-settings has the pages network, bluetooth, audio, microphone, nightlight, power, airplane, darkmode, wallpaper, battery, focus, awake. status has settings, overflow and the ID of each status icon. |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `DIALOG_OPEN` | A dialog is open. |
| `NO_OUTPUT` | No monitor has the name. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### panels.hide

```text
lambentctl panels hide [id]
```

Closes a panel. notifications also closes each popup. With changes that are not saved, Appearance asks the user first.

| Argument | Value | Description |
| --- | --- | --- |
| `id` | string; one of: quick-settings, power, status, whats-new, notifications, network, bluetooth, audio, battery, media, clock, tray, systemmetrics, appearance, ; default "" | The panel. An empty text is the open panel of the bar and Appearance. |

The function also works while the session is locked.

#### panels.list

```text
lambentctl panels list
```

The panels that show takes, with their pages. They stay the same while the shell runs. The order of the pages follows the settings of the bar, and the event appearance.settingsChanged tells them. A preview in Appearance can change the order without an event.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `id` | string |  |
| `pages` | array | Empty for a panel with no pages. |

The function also works while the session is locked.

#### panels.changed

```text
lambentctl subscribe panels.changed
```

A panel opens or closes, or shows another page or monitor.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `panels.status`.

### powerprofile

#### powerprofile.status

```text
lambentctl powerprofile status
```

The power profile of the machine.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `available` | boolean | The power profile service is there. |
| `profile` | string | null: not known. |
| `profiles` | array | The profiles that the machine has. |
| `degraded` | string | Why the profile performance is slower now, as the service tells it. null: it is not. |

The function also works while the session is locked.

#### powerprofile.set

```text
lambentctl powerprofile set <profile>
```

Chooses a power profile.

| Argument | Value | Description |
| --- | --- | --- |
| `profile` | string; one of: power-saver, balanced, performance | The profile. A machine can have only some of them. |

Result: object. The new profile.

| Field | Value | Description |
| --- | --- | --- |
| `profile` | string |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | There is no power profile service, or it refused the change or gave no answer. |
| `BUSY` | Another change waits for its answer. |
| `NOT_SUPPORTED` | The machine does not have the profile. |

The function also works while the session is locked. The answer can take 12 seconds.

#### powerprofile.cycle

```text
lambentctl powerprofile cycle
```

Chooses the next power profile, and the first one after the last.

Result: object. The new profile.

| Field | Value | Description |
| --- | --- | --- |
| `profile` | string |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | There is no power profile service, or it refused the change or gave no answer. |
| `BUSY` | Another change waits for its answer. |

The function also works while the session is locked. The answer can take 12 seconds.

#### powerprofile.changed

```text
lambentctl subscribe powerprofile.changed
```

The power profile, or the list of them, is another one.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `powerprofile.status`.

### radios

#### radios.status

```text
lambentctl radios status
```

The state of the radios.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `airplaneMode` | boolean |  |
| `wifi` | object |  |
| `wifi.available` | boolean | The computer has Wi-Fi. |
| `wifi.enabled` | boolean |  |
| `bluetooth` | object |  |
| `bluetooth.available` | boolean | The computer has Bluetooth. |
| `bluetooth.enabled` | boolean |  |
| `wwan` | object |  |
| `wwan.available` | boolean | The computer has a modem for mobile data. |
| `wwan.enabled` | boolean |  |
| `restoreAvailable` | boolean | restore can set the radios as they were before airplane mode. |

The function also works while the session is locked.

#### radios.setAirplaneMode

```text
lambentctl radios setAirplaneMode <enabled>
```

Turns every radio off, or sets each one as it was before. This can end a remote session, or disconnect a Bluetooth keyboard or mouse.

| Argument | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | true turns the radios off. |

Result: object. The state before and after the change, as status gives it.

| Field | Value | Description |
| --- | --- | --- |
| `previous` | object |  |
| `state` | object |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The computer has no such radio, its service does not run, or a switch of the computer turns the radio off. |
| `BUSY` | Another change of the radios waits for its answer. |
| `CALL_FAILED` | A service refused the change or did not confirm it in 10 seconds, or another radio came on during airplane mode. Some radios can have changed. |

While the session is locked, the call fails. The answer can take 12 seconds.

#### radios.setWifi

```text
lambentctl radios setWifi <enabled>
```

Turns Wi-Fi on or off. Wi-Fi on ends airplane mode, and the other radios stay off. This can end a remote session, or disconnect a Bluetooth keyboard or mouse.

| Argument | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | true turns Wi-Fi on. |

Result: object. The state before and after the change, as status gives it.

| Field | Value | Description |
| --- | --- | --- |
| `previous` | object |  |
| `state` | object |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The computer has no such radio, its service does not run, or a switch of the computer turns the radio off. |
| `BUSY` | Another change of the radios waits for its answer. |
| `CALL_FAILED` | A service refused the change or did not confirm it in 10 seconds, or another radio came on during airplane mode. Some radios can have changed. |

While the session is locked, the call fails. The answer can take 12 seconds.

#### radios.setBluetooth

```text
lambentctl radios setBluetooth <enabled>
```

Turns Bluetooth on or off. Airplane mode stays on when Bluetooth goes on. This can end a remote session, or disconnect a Bluetooth keyboard or mouse.

| Argument | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | true turns Bluetooth on. |

Result: object. The state before and after the change, as status gives it.

| Field | Value | Description |
| --- | --- | --- |
| `previous` | object |  |
| `state` | object |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The computer has no such radio, its service does not run, or a switch of the computer turns the radio off. |
| `BUSY` | Another change of the radios waits for its answer. |
| `CALL_FAILED` | A service refused the change or did not confirm it in 10 seconds, or another radio came on during airplane mode. Some radios can have changed. |

While the session is locked, the call fails. The answer can take 12 seconds.

#### radios.setWwan

```text
lambentctl radios setWwan <enabled>
```

Turns mobile data on or off. Mobile data on ends airplane mode, and the other radios stay off. This can end a remote session, or disconnect a Bluetooth keyboard or mouse.

| Argument | Value | Description |
| --- | --- | --- |
| `enabled` | boolean | true turns mobile data on. |

Result: object. The state before and after the change, as status gives it.

| Field | Value | Description |
| --- | --- | --- |
| `previous` | object |  |
| `state` | object |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The computer has no such radio, its service does not run, or a switch of the computer turns the radio off. |
| `BUSY` | Another change of the radios waits for its answer. |
| `CALL_FAILED` | A service refused the change or did not confirm it in 10 seconds, or another radio came on during airplane mode. Some radios can have changed. |

While the session is locked, the call fails. The answer can take 12 seconds.

#### radios.restore

```text
lambentctl radios restore
```

Sets each radio as it was before airplane mode, also after a change that failed. This can end a remote session, or disconnect a Bluetooth keyboard or mouse.

Result: object. The state before and after the change, as status gives it.

| Field | Value | Description |
| --- | --- | --- |
| `previous` | object |  |
| `state` | object |  |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The computer has no such radio, its service does not run, or a switch of the computer turns the radio off. |
| `BUSY` | Another change of the radios waits for its answer. |
| `CALL_FAILED` | A service refused the change or did not confirm it in 10 seconds, or another radio came on during airplane mode. Some radios can have changed. |
| `NOT_SUPPORTED` | There is no earlier state to go back to. |

While the session is locked, the call fails. The answer can take 12 seconds.

#### radios.changed

```text
lambentctl subscribe radios.changed
```

A radio or airplane mode has another state.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `radios.status`.

### session

#### session.status

```text
lambentctl session status
```

What the computer can do. The system can ask for a password first. There is no event, because the system does not tell when an answer changes. Ask before each use.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `canSuspend` | boolean | The computer can sleep. |
| `canHibernate` | boolean | The computer can save its memory to the disk and turn off. |
| `canReboot` | boolean | The computer can start again. |
| `canPowerOff` | boolean | The computer can turn off. |

| Error | Meaning |
| --- | --- |
| `UNAVAILABLE` | The service of the system for the session, logind, does not answer. |

The function also works while the session is locked. The answer can take 5 seconds.

#### session.suspend

```text
lambentctl session suspend
```

Lets the computer sleep. The session locks first, unless the settings turn that off. The policy of the system can ask for a password first, such as for a session that is not active. The call then waits for the user, for 10 minutes at most. While the session is locked, nothing asks.

| Error | Meaning |
| --- | --- |
| `NOT_SUPPORTED` | The computer cannot do it. |
| `BLOCKED` | An app or a program does not let it happen. The detail has the ID of the app or the name of the program as app, which can be empty. It has the reason too, when there is one and the session is not locked. |
| `CALL_FAILED` | The system refused it. |
| `UNAVAILABLE` | The service of the system for the session, logind, does not answer. |

The function also works while the session is locked. The answer can take 624 seconds.

#### session.hibernate

```text
lambentctl session hibernate
```

Saves the memory to the disk and turns the computer off. The session locks first, unless the settings turn that off. The policy of the system can ask for a password first, such as for a session that is not active. The call then waits for the user, for 10 minutes at most. While the session is locked, nothing asks.

| Error | Meaning |
| --- | --- |
| `NOT_SUPPORTED` | The computer cannot do it. |
| `BLOCKED` | An app or a program does not let it happen. The detail has the ID of the app or the name of the program as app, which can be empty. It has the reason too, when there is one and the session is not locked. |
| `CALL_FAILED` | The system refused it. |
| `UNAVAILABLE` | The service of the system for the session, logind, does not answer. |

The function also works while the session is locked. The answer can take 624 seconds.

#### session.logout

```text
lambentctl session logout [confirm]
```

Ends the session. The apps get the time to save first. The answer comes when they agree, before the session ends. An app can stop the logout. One that has an ID and does not answer in time cannot.

| Argument | Value | Description |
| --- | --- | --- |
| `confirm` | boolean; default false | true ends the session and closes its apps. Without it, nothing changes. |

| Error | Meaning |
| --- | --- |
| `NOT_CONFIRMED` | confirm is not true. |
| `CANCELED` | An app stopped the logout. The detail has its ID as app. |
| `CALL_FAILED` | The session already ends in another way. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails. The answer can take 15 seconds.

#### session.reboot

```text
lambentctl session reboot [confirm]
```

Starts the computer again. The apps get the time to save first. The policy of the system can ask for a password first, such as for a session that is not active. The call then waits for the user, for 10 minutes at most. While the session is locked, nothing asks.

| Argument | Value | Description |
| --- | --- | --- |
| `confirm` | boolean; default false | true closes all apps and starts the computer again. Without it, nothing changes. |

| Error | Meaning |
| --- | --- |
| `NOT_CONFIRMED` | confirm is not true. |
| `NOT_SUPPORTED` | The computer cannot do it. |
| `BLOCKED` | An app or a program does not let it happen. The detail has the ID of the app or the name of the program as app, which can be empty. It has the reason too, when there is one and the session is not locked. |
| `CALL_FAILED` | The system refused it. |
| `UNAVAILABLE` | The service of the system for the session, logind, does not answer. |

While the session is locked, the call fails. The answer can take 624 seconds.

#### session.powerOff

```text
lambentctl session powerOff [confirm]
```

Turns the computer off. The apps get the time to save first. The policy of the system can ask for a password first, such as for a session that is not active. The call then waits for the user, for 10 minutes at most. While the session is locked, nothing asks.

| Argument | Value | Description |
| --- | --- | --- |
| `confirm` | boolean; default false | true closes all apps and turns the computer off. Without it, nothing changes. |

| Error | Meaning |
| --- | --- |
| `NOT_CONFIRMED` | confirm is not true. |
| `NOT_SUPPORTED` | The computer cannot do it. |
| `BLOCKED` | An app or a program does not let it happen. The detail has the ID of the app or the name of the program as app, which can be empty. It has the reason too, when there is one and the session is not locked. |
| `CALL_FAILED` | The system refused it. |
| `UNAVAILABLE` | The service of the system for the session, logind, does not answer. |

While the session is locked, the call fails. The answer can take 624 seconds.

### shell

#### shell.status

```text
lambentctl shell status
```

The version of the shell, and what it is connected to.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `version` | string | The version of Lambent. |
| `compositor` | object | The compositor. |
| `compositor.name` | string | phosphor, or the name of the desktop in XDG_CURRENT_DESKTOP. |
| `compositor.connected` | boolean | The shell uses the socket of Phosphor. |
| `outputs` | array | The names of the monitors. |
| `portals` | boolean | The portals of the shell are on the session bus. |

The function also works while the session is locked.

#### shell.reload

```text
lambentctl shell reload
```

Loads the scene of the shell again. Each open panel and dialog closes.

While the session is locked, the call fails.

#### shell.changed

```text
lambentctl subscribe shell.changed
```

The shell has another compositor connection or another list of monitors, or its portals came or went.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `shell.status`.

### tray

#### tray.status

```text
lambentctl tray status
```

The number of background apps in the tray.

Result: object.

| Field | Value | Description |
| --- | --- | --- |
| `count` | integer | The number of apps. It is 0 when the bar has no tray and its panel is closed. |

While the session is locked, the call fails.

#### tray.list

```text
lambentctl tray list
```

The background apps in the order of the tray, also the ones that the user hides.

Result: array.

| Field | Value | Description |
| --- | --- | --- |
| `key` | string | Names the app for activate and menu, until the app ends. |
| `title` | string |  |
| `status` | string | active, passive or attention. |
| `hasMenu` | boolean | The app sends a menu that the shell shows. Without it, menu asks the app to show its own. |

While the session is locked, the call fails.

#### tray.activate

```text
lambentctl tray activate <key>
```

Activates an app, as a click on its icon does. An app that has only a menu opens it.

| Argument | Value | Description |
| --- | --- | --- |
| `key` | string | The key of the app. list gives it. |

| Error | Meaning |
| --- | --- |
| `NO_TRAY_APP` | The tray has no app with the key. |
| `DIALOG_OPEN` | A dialog is open. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### tray.menu

```text
lambentctl tray menu <key> [output]
```

Opens the menu of an app.

| Argument | Value | Description |
| --- | --- | --- |
| `key` | string | The key of the app. list gives it. |
| `output` | string; default "" | The name of the monitor. An empty text is the focused one. |

| Error | Meaning |
| --- | --- |
| `NO_TRAY_APP` | The tray has no app with the key. |
| `NO_OUTPUT` | No monitor has the name. |
| `DIALOG_OPEN` | A dialog is open. |
| `UNAVAILABLE` | The shell shows no surfaces now. |

While the session is locked, the call fails.

#### tray.changed

```text
lambentctl subscribe tray.changed
```

An app comes into the tray or leaves it.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | The new state, as status gives it. |

This is an event. With `--initial`, the state comes from `tray.status`.

#### tray.listChanged

```text
lambentctl subscribe tray.listChanged
```

An app comes into the tray, leaves it, or has another place, title, status or menu. The event does not tell the app.

| Argument | Value | Description |
| --- | --- | --- |
| `state` | object | count, the number of the apps. |

This is an event. With `--initial`, the state comes from `tray.list`.

## Exit codes

| Code | Meaning |
| --- | --- |
| `0` | Success, also when a function returns false. |
| `1` | An error from the server, or another failure. Also a connection that ended after the call went out. |
| `2` | Wrong usage. |
| `3` | No connection. The call did not go out. |
| `4` | No answer in time. The call can still run. |

## Environment

| Variable | Meaning |
| --- | --- |
| `LAMBENT_SOCKET` | The path of the socket of the shell. The shell and `lambentctl` both read it. |
| `XDG_RUNTIME_DIR` | The directory of the socket `lambent.sock` when `LAMBENT_SOCKET` is not set. |

## Examples

Open the launcher, or close it:

```text
lambentctl launcher toggle
```

Open the sound page of the quick settings on one monitor:

```text
lambentctl call panels.show quick-settings audio --arg output=DP-1
```

Turn the volume down by 5 percent, with no display on the screen:

```text
lambentctl call audio.changeVolume --arg delta=-5 --arg showOsd=false
```

Send a notification and print its ID:

```text
lambentctl call notifications.send Build done --field id
```

Print each change of the appearance, and the current appearance first:

```text
lambentctl subscribe appearance.changed --initial
```

## See also

- [Run Lambent](<RUN.md>)
