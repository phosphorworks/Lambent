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
    property int activeToastId: 0

    onToastOpenChanged: {
        if (!toastOpen)
            root.activeToastId = 0;
    }

    signal openCenterRequested
    signal closeCenterRequested
    signal toastFlashRequested(var notification)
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
            if (root.locked || root.centerOpen || NotificationRegistry.doNotDisturb)
                return -1;
            const id = Number(notification?.id ?? 0);
            root.activeToastId = id;
            root.toastFlashRequested(notification);
            return id > 0 ? id : 1;
        }

        function updateNotification(notification) {
            const id = Number(notification?.id ?? 0);
            if (id > 0 && id === root.activeToastId)
                root.toastFlashRequested(notification);
        }

        function dismiss(id) {
            if (Number(id) === root.activeToastId) {
                root.activeToastId = 0;
                root.toastDismissRequested();
            }
        }

        function clear() {
            root.activeToastId = 0;
            root.toastDismissRequested();
        }
    }

    Component.onCompleted: ToastRegistry.attachHost(drawerToastBridge, "", true)
    Component.onDestruction: ToastRegistry.detachHost(drawerToastBridge)
}
