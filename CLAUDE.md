<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

<!-- BEGIN shared: tools/sync writes this block from workspace/sync/claude-header.md. Change it there. -->
# Lambent

This file has two parts. The rules that every phosphor-works repository follows come first, from the conventions of
the workspace repository, imported below. The sections after them belong to this repository only: what it is, its
layout, how to build and test it, and its own rules, code, skills and agents, and links to the other repositories.
A section here does not repeat a convention. When a section and the conventions disagree, change one of them so
that they agree.

The Claude Code tooling comes from the plugins that `.claude/settings.json` enables and `workspace/tools/setup`
installs. The `phosphor-works` plugin has the command guard, the shared skills (`phosphor-works:build`, `debug`,
`code-audit`, `record-lesson`, `new-repo`), the shared reviewers, and the lesson index, which adds the lessons that
fit each prompt.

@../workspace/claude/conventions.md
<!-- END shared -->

## Overview

Lambent is a desktop shell for Wayland: Qt 6, C++23 and QML. The `lambent` binary hosts the shell QML tree, its
controllers in `lambent/src/` own the registries, services and popout transports the QML reads, and `lambentctl`
drives a running shell over phosphor-ipc. Application ID `org.phosphor_works.Lambent` (the `.desktop` file, AppStream
id and icon); user files in `~/.config/phosphor-works/lambent/`, installed data in `share/phosphor-works/lambent/`.

Lambent is the desktop shell of the phosphor-works suite. It builds on phosphor-libs, phosphor-components and
phosphor-shell-libs (see Other repositories).

## Layout

The application is in `lambent/` (`src/`, `settings/`, `shell/`, `cli/`, `tests/`, `data/`, entered from the root
CMakeLists.txt through `lambent/CMakeLists.txt`). The root holds the build setup (`cmake/`, `CMakePresets.json`,
`flake.nix`), `packaging/`, `docs/` and `scripts/`.

## Build and test

```sh
cmake --workflow --preset dev            # configure into build/, build, test
ctest --test-dir build -R <name>         # one test
```

- `test_shell_chrome` resolves against the pinned phosphor-shader-packs tree (`PHOSPHOR_SURFACE_PACKS_DIR`).
- `PHOSPHOR_PW_TESTS_ALLOW_WRITE=0` keeps the PipeWire smoke test from toggling the host's real sink.
- `scripts/nested-shell/run-shell.sh [outputs] [width height] [scale]` runs the build-tree shell in a nested headless
  wlroots compositor (labwc or sway, or `LAMBENT_NESTED_COMPOSITOR`) with its own session bus, runtime dir and XDG
  homes, under `$XDG_RUNTIME_DIR/lambent-nested` (`LAMBENT_NESTED_SESSION=<name>` for another). `ctl.sh`,
  `capture.sh` (grim) and `shell.sh` drive it, after sourcing its `env.sh`. Never run the shell, `lambentctl` or
  D-Bus calls against the user's own session.
