// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Ipc
import Phosphor.Theme

// The IPC target `appearance` of the shell socket.
//
// Its commands change the appearance, and also drive the nested harness
// through its private socket. `get` and the event `changed` give the
// appearance that other programs follow (PublishedAppearance, the
// AppearanceIpcTarget of the process): what is saved, as
// {"version": 1, "mode": "dark" | "light", "roles": {name: "#aarrggbb"}, "focusStop": -1..3},
// or an empty object when the shell publishes nothing. The appearance socket,
// which the apps of the suite read, has the same call and the same event and
// nothing else.
IpcTarget {
    id: root

    target: "appearance"

    // On the wire, the event of the same name carries the object of get().
    signal changed(var appearance)

    readonly property Connections published: Connections {
        target: PublishedAppearance
        function onChanged(appearance: var): void {
            root.emitEvent("changed", [appearance]);
        }
    }

    function get(): var {
        return PublishedAppearance.get();
    }
    function show(): bool {
        return PickerRegistry.show();
    }
    function presentation(name: string): bool {
        return AppearanceStore.setValue("presentation", name);
    }
    function edge(name: string): bool {
        return AppearanceStore.setValue("edge", name);
    }
    function drawerFused(enabled: bool): bool {
        return AppearanceStore.setValue("drawerFused", enabled);
    }
    function preset(name: string): bool {
        return AppearanceStore.applyPreset(name);
    }
    // The color mode: "dark", "light", or "system" to follow the color scheme
    // of the system. When no settings backend of the session gives one, the
    // shell goes back to the mode it had.
    function colorMode(mode: string): bool {
        return ColorMode.setMode(mode);
    }
    // The palette: "spectrum", "wallpaper", "ember" or "library".
    function palette(name: string): bool {
        return AppearanceStore.setValue("palette", name);
    }
    // The wallpaper of every screen, from an image file. The path must be
    // absolute: the shell does not know the working directory of the caller.
    function wallpaper(path: string): bool {
        if (!path.startsWith("/")) {
            root.sendErrorReply("The path of the wallpaper must be absolute.");
            return false;
        }
        return AppearanceStore.setWallpaper(path, "", "fill");
    }
    // While Appearance is open (show), each command above is a step of its
    // preview, which other programs do not see. apply() saves the preview
    // and closes Appearance, and discard() closes it with what was saved.
    // apply() is false when Appearance is not open.
    function apply(): bool {
        return PickerRegistry.apply(true);
    }
    function discard(): void {
        PickerRegistry.discard();
    }
    function font(kind: string, family: string): bool {
        if (kind !== "uiFont" && kind !== "monoFont")
            return false;
        return AppearanceStore.setValue(kind, family);
    }
    function widget(id: string, region: string, index: int): bool {
        return AppearanceStore.moveWidget(id, region, index);
    }
    function visualizer(name: string): bool {
        return AppearanceStore.setValue("visualizer", name);
    }
    function motion(enabled: bool): bool {
        return AppearanceStore.setValue("motion", enabled);
    }
}
