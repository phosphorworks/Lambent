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
    // True while the pointer is on the toast. Its notification does not
    // expire then.
    property bool toastPaused: false
    property int activeToastId: 0
    property var rules: null

    property int _pausedToastId: 0
    property int _activeTimeoutMs: -1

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
            if (root.locked || root.centerOpen || root.popupBlocked || NotificationRegistry.doNotDisturb)
                return -1;
            let timeoutMs = -1;
            if (root.rules && typeof root.rules.evaluate === "function") {
                const verdict = root.rules.evaluate(notification);
                if (verdict && verdict.suppress)
                    return -1;
                if (verdict && typeof verdict.timeout === "number" && Number.isFinite(verdict.timeout) && verdict.timeout >= 0)
                    timeoutMs = verdict.timeout;
            }
            const id = Number(notification?.id ?? 0);
            if (root._pausedToastId > 0 && (root._pausedToastId !== id || timeoutMs < 0))
                root._releasePausedToast();
            if (id > 0 && timeoutMs >= 0 && root._pausedToastId !== id) {
                root._pausedToastId = id;
                NotificationRegistry.setExpiryPaused(id, true, "toast");
            }
            root.activeToastId = id;
            root._activeTimeoutMs = timeoutMs;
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
                root._activeTimeoutMs = timeoutMs;
                root.toastUpdateRequested(notification, timeoutMs);
            }
        }

        function dismiss(id) {
            if (Number(id) === root.activeToastId) {
                root.activeToastId = 0;
                root._activeTimeoutMs = -1;
                root._releasePausedToast();
                root.toastDismissRequested();
            }
        }

        function clear() {
            root.activeToastId = 0;
            root._activeTimeoutMs = -1;
            root._releasePausedToast();
            root.toastDismissRequested();
        }
    }

    Component.onCompleted: ToastRegistry.attachHost(drawerToastBridge, "", true)
    Component.onDestruction: {
        root._releasePausedToast();
        if (root._heldId > 0)
            NotificationRegistry.setExpiryPaused(root._heldId, false, "toast-pointer");
        ToastRegistry.detachHost(drawerToastBridge);
    }
}
