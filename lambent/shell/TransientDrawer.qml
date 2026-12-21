// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
// The time of the drawer's transient panels: the OSD and the arrival toast.
// An OSD that covers a toast holds the toast, and the toast returns for its
// remaining time when the OSD ends. A dismissal, a newer toast or a drawer
// that the user opens drops the held toast.
import QtQml

QtObject {
    id: root

    // True while an OSD covers a toast that comes back after it.
    readonly property bool holdingToast: root._held !== null
    // True while the drawer shows a toast or holds one. It stays true when
    // an OSD covers the toast and when the toast returns.
    readonly property bool toastShown: root._shownId === "toast" || root._held !== null

    // The shown panel's time is over, and no toast comes back: close it.
    signal ended
    // The OSD's time is over: show @p spec again, for @p durationMs (0 for
    // no limit).
    signal toastReturned(var spec, int durationMs)

    property var _held: null
    property double _since: 0
    property int _duration: 0
    property string _shownId: ""

    property Timer _timer: Timer {
        repeat: false
        onTriggered: root._end()
    }

    // @p spec replaces @p shown, the spec that the drawer shows now, for
    // @p durationMs (0 for no limit).
    function flash(spec: var, durationMs: int, shown: var): void {
        const id = spec ? String(spec.id || "") : "";
        const shownId = shown ? String(shown.id || "") : "";
        // The hold changes before the shown panel when an OSD covers a
        // toast, and after it otherwise, so that toastShown stays true
        // through the switch.
        if (id === "osd" && shownId === "toast") {
            // The toast's timer has not ended, so some of its time is left.
            // Date.now() follows changes of the wall clock: keep the rest
            // between 1 ms (flash() makes it the 400 ms minimum) and the
            // toast's whole time.
            const remaining = root._duration > 0 ? Math.min(root._duration, Math.max(1, root._duration - (Date.now() - root._since))) : 0;
            root._held = {
                "spec": shown,
                "durationMs": Math.round(remaining)
            };
            root._shownId = id;
        } else {
            root._shownId = id;
            if (id !== "osd")
                root._held = null;
        }
        root._since = Date.now();
        root._duration = durationMs > 0 ? Math.max(400, durationMs) : 0;
        if (root._duration > 0) {
            root._timer.interval = root._duration;
            root._timer.restart();
        } else {
            root._timer.stop();
        }
    }

    // The drawer closed or shows a panel that the user opened.
    function stop(): void {
        root._timer.stop();
        root._held = null;
        root._shownId = "";
    }

    // The user dismissed the toast, or it expired.
    function dropToast(): void {
        root._held = null;
    }

    // The notification of the held toast changed: the toast returns as
    // @p spec for @p durationMs (0 for no limit) after the OSD, which keeps
    // its time. Returns false when no toast is held, so that the caller
    // shows @p spec.
    function replaceHeld(spec: var, durationMs: int): bool {
        if (root._held === null)
            return false;
        root._held = {
            "spec": spec,
            "durationMs": durationMs > 0 ? durationMs : 0
        };
        return true;
    }

    function _end(): void {
        // Only an OSD holds a toast. The toast stays held while the shell
        // shows it again, so that toastShown stays true.
        const held = root._held;
        if (held) {
            root.toastReturned(held.spec, held.durationMs);
            root._held = null;
            return;
        }
        root.ended();
    }
}
