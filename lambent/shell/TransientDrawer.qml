// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
// The time of the drawer's transient panels: the OSD and the arrival toast.
// An OSD that covers a toast holds the toast, and the toast returns for its
// remaining time when the OSD ends. A dismissal, a newer toast or a drawer
// that the user opens drops the held toast. The time of a toast stops while the
// pointer is on it.
import QtQml

QtObject {
    id: root

    // True while an OSD covers a toast that comes back after it.
    readonly property bool holdingToast: root._held !== null
    // True while the drawer shows a toast or holds one. It stays true when
    // an OSD covers the toast and when the toast returns.
    readonly property bool toastShown: root._shownId === "toast" || (root._held !== null && String(root._held.spec?.id || "") === "toast")

    // The part of the shown toast's time that is left, from 1 to 0, and -1
    // for a toast with no limit.
    readonly property real progress: root._shownId === "toast" && root._duration > 0 ? root._progress : -1
    // True while the pointer stops the time of the shown toast.
    readonly property bool paused: root._pointerItem !== null && (root._shownId === "toast" || root._shownId === "whats-new-toast") && root._duration > 0

    // True while the pointer is on the shown toast, also on one with no limit.
    readonly property bool pointed: root._pointerItem !== null && root._shownId === "toast"

    // The shown panel's time is over, and no toast comes back: close it.
    signal ended
    // The OSD's time is over: show @p spec again, for @p durationMs (0 for
    // no limit).
    signal toastReturned(var spec, int durationMs)

    property var _held: null
    // The start of the running timer, and the time that was left then.
    property double _since: 0
    property int _left: 0
    // The time of the shown panel, and the whole time of a toast.
    property int _duration: 0
    property int _total: 0
    // The whole time of the toast that returns now.
    property int _returningTotal: 0
    property real _progress: 1
    property string _shownId: ""
    // The toast card under the pointer.
    property QtObject _pointerItem: null

    property Timer _timer: Timer {
        repeat: false
        onTriggered: root._end()
    }

    property Timer _tick: Timer {
        interval: 33
        repeat: true
        running: root.progress >= 0 && !root.paused
        onTriggered: root._progress = root._remaining() / root._total
    }

    onPausedChanged: {
        if (root.paused) {
            root._left = root._remaining(true);
            root._progress = root._left / root._total;
            root._timer.stop();
        } else if (root._duration > 0) {
            root._run(root._left);
        }
    }

    // The pointer is on @p item, a card that shows the toast, or left it.
    // Each screen can have a card, and the pointer is on one of them.
    function setPointer(item: QtObject, over: bool): void {
        if (over)
            root._pointerItem = item;
        else if (root._pointerItem === item)
            root._pointerItem = null;
    }

    // The time that is left. The timer has not ended, so this is at least
    // 1 ms. Date.now() follows changes of the wall clock: keep the rest below
    // the time at the start of the timer.
    function _remaining(running: bool): int {
        if (root.paused && !running)
            return root._left;
        return Math.min(root._left, Math.max(1, root._left - (Date.now() - root._since)));
    }

    function _run(ms: int): void {
        root._left = Math.max(400, ms);
        root._since = Date.now();
        root._timer.interval = root._left;
        root._timer.restart();
    }

    // @p spec replaces @p shown, the spec that the drawer shows now, for
    // @p durationMs (0 for no limit).
    function flash(spec: var, durationMs: int, shown: var): void {
        const id = spec ? String(spec.id || "") : "";
        const shownId = shown ? String(shown.id || "") : "";
        // The hold changes before the shown panel when an OSD covers a
        // toast, and after it otherwise, so that toastShown stays true
        // through the switch.
        if (id === "osd" && (shownId === "toast" || shownId === "whats-new-toast")) {
            root._held = {
                "spec": shown,
                "durationMs": root._duration > 0 ? root._remaining() : 0,
                "totalMs": root._total
            };
            root._shownId = id;
        } else {
            root._shownId = id;
            if (id !== "osd")
                root._held = null;
        }
        const duration = durationMs > 0 ? Math.max(400, durationMs) : 0;
        root._total = Math.max(duration, root._returningTotal);
        root._left = duration;
        root._since = Date.now();
        root._progress = duration > 0 ? duration / root._total : 1;
        root._duration = duration;
        // The pointer can already be on the card that shows this toast.
        if (duration > 0 && !root.paused)
            root._run(duration);
        else
            root._timer.stop();
    }

    // The drawer closed or shows a panel that the user opened.
    function stop(): void {
        // With no time, the end of a pause does not start the timer again.
        root._duration = 0;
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
            "durationMs": durationMs > 0 ? durationMs : 0,
            "totalMs": durationMs > 0 ? durationMs : 0
        };
        return true;
    }

    function _end(): void {
        // Only an OSD holds a toast. The toast stays held while the shell
        // shows it again, so that toastShown stays true.
        const held = root._held;
        if (held) {
            root._returningTotal = held.totalMs;
            root.toastReturned(held.spec, held.durationMs);
            root._returningTotal = 0;
            root._held = null;
            return;
        }
        root.ended();
    }
}
