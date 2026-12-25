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

| Subcommand | What it does |
| --- | --- |
| `call <target>.<fn> [value...]` | Calls a function on a target and prints the return value. `lambentctl <target> <fn> [value...]` does the same |
| `list` | Prints the id of each registered target |
| `schema <target>` | Prints the JSON Schema of a target |
| `subscribe <target>.<signal>` | Prints the JSON events of a signal until you push Ctrl+C |
| `batch` | Reads one call from each line of its input and makes them on one connection |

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

The target `appearance` changes the look of the shell. A compositor bind can run these commands. While Appearance is
open, each command is a step of its preview.

| Command | What it does |
| --- | --- |
| `lambentctl call appearance.show` | Opens Appearance |
| `lambentctl call appearance.colorMode --arg mode=dark` | Sets the color mode: `dark`, `light` or `system` to follow the system. `system` fails with `UNAVAILABLE` when the settings portal does not answer. When no backend has a color scheme, the shell keeps the mode that it had |
| `lambentctl call appearance.palette --arg name=wallpaper` | Sets the palette: `spectrum`, `midnight`, `ember-bright`, `paper`, `fjord`, `ember`, `wallpaper` or `library`. `midnight`, `ember-bright`, `paper` and `fjord` also set the color mode that they are made for |
| `lambentctl call appearance.wallpaper --arg path=/path/to/image.png` | Sets the wallpaper of every screen. The path must be absolute |
| `lambentctl call appearance.apply` | Saves the preview and closes Appearance. It fails when Appearance is not open |
| `lambentctl call appearance.discard` | Closes Appearance with what was saved |

`lambentctl call appearance.get` prints the saved appearance that other programs follow, and
`lambentctl subscribe appearance.changed` prints each change of it.

`lambentctl schema <target>` describes each function: what it does, its arguments with their values, its errors, and
what it does while the session is locked.

### Errors

A function that does not do its work answers with an error. The error has a code and a text that tells the reason.
These are the codes of the targets of Lambent:

| Code | Meaning |
| --- | --- |
| `INVALID_ARG` | An argument is not valid. `argument` in the detail of the error names it |
| `SESSION_LOCKED` | The session is locked |
| `DIALOG_OPEN` | An open dialog blocks the surface |
| `PANEL_OPEN` | A panel of the bar is open, so `osd.show` shows nothing |
| `NO_APP` | The shell does not know the app |
| `NO_WIDGET` | The bar has no widget with this ID |
| `NO_PALETTE` | There is no saved palette for `appearance.palette library` |
| `NO_PREVIEW` | Appearance is not open, so `appearance.apply` has nothing to save |
| `BUSY` | The shell still reads an image, or an app uses the file dialog |
| `WRITE_FAILED` | The settings were not saved |
| `UNAVAILABLE` | Something that the function needs is not there, such as a display or the settings portal |
| `NOT_SUPPORTED` | The compositor cannot lock the session |
| `CALL_FAILED` | The function failed for another reason, which the text tells |

### While the session is locked

Most functions fail with `SESSION_LOCKED` while the session is locked. These functions still work:

- `lock.lock`, `notify.send`, `appearance.get`, `appearance.colorMode` and `filepicker.status`
- the functions that close a surface: each `hide`, and `whats-new.close`
- `globalshortcuts.status`, without the app and the text of an open dialog
- `cheatsheet.toggleForScreen`, which returns `true` and shows nothing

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
bindgesture swipe:4:up exec lambentctl call dashboard.toggle
bindgesture pinch:4:outward exec lambentctl call dashboard.hide
```

## See also

- [architecture.md](architecture.md): the modules of the shell and how the data moves between them
