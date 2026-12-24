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
| `0` | Success, also when a function returns `false` |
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
| `lambentctl call appearance.colorMode --arg mode=dark` | Sets the color mode: `dark`, `light` or `system` to follow the system. It returns `false` for `system` when the settings portal does not answer. When no backend has a color scheme, the shell keeps the mode that it had |
| `lambentctl call appearance.palette --arg name=wallpaper` | Sets the palette: `spectrum`, `midnight`, `ember-bright`, `paper`, `fjord`, `ember`, `wallpaper` or `library`. `midnight`, `ember-bright`, `paper` and `fjord` also set the color mode that they are made for |
| `lambentctl call appearance.wallpaper --arg path=/path/to/image.png` | Sets the wallpaper of every screen. The path must be absolute |
| `lambentctl call appearance.apply` | Saves the preview and closes Appearance. It fails when Appearance is not open |
| `lambentctl call appearance.discard` | Closes Appearance with what was saved |

`lambentctl call appearance.get` prints the saved appearance that other programs follow, and
`lambentctl subscribe appearance.changed` prints each change of it.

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
