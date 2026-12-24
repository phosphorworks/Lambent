<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Visual identity

This page tells how the shell looks, which appearance settings a user can change, and how each surface behaves.
Read it before you change a surface, a token or an appearance default. The approved visual reference is
[`design/mockups-v3/`](design/mockups-v3/). The design balances visual identity, usable controls and user
customization.

## Shared identity

The placement map is the feature that identifies the shell. It shows the real snapping zones, the tiling layout or
the scrolling viewport from the placement host. One color field connects the map, the material edges, the selection
and the media visualization. In the built-in theme it is cyan, blue, violet and rose. With a wallpaper palette it is
the primary, secondary and tertiary roles and the key color of the palette. The brand is a part of the theme. Rounded floating surfaces, inset controls, clear
typography and quiet color washes give that field depth.

`AppearanceStore` saves the choices. `Appearance.qml`, `Tokens.qml` and `Spectrum.qml` resolve them. Surfaces use
`ShellSurface` and the controls of `Phosphor.Design`. Errors, warnings and good results use `Appearance.danger`,
`warning` and `success`. These colors keep their meaning. They turn toward the hue of the palette when they stay
apart from the accent and the focus. Do not copy a private dark palette into a popup. Paper must stay readable in
all of the shell.

## The navigator and the overview

| Surface | What it shows |
| --- | --- |
| Navigator | A bounded popup anchored to the workspace map. It shows the screen in its real shape, the names of the windows, and a small picture of each workspace. The user activates a window directly, or drags it to a workspace. |
| Overview | Workspace maps on the left and a live desktop preview in the center. An inspector for the selected window is on the right, and a bounded window strip is below. |

The workspace overview does not set the popup geometry. Quick settings is a compact vertical panel that opens next to the
status area of the bar, and the launcher opens near the top center. Custom composers can still use wide content
layouts.

The overview shows a preview of the desktop from the placement map. The QML surface stays full-screen, so its hit areas
match its preview. Selection and activation are different actions. The arrow keys select a window, and Enter opens
it.

The bar stays compact with four, ten or twenty scrolling windows. Its miniature shows a viewport and capped markers
with counts for the windows off the screen. The navigator keeps its width. It shows a scrolling workspace in the sizes
of the screen, and the wheel moves the strip. The overview uses cards of a fixed width and scrolls the list. It does
not make the cards smaller. Minimized windows, inactive tabs and columns off the screen stay in the full navigation
model.

## Materials and customization

| Preset | Palette | Mode | Material | Density | Bar edge | Corner radius | Glow |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Phosphor | Spectrum | Dark | Glass | Comfortable | Top | 18 px | On |
| Paper | Wallpaper | Light | Solid | Comfortable | Top | 24 px | Off |
| Ember | Ember (warm) | Dark | Solid | Compact | Bottom | 8 px | Off |

The Ember preset also turns the media widget off.

| Setting | Range |
| --- | --- |
| Corner radius | 4 px to 30 px |
| Gap between windows | 0 px to 200 px (8 px by default) |
| Bar inset | 6 px to 30 px (16 px by default) |

Each setting in the presets can change by itself, as can the bar inset and the animations. A preset keeps the gap
between windows, the bar layout, the fonts, the motion, the visualizer, the wallpapers, and the tray
and status-icon choices of the user.

The compositor owns the gap between windows. The setting is a copy of its value, and Appearance shows it only while
the compositor has that value.

A user who chose no wallpaper sees the picture that `DefaultWallpaper.qml` draws. It has no text. A palette with no
picture of its own has the Spectrum picture.

The Appearance workspace has the Wallpaper, Style, Palettes, Bar, Dock and apps, and Presets pages. The user chooses a wallpaper for each
display. The previews, the colors and the bar layout share one transaction, with Apply, Revert and a prompt for
unsaved changes on close. The user can move a widget between the left, center and right regions, reorder it, hide it
and show it again. Each of the three bar regions has a maximum width and overflow controls. If the bar is narrower
than 1100 px, the bar hides the focused-app and media labels. Their panel functions stay available through commands.
Preset JSON keeps the groups and the IDs of extension widgets. Validation refuses duplicates and malformed values.

The user can set the interface font family and the number font family separately. Each text of the shell follows a
change at once. An empty value, or a family that is not installed, shows Manrope or JetBrains Mono, which are in the
resources of `Phosphor.Design`. Strong text has the weight 600, or the next heavier weight of a font that has no 600.

The settings are in `~/.config/phosphor-works/lambent/appearance.json`, as a versioned JSON object that contains
`settings`. Apply, import and export validate the full document before they replace the current appearance. Apply
writes the file atomically. Colors, fonts and widget moves update live. A change of bar geometry rebuilds the shell
surfaces. The source watcher ignores writes to other settings files, and it still sees an atomic replacement of
`shell.qml`.

## Surface behavior

- Wi-Fi and Bluetooth rows have one continuous background, with an inset divider before their details button.
  Labels and trailing actions have the same geometry in each material.
- Media cards use the real MPRIS metadata, artwork and player capabilities. Ribbon, Bars and Halo use one shared
  PipeWire audio spectrum. Off turns the visualization off. No decorative sample takes the place of stopped or unavailable
  audio.
- The spectrum runs only for a visible consumer that plays. Pause, a closed surface, media or visualization turned
  off, or reduced motion releases it.
- The calendar opens from the clock. It shows the local time and date, and it supports month browsing, Today, the
  arrow keys, Home, Page Up and Page Down. It shows no appointments or weather unless a service supplies them.
- The launcher rows, notifications, OSDs, the power menu, the picker, the lock screen and the authentication prompt
  share the selected text and material palette. They keep their service and permission boundaries.
- Popouts stay inside the bar inset and the available output size. Long settings panels scroll, and they bring a
  control that has the keyboard focus into view.

## See also

- [architecture.md](architecture.md): the modules, the controllers and the data flow
- [`design/mockups-v3/`](design/mockups-v3/): the approved visual reference
- [workspace#35](https://git.phosphor-works.org/phosphor-works-archive/workspace/issues/35): how the suite ships Manrope and JetBrains
  Mono
