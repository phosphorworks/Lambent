// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
// Bridges NotificationRegistry / ToastRegistry arrivals to the shell bar's
// unified drawer anchored to the notifications chip.
import QtQuick
import Phosphor.Theme

Item {
    id: root

    property bool locked: false
    property bool centerOpen: false
    property bool toastOpen: false
    property bool popupBlocked: false
    // True while an OSD shows. A toast that comes back waits for its end.
    property bool osdOpen: false
    // True while the pointer is on the toast. Its notification does not
    // expire then, and no other toast covers a critical one.
    property bool toastPaused: false
    property int activeToastId: 0
    property var rules: null

    property int _pausedToastId: 0
    property int _activeTimeoutMs: -1
    property bool _activeCritical: false

    // The critical notifications that the user did not act on, the oldest first.
    // A newer toast, a drawer or the lock screen can cover their toast, and it
    // comes back after that. They do not expire while they are here.
    property var _critical: []
    // The critical notifications that the user acted on. An update of one of
    // them brings no toast back.
    property var _handled: []
    // The toasts that wait for the end of a message of the system, in the order in which they show. They do not
    // expire while they are here.
    property var _waiting: []
    property int _longestWaitMs: 20000
    readonly property int _mostWaiting: 3
    // The notification of the shown toast and its time.
    property var _active: null
    // The toasts that a newer one replaced a moment ago. The controller can find out only then that the message is
    // of the system.
    property var _replaced: []
    readonly property bool _canReturn: !root.toastOpen && !root.locked && !root.centerOpen && !root.popupBlocked && !root.osdOpen && (root._critical.length > 0 || root._waiting.length > 0)
    on_CanReturnChanged: {
        // The shell is still in the change that ended the last toast.
        if (root._canReturn)
            Qt.callLater(root._returnNext);
    }

    function _returnNext(): void {
        if (!root._canReturn)
            return;
        // One with no limit would hide the critical ones, so it comes after them.
        if ((root._hasTimedWaiting() || root._critical.length === 0) && root._showWaiting())
            return;
        root._showCritical();
    }

    // Shows the newest critical notification that the user did not act on.
    function _showCritical(): bool {
        if (root._critical.length === 0)
            return false;
        root._present(root._critical[root._critical.length - 1], -1);
        root._trimWaiting();
        return true;
    }

    // A message of the system and a critical notification keep their full time, and return when a critical one covers
    // them.
    function _keepsItsTurn(notification: var): bool {
        return notification.fromShell === true || root._isCritical(notification);
    }

    // True while the shown toast is a critical one that stays until the user acts.
    function _isStaying(): bool {
        return root.toastOpen && root._active !== null && root._active.timeoutMs === 0 && root._isCritical(root._active.notification);
    }

    // True while no other toast can take the place of the shown one, except a critical one.
    function _keepsItsTime(): bool {
        if (!root.toastOpen || root._active === null)
            return false;
        if (root._active.timeoutMs !== 0)
            return root._keepsItsTurn(root._active.notification);
        return root._isStaying() && (root._criticalHold || root.toastPaused);
    }

    // A critical toast with no limit keeps its place for this time, which is that of a normal toast. After it, a
    // toast that came in the meantime (_coverAfterHold) can cover it.
    property int _criticalHoldMs: 4000
    property bool _criticalHold: false
    property bool _coverAfterHold: false
    // The time that was left when the timer started. An OSD stops the timer, because it hides the toast.
    property int _holdLeft: 0
    property double _holdSince: 0

    function _startHold(): void {
        root._criticalHold = root._criticalHoldMs > 0;
        root._holdLeft = root._criticalHoldMs;
        root._runHold();
    }

    function _runHold(): void {
        holdTimer.stop();
        // The end of the OSD starts it.
        if (!root._criticalHold || root.osdOpen)
            return;
        root._holdSince = Date.now();
        holdTimer.interval = root._holdLeft;
        holdTimer.start();
    }

    function _stopHold(): void {
        holdTimer.stop();
        root._criticalHold = false;
        root._coverAfterHold = false;
    }

    // The next toast can cover the critical one now. It does not change below the pointer or behind an OSD.
    function _endHold(): void {
        if (!root._isStaying() || root._criticalHold || root.toastPaused || root.osdOpen || !root._coverAfterHold)
            return;
        root._coverAfterHold = false;
        if (root._hasTimedWaiting() && root._showWaiting())
            root._trimWaiting();
    }
    onToastPausedChanged: if (!root.toastPaused)
        Qt.callLater(root._endHold)
    onOsdOpenChanged: {
        if (!root.osdOpen) {
            // The new card of the toast needs a moment to report the pointer.
            if (root._criticalHold || (root._isStaying() && root._coverAfterHold)) {
                root._criticalHold = true;
                root._holdLeft = Math.max(400, root._holdLeft);
                root._runHold();
            }
        } else if (holdTimer.running) {
            holdTimer.stop();
            // Date.now() follows changes of the wall clock.
            root._holdLeft = Math.min(root._holdLeft, Math.max(1, root._holdLeft - (Date.now() - root._holdSince)));
        }
    }

    Timer {
        id: holdTimer

        onTriggered: {
            root._holdLeft = 0;
            root._criticalHold = false;
            root._endHold();
        }
    }

    function _pauseWaiting(entry: var, paused: bool): void {
        const id = Number(entry.notification.id ?? 0);
        if (id > 0)
            NotificationRegistry.setExpiryPaused(id, paused, "toast-waiting");
    }

    // The toast of @p notification waits. One that a critical toast covered (@p covered) is the first one after it.
    // Messages of the system, and critical ones, come before the toasts of apps. _trimWaiting() keeps the limits.
    function _wait(notification: var, timeoutMs: int, covered: bool): void {
        const entry = {
            "notification": notification,
            "timeoutMs": timeoutMs,
            "since": Date.now(),
            "covered": covered
        };
        const isSystem = root._keepsItsTurn(notification);
        const system = root._waiting.filter(other => root._keepsItsTurn(other.notification));
        const apps = root._waiting.filter(other => !root._keepsItsTurn(other.notification));
        root._pauseWaiting(entry, true);
        if (!isSystem)
            appWait.restart();
        root._waiting = !isSystem ? system.concat(apps, [entry]) : covered ? [entry].concat(system, apps) : system.concat([entry], apps);
    }

    // At most _mostWaiting messages of the system and the newest toast of an app wait. The others are in the
    // notification center. When no toast shows, the first one is about to show and does not count.
    function _trimWaiting(): void {
        const system = root._waiting.filter(entry => root._keepsItsTurn(entry.notification));
        const apps = root._waiting.filter(entry => !root._keepsItsTurn(entry.notification));
        const dropped = apps.splice(0, apps.length - 1);
        for (const entry of dropped)
            root._keepReplaced(entry.notification, false);
        while (system.length > root._mostWaiting + (root.toastOpen ? 0 : 1))
            dropped.push(...system.splice(system.findIndex(entry => !entry.covered), 1));
        if (dropped.length === 0)
            return;
        root._waiting = system.concat(apps);
        for (const entry of dropped)
            root._pauseWaiting(entry, false);
    }

    // The toast of an app waited for too long. Its notification can expire now.
    Timer {
        id: appWait

        interval: Math.max(0, root._longestWaitMs + 1)
        onTriggered: root._endAppWait(0)
    }

    // Ends the wait of the toasts of apps that waited for more than @p longestMs.
    function _endAppWait(longestMs: int): void {
        const isOld = entry => !root._keepsItsTurn(entry.notification) && (longestMs === 0 || Date.now() - entry.since > longestMs);
        const old = root._waiting.filter(isOld);
        if (old.length === 0)
            return;
        root._waiting = root._waiting.filter(entry => !old.includes(entry));
        for (const entry of old)
            root._pauseWaiting(entry, false);
    }

    function _keepReplaced(notification: var, covered: bool): void {
        root._replaced = root._replaced.concat([
            {
                "notification": notification,
                "since": Date.now(),
                "covered": covered
            }
        ]).slice(-root._mostWaiting);
    }

    // True when a toast with an end waits. The toast of an app that waited for too long goes first.
    function _hasTimedWaiting(): bool {
        root._endAppWait(root._longestWaitMs);
        return root._waiting.some(entry => entry.timeoutMs !== 0);
    }

    // Shows the next toast that waits. One with no limit is the last one, because the others would wait for it.
    function _showWaiting(): bool {
        const next = root._hasTimedWaiting() ? root._waiting.find(entry => entry.timeoutMs !== 0) : root._waiting[0];
        if (!next)
            return false;
        root._waiting = root._waiting.filter(entry => entry !== next);
        root._present(next.notification, next.timeoutMs);
        root._pauseWaiting(next, false);
        return true;
    }

    // A shown toast with no limit gives its place to one that waits and has an end, or to a critical one. A message
    // of the system returns after it.
    function _yield(): bool {
        const isOpen = root.toastOpen && root._active !== null && root._active.timeoutMs === 0;
        return isOpen && !root._isCritical(root._active.notification) && (root._hasTimedWaiting() ? root._showWaiting() : root._showCritical());
    }

    // Ends the wait of the toast with @p id, and with 0 that of all. The ones that @p isKept accepts stay.
    function _dropWaiting(id: int, isKept = notification => false): void {
        const isIt = entry => (id === 0 || Number(entry.notification.id ?? 0) === id) && !isKept(entry.notification);
        const dropped = root._waiting.filter(isIt);
        root._replaced = root._replaced.filter(entry => !isIt(entry));
        if (dropped.length === 0)
            return;
        root._waiting = root._waiting.filter(entry => !isIt(entry));
        for (const entry of dropped)
            root._pauseWaiting(entry, false);
    }

    // The user sees the messages in the center, and the lock screen and a drawer end the toasts. An answer to the user
    // waits for the drawer.
    onLockedChanged: if (root.locked)
        root._dropWaiting(0)
    onCenterOpenChanged: if (root.centerOpen)
        root._dropWaiting(0)
    onPopupBlockedChanged: if (root.popupBlocked)
        root._dropWaiting(0, notification => notification.answersUser === true)

    // The notification of the shown toast does not expire before the end of the toast, when a rule or the shell sets
    // the time of the toast.
    function _holdShown(notification: var, timeoutMs: int): void {
        const id = Number(notification?.id ?? 0);
        const isHeld = id > 0 && (timeoutMs >= 0 || notification.fromShell === true);
        if (isHeld && root._pausedToastId === id)
            return;
        root._releasePausedToast();
        if (isHeld) {
            root._pausedToastId = id;
            NotificationRegistry.setExpiryPaused(id, true, "toast");
        }
    }

    // Shows the toast of @p notification now.
    function _present(notification: var, timeoutMs: int): void {
        const id = Number(notification?.id ?? 0);
        const last = root._active;
        if (root.toastOpen && last !== null && (id === 0 || Number(last.notification.id ?? 0) !== id)) {
            const byCritical = root._isCritical(notification);
            const lastId = Number(last.notification.id ?? 0);
            // _critical keeps a critical one, but not one that has a time from a rule. One that the user acted on
            // does not return.
            if (root._criticalIndex(lastId) < 0 && !root._handled.includes(lastId)) {
                if (root._keepsItsTurn(last.notification))
                    root._wait(last.notification, last.timeoutMs, byCritical);
                else
                    root._keepReplaced(last.notification, byCritical);
            }
        }
        root._replaced = root._replaced.filter(entry => id === 0 || Number(entry.notification.id ?? 0) !== id);
        root._holdShown(notification, timeoutMs);
        if (root._stays(notification, timeoutMs)) {
            if (id > 0)
                root._keepCritical(notification);
            timeoutMs = 0;
        } else {
            root._releaseCritical(id);
        }
        root.activeToastId = id;
        root._activeTimeoutMs = timeoutMs;
        root._activeCritical = root._isCritical(notification);
        root._active = {
            "notification": notification,
            "timeoutMs": timeoutMs
        };
        if (timeoutMs === 0 && root._activeCritical)
            root._startHold();
        else
            root._stopHold();
        root.toastFlashRequested(notification, timeoutMs);
    }

    // The place of the notification with @p id in the critical ones, or -1.
    function _criticalIndex(id: int): int {
        return root._critical.findIndex(entry => Number(entry.id) === id);
    }

    function _keepCritical(notification: var): void {
        const id = Number(notification.id);
        const index = root._criticalIndex(id);
        if (index >= 0) {
            root._critical = root._critical.map((entry, i) => i === index ? notification : entry);
            return;
        }
        root._critical = root._critical.concat([notification]);
        NotificationRegistry.setExpiryPaused(id, true, "toast-critical");
    }

    // The user acted on the toast of the notification with @p id.
    function handleCritical(id: int): void {
        if (root._criticalIndex(id) < 0)
            return;
        root._setHandled(id);
        root._releaseCritical(id);
    }

    // The user ended all of the toasts, so none of them comes back.
    function handleAllCritical(): void {
        root._dropWaiting(0);
        for (const id of root._critical.map(entry => Number(entry.id)))
            root.handleCritical(id);
    }

    function _setHandled(id: int): void {
        if (!root._handled.includes(id))
            root._handled = root._handled.concat([id]);
    }

    function _forgetHandled(id: int): void {
        if (root._handled.includes(id))
            root._handled = root._handled.filter(entry => entry !== id);
    }

    function _releaseCritical(id: int): void {
        if (root._criticalIndex(id) < 0)
            return;
        root._critical = root._critical.filter(entry => Number(entry.id) !== id);
        NotificationRegistry.setExpiryPaused(id, false, "toast-critical");
    }

    function _isCritical(notification: var): bool {
        return Number(notification?.urgency ?? 1) >= 2;
    }

    // Do not disturb does not stop a critical one, or an answer of the shell to what the user just did.
    function _passesQuiet(notification: var): bool {
        return root._isCritical(notification) || notification?.answersUser === true;
    }

    // True for a notification that stays until the user acts: a critical one,
    // when no rule of the user gives it a time. A time of 0 is no limit.
    function _stays(notification: var, ruleTimeoutMs: int): bool {
        return ruleTimeoutMs <= 0 && root._isCritical(notification);
    }

    // What a screen reader got of each message, the newest last: its ID, its title and its body.
    property var _readAloud: []

    // The text that a screen reader reads for the popup of @p notification, or nothing. Only a message of the
    // system has it. A card asks for it when it shows, so a message without a popup is not read: with the lock
    // screen, with do not disturb and with an open notification center. A popup that comes back, or that shows on
    // a second monitor, is not read again.
    function takeReadAloud(notification: var, previewsHidden: bool): string {
        if (notification?.fromShell !== true || root.locked || root.centerOpen)
            return "";
        const id = Number(notification.id ?? 0);
        const title = String(notification.summary ?? "");
        const body = previewsHidden ? "" : String(notification.body ?? "");
        const last = root._readAloud.find(entry => entry.id === id);
        if (last && last.title === title && (body === "" || last.body === body))
            return "";
        root._readAloud = root._readAloud.filter(entry => entry.id !== id).concat([
            {
                "id": id,
                "title": title,
                "body": body
            }
        ]).slice(-20);
        return [title, body].filter(text => text !== "").join(". ");
    }

    readonly property int _pointedId: root.toastPaused ? root.activeToastId : 0
    property int _heldId: 0
    on_PointedIdChanged: {
        const previous = root._heldId;
        root._heldId = root._pointedId;
        if (previous > 0)
            NotificationRegistry.setExpiryPaused(previous, false, "toast-pointer");
        if (root._heldId > 0)
            NotificationRegistry.setExpiryPaused(root._heldId, true, "toast-pointer");
    }

    function _releasePausedToast(): void {
        if (root._pausedToastId > 0) {
            const id = root._pausedToastId;
            root._pausedToastId = 0;
            NotificationRegistry.setExpiryPaused(id, false, "toast");
        }
    }

    onToastOpenChanged: {
        if (!toastOpen) {
            root.activeToastId = 0;
            root._activeTimeoutMs = -1;
            root._activeCritical = false;
            root._active = null;
            root._stopHold();
            root._releasePausedToast();
        }
    }

    signal toastFlashRequested(var notification, int timeoutMs)
    // The notification of the shown toast changed. An OSD can cover the
    // toast: then the toast returns with the change after the OSD.
    signal toastUpdateRequested(var notification, int timeoutMs)
    signal toastDismissRequested

    Binding {
        target: NotificationRegistry
        property: "popupsSuppressed"
        value: root.locked || root.centerOpen
    }

    QtObject {
        id: drawerToastBridge

        // Untyped parameters so C++ QMetaObject::invokeMethod(..., Q_ARG(QVariant, ...)) matches.
        function show(notification) {
            if (root.centerOpen || (NotificationRegistry.doNotDisturb && !root._passesQuiet(notification))) {
                // The user sees it in the notification center.
                if (root.centerOpen && Number(notification?.id ?? 0) > 0)
                    root._setHandled(Number(notification.id));
                return -1;
            }
            let timeoutMs = -1;
            if (root.rules && typeof root.rules.evaluate === "function") {
                const verdict = root.rules.evaluate(notification);
                if (verdict && verdict.suppress)
                    return -1;
                if (verdict && typeof verdict.timeout === "number" && Number.isFinite(verdict.timeout) && verdict.timeout >= 0)
                    timeoutMs = verdict.timeout;
            }
            const id = Number(notification?.id ?? 0);
            if (root.locked || root.popupBlocked) {
                // A critical one waits for the drawer.
                if (id > 0 && root._stays(notification, timeoutMs)) {
                    root._keepCritical(notification);
                } else if (!root.locked && notification?.answersUser === true) {
                    // An answer to the user that came late waits for the drawer too.
                    root._wait(notification, timeoutMs, false);
                    root._trimWaiting();
                }
                return -1;
            }
            // One with no limit would hide the critical ones, so it comes after them.
            const isAfterCritical = timeoutMs === 0 && root._critical.length > 0;
            if (root._isCritical(notification) || (!root._keepsItsTime() && !root._hasTimedWaiting() && !isAfterCritical)) {
                root._present(notification, timeoutMs);
            } else {
                root._wait(notification, timeoutMs, false);
                if (root._isStaying())
                    root._coverAfterHold = true;
                // A new toast covers a critical one, which returns later. Those that wait come before the new one.
                if (root.toastOpen && !root._keepsItsTime() && root._hasTimedWaiting())
                    root._showWaiting();
            }
            root._trimWaiting();
            return id > 0 ? id : 1;
        }

        // The update of a toast that waits.
        function _updateWaiting(notification, id) {
            const entry = root._waiting.find(other => Number(other.notification.id ?? 0) === id);
            const verdict = root.rules && typeof root.rules.evaluate === "function" ? root.rules.evaluate(notification) : null;
            const isQuiet = NotificationRegistry.doNotDisturb && !root._passesQuiet(notification);
            if (verdict?.suppress || isQuiet) {
                root._dropWaiting(id);
                return;
            }
            const timeoutMs = Number.isFinite(verdict?.timeout) && verdict.timeout >= 0 ? verdict.timeout : -1;
            const isSame = root._keepsItsTurn(entry.notification) === root._keepsItsTurn(notification);
            const isCriticalNow = root._isCritical(notification) && (!root._isCritical(entry.notification) || root._stays(notification, timeoutMs));
            if (isSame && !isCriticalNow) {
                root._waiting = root._waiting.map(other => other === entry ? Object.assign({}, entry, {
                        "notification": notification,
                        "timeoutMs": timeoutMs
                    }) : other);
                return;
            }
            // It became critical, or one of the system.
            root._dropWaiting(id);
            if (root._isCritical(notification))
                root._present(notification, timeoutMs);
            else
                root._wait(notification, timeoutMs, false);
        }

        // A newer toast replaced the one of @p notification before the controller knew that it is of the system.
        function _bringBack(notification, id) {
            const covered = root._replaced.find(entry => Number(entry.notification.id ?? 0) === id).covered;
            root._replaced = root._replaced.filter(entry => Number(entry.notification.id ?? 0) !== id);
            const verdict = root.rules && typeof root.rules.evaluate === "function" ? root.rules.evaluate(notification) : null;
            if (verdict?.suppress)
                return;
            const timeoutMs = Number.isFinite(verdict?.timeout) && verdict.timeout >= 0 ? verdict.timeout : -1;
            if (!root._isCritical(notification) && (root._keepsItsTime() || root._activeCritical || root._hasTimedWaiting()))
                root._wait(notification, timeoutMs, covered);
            else
                show(notification);
        }

        function updateNotification(notification) {
            const id = Number(notification?.id ?? 0);
            if (id > 0 && root._waiting.some(entry => Number(entry.notification.id ?? 0) === id)) {
                _updateWaiting(notification, id);
                root._yield();
                root._trimWaiting();
            } else if (id > 0 && id !== root.activeToastId && notification.fromShell === true && root._replaced.some(entry => Number(entry.notification.id ?? 0) === id && Date.now() - entry.since < 2000)) {
                _bringBack(notification, id);
                root._yield();
                root._trimWaiting();
            } else if (id > 0 && id === root.activeToastId) {
                // Do not disturb let the shown one through, but not the new one: a program replaced an answer of the
                // shell, or a critical notification is critical no more.
                if (NotificationRegistry.doNotDisturb && root._passesQuiet(root._active?.notification) && !root._passesQuiet(notification)) {
                    dismiss(id);
                    return;
                }
                let timeoutMs = -1;
                if (root.rules && typeof root.rules.evaluate === "function") {
                    const verdict = root.rules.evaluate(notification);
                    if (verdict && verdict.suppress) {
                        dismiss(id);
                        return;
                    }
                    if (verdict && typeof verdict.timeout === "number" && Number.isFinite(verdict.timeout) && verdict.timeout >= 0)
                        timeoutMs = verdict.timeout;
                }
                root._holdShown(notification, timeoutMs);
                if (root._stays(notification, timeoutMs)) {
                    root._keepCritical(notification);
                    timeoutMs = 0;
                } else {
                    root._releaseCritical(id);
                }
                root._activeTimeoutMs = timeoutMs;
                const wasStaying = root._activeCritical && root._active?.timeoutMs === 0;
                root._activeCritical = root._isCritical(notification);
                if (!root._activeCritical || timeoutMs !== 0)
                    root._stopHold();
                else if (!wasStaying)
                    root._startHold();
                root._active = {
                    "notification": notification,
                    "timeoutMs": timeoutMs
                };
                if (root._yield())
                    return;
                root.toastUpdateRequested(notification, timeoutMs);
            } else if (id > 0) {
                // This one has no toast now, or something covers its toast.
                const verdict = root.rules && typeof root.rules.evaluate === "function" ? root.rules.evaluate(notification) : null;
                const ruled = verdict && (verdict.suppress || (Number.isFinite(verdict.timeout) && verdict.timeout > 0));
                if (ruled || !root._stays(notification, -1)) {
                    root._forgetHandled(id);
                    root._releaseCritical(id);
                } else if (root.centerOpen) {
                    // The user sees it in the notification center.
                    root._setHandled(id);
                } else if (root._criticalIndex(id) >= 0) {
                    root._keepCritical(notification);
                } else if (notification.unread !== false && !root._handled.includes(id)) {
                    // It became critical, for example a low battery that is now almost empty.
                    show(notification);
                }
            }
        }

        function dismiss(id) {
            root._forgetHandled(Number(id));
            root._releaseCritical(Number(id));
            if (Number(id) > 0)
                root._dropWaiting(Number(id));
            if (Number(id) === root.activeToastId) {
                root.activeToastId = 0;
                root._activeTimeoutMs = -1;
                root._activeCritical = false;
                root._releasePausedToast();
                root.toastDismissRequested();
            }
        }

        function clear() {
            // The user sees the critical ones in the notification center. The
            // lock screen only covers them, and do not disturb leaves them.
            if (root.centerOpen)
                root.handleAllCritical();
            const isQuiet = !root.centerOpen && !root.locked;
            root._dropWaiting(0, notification => isQuiet && root._passesQuiet(notification));
            if (isQuiet && (root._activeCritical || root._passesQuiet(root._active?.notification)))
                return;
            root.activeToastId = 0;
            root._activeTimeoutMs = -1;
            root._activeCritical = false;
            root._releasePausedToast();
            root.toastDismissRequested();
        }
    }

    Component.onCompleted: ToastRegistry.attachHost(drawerToastBridge, "", true)
    Component.onDestruction: {
        root._releasePausedToast();
        root._dropWaiting(0);
        for (const id of root._critical.map(entry => Number(entry.id)))
            root._releaseCritical(id);
        if (root._heldId > 0)
            NotificationRegistry.setExpiryPaused(root._heldId, false, "toast-pointer");
        ToastRegistry.detachHost(drawerToastBridge);
    }
}
