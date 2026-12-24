// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
// Bridges NotificationRegistry / ToastRegistry arrivals to the shell bar's
// unified drawer anchored to the notifications chip.
import QtQuick
import Phosphor.Ipc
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
    // expire then.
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
    readonly property bool _canReturn: !root.toastOpen && !root.locked && !root.centerOpen && !root.popupBlocked && !root.osdOpen && root._critical.length > 0
    on_CanReturnChanged: {
        // The shell is still in the change that ended the last toast.
        if (root._canReturn)
            Qt.callLater(root._returnCritical);
    }

    function _returnCritical(): void {
        if (!root._canReturn)
            return;
        const notification = root._critical[root._critical.length - 1];
        root._releasePausedToast();
        root.activeToastId = Number(notification.id);
        root._activeTimeoutMs = 0;
        root._activeCritical = true;
        root.toastFlashRequested(notification, 0);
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

    // True for a notification that stays until the user acts: a critical one,
    // when no rule of the user gives it a time. A time of 0 is no limit.
    function _stays(notification: var, ruleTimeoutMs: int): bool {
        return ruleTimeoutMs <= 0 && root._isCritical(notification);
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
            root._releasePausedToast();
        }
    }

    signal openCenterRequested
    signal closeCenterRequested
    signal toastFlashRequested(var notification, int timeoutMs)
    // The notification of the shown toast changed. An OSD can cover the
    // toast: then the toast returns with the change after the OSD.
    signal toastUpdateRequested(var notification, int timeoutMs)
    signal toastDismissRequested

    IpcTarget {
        target: "notify"
        function send(summary: string, body: string): int {
            return NotificationRegistry.send(summary, body);
        }
        function toggle(): void {
            root.openCenterRequested();
        }
        function hide(): void {
            root.closeCenterRequested();
        }
    }

    Binding {
        target: NotificationRegistry
        property: "popupsSuppressed"
        value: root.locked || root.centerOpen
    }

    QtObject {
        id: drawerToastBridge

        // Untyped parameters so C++ QMetaObject::invokeMethod(..., Q_ARG(QVariant, ...)) matches.
        function show(notification) {
            // Do not disturb does not stop a critical one.
            if (root.centerOpen || (NotificationRegistry.doNotDisturb && !root._isCritical(notification))) {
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
                if (id > 0 && root._stays(notification, timeoutMs))
                    root._keepCritical(notification);
                return -1;
            }
            if (root._pausedToastId > 0 && (root._pausedToastId !== id || timeoutMs < 0))
                root._releasePausedToast();
            if (id > 0 && timeoutMs >= 0 && root._pausedToastId !== id) {
                root._pausedToastId = id;
                NotificationRegistry.setExpiryPaused(id, true, "toast");
            }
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
            root.toastFlashRequested(notification, timeoutMs);
            return id > 0 ? id : 1;
        }

        function updateNotification(notification) {
            const id = Number(notification?.id ?? 0);
            if (id > 0 && id === root.activeToastId) {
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
                if (timeoutMs >= 0) {
                    if (root._pausedToastId !== id) {
                        root._releasePausedToast();
                        root._pausedToastId = id;
                        NotificationRegistry.setExpiryPaused(id, true, "toast");
                    }
                } else {
                    root._releasePausedToast();
                }
                if (root._stays(notification, timeoutMs)) {
                    root._keepCritical(notification);
                    timeoutMs = 0;
                } else {
                    root._releaseCritical(id);
                }
                root._activeTimeoutMs = timeoutMs;
                root._activeCritical = root._isCritical(notification);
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
            else if (!root.locked && root._activeCritical)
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
        for (const id of root._critical.map(entry => Number(entry.id)))
            root._releaseCritical(id);
        if (root._heldId > 0)
            NotificationRegistry.setExpiryPaused(root._heldId, false, "toast-pointer");
        ToastRegistry.detachHost(drawerToastBridge);
    }
}