- The decoration packs the shell draws are phosphor-shader-packs', installed to `share/phosphor-works/shaders/surface`
  (`PHOSPHOR_SURFACE_PACKS_DATA_SUBDIR`, set as phosphor-surface's pack subdir at startup).
  `-DLAMBENT_INSTALL_SURFACE_PACKS=OFF` leaves the install to a distribution's own package of them.
- CI calls the shared C++ CI with the pin file `cmake/LambentDependencies.cmake`. Its Nix job checks that the
  package installs the `lambent` binary and the `.desktop` file, that the wrapper points Qt at the layer-shell plugin
  of phosphor-libs, and that `lambent --version` runs.

## Rules

- Lambent is built for the Phosphor compositor and never runs on KWin. It also runs under other `wlr-layer-shell`
  compositors (such as `labwc` or `sway`) for standalone testing. It uses wlr-layer-shell, standard Wayland protocols,
  Phosphor IPC over `PHOSPHOR_SOCKET`, and the host-neutral placement socket (`phosphor-placement`) (`PlacementMap`,
  `ShortcutCatalog`, the chrome's decoration tree). Nothing talks to `org.kde.KWin`, reads `kwinrc` or uses a
  KWin-only protocol. Night light uses phosphor-service-nightlight on wlr-gamma-control, with Lambent's settings in
  `~/.config/phosphor-works/lambent/nightlight.json`. Blur behind a surface uses ext-background-effect-v1 through
  `ShellEffects` and phosphor-wayland's `BackgroundEffect`. Shortcuts and gestures are compositor binds that run
  `lambentctl`.
- A user-visible change gets a line under `## Unreleased` in `CHANGELOG.md`.
- Unreleased: no migration code for renamed settings, paths or IPC names. Change them directly.
- License: AppStream metadata is `CC0-1.0`.

## Code

- `QT_NO_CAST_FROM_ASCII` is on, so a raw string literal is a compile error.
- The shell has no translation catalog; its strings are plain literals.
- Lambent's files are in its folder of the suite, `phosphor-works/lambent`, in each XDG root. `main.cpp` names it
  first thing with `PhosphorPaths::setAppDirectoryName(Lambent::APP_DIRECTORY_NAME)` (set once in the root
  CMakeLists.txt as `LAMBENT_APP_DIRECTORY_NAME`, through the generated `version.h`); ShellLoader, the wallpaper
  store and every Lambent path come from PhosphorPaths after that. The suite folder's name comes from phosphor-libs
  (`PHOSPHOR_SUITE_DIRECTORY_NAME` in CMake). Before QML loads, `main.cpp` also hands the libraries that take a path
  from their app the appearance file and library folder and the surface pack subdir; ShellChrome's preset root is the
  suite's shared `phosphor-works/shaders/presets`. A test that reads a Lambent path names the folder first.

## Other repositories

The Phosphor libraries live outside this repository. Lambent builds phosphor-libs (placement, rendering, layer-shell,
animation, config, ipc), phosphor-components (`Phosphor.Design`, `Phosphor.Style`, `Phosphor.Settings`), and
phosphor-shell-libs (theme, popout, `Phosphor.*` surfaces, `phosphor-service-*`) from pins in
`cmake/LambentDependencies.cmake`. The surface decoration packs come from the phosphor-shader-packs commit pinned there
too.

- A change to a library is a pull request in that library's repository. The pins live in
  `cmake/LambentDependencies.cmake` and `packaging/nix/package.nix`. Move `phosphor-libs`, `phosphor-components`, and
  `phosphor-shell-libs` together when they share a newer `phosphor-libs` pin.
- The Nix package builds the pinned `phosphor-libs`, `phosphor-components`, and `phosphor-shell-libs` as separate
  derivations (`packaging/nix/phosphor-libs.nix`, `packaging/nix/phosphor-components.nix`,
  `packaging/nix/phosphor-shell-libs.nix`). It links them with `-DPHOSPHOR_LIBS_INSTALLED=ON`,
  `-DPHOSPHOR_COMPONENTS_INSTALLED=ON`, and `-DPHOSPHOR_SHELL_LIBS_INSTALLED=ON`. Every other build embeds the trees.
  `LAMBENT_PHOSPHOR_PACKAGES`, `LAMBENT_COMPONENTS_PACKAGES`, and `LAMBENT_SHELL_LIBS_PACKAGES` in
  `cmake/LambentDependencies.cmake` list the packages that the Nix build finds. Add every new linked library there.
  Link each STATIC QML module by its namespaced name (`PhosphorShellBar::PhosphorShellBarQml`) and its plugin by the
  name Qt assigns (`PhosphorShellBarQmlplugin`). Both names exist in the tree and in installed packages.
- `${PHOSPHOR_LIBS_CMAKE_DIR}` holds the shared test helpers (`PhosphorTestIsolation`, `PhosphorTestPch`).

## Where things are

| Area | Files |
| --- | --- |
| Process and engine setup | `lambent/src/main.cpp` |
| Bar and popouts | `lambent/src/barcontroller.cpp`, `layerpopouttransport.cpp`, `routingpopouttransport.cpp`, `socketpopouttransport.cpp` |
| Chrome and motion | `lambent/src/shellchrome.cpp` (decoration packs), `shellmotion.cpp`, `shelleffects.cpp` |
| Controllers | `lambent/src/*controller.cpp`: control center, quick settings, status icons, launcher, OSD, toasts, notifications, polkit, picker, color mode, airplane |
| Shell QML | `lambent/shell/` (the bundled tree, linked in as the `Lambent.Shell` module at `qrc:/qt/qml/Lambent/Shell/` and installed to `share/phosphor-works/lambent/`) |
| CLI | `lambent/cli/lambentctl/`, with `lambentctl.program.json`, the text of the man page and of `docs/lambentctl.md` |
| IPC targets of `lambentctl` | `lambent/src/ipc/`: one file for each group of targets, `shellipc.cpp` registers them and has the lock check. `ShellScene` connects them to `shell.qml`. `docs/lambentctl.schemas.json` and `docs/lambentctl.md` are generated from them (`docs/architecture.md`, "IPC targets") |
| Tests | `lambent/tests/` |
| Desktop integration | `lambent/data/`: the `.desktop` file, AppStream metadata, `lambent.portal`, the `lambent.service` user unit |
| Dependency pins | `cmake/LambentDependencies.cmake`, repeated in `packaging/nix/package.nix` |
| Nested test session | `scripts/nested-shell/` |
| Design | `docs/architecture.md` (modules and data flow), `docs/visual-identity.md` (look and appearance settings), `docs/design/mockups-v3/` (the approved visual reference) |
