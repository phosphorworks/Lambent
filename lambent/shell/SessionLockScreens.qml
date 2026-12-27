// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import Phosphor.Lock
import Phosphor.Service.UPower
import Phosphor.Shell
import Phosphor.Theme

// Services are shared by every output. The visual library accepts injected
// models so the same components can be exercised without locking a session.
Item {
    id: root
    required property var coordinator
    property int notificationCount: 0
    LockController {
        id: authController
        lock: root.coordinator.lock
        // The lock surfaces show and hide with this property, also for the
        // time of the unlock fade. They are no popout surfaces. Tell the idle
        // heap trim to wait until they have settled.
        onSurfacesWantedChanged: {
            HeapTrim.postpone();
            root.coordinator.surfacesShown = authController.surfacesWanted;
        }
    }
    UPowerHost {
        id: batteryHost
    }
    LockKeyboard {
        id: keyboardState
    }
    PerScreen {
        model: PhosphorShell.screens
        delegate: LockSurface {
            id: surface
            required property var phosphorScreen
            property string name: ""
            property int index: 0
            property bool isPrimary: false
            screen: surface.phosphorScreen
            visible: authController.surfacesWanted
            LockScreen {
                anchors.fill: parent
                controller: authController
                decoration: ShellChrome.decorationComponent
                userName: root.coordinator.lock ? root.coordinator.lock.userName : ""
                keyboard: keyboardState
                battery: batteryHost
                session: root.coordinator.session
                ending: LockScreenEndRegistry
                notificationCount: root.notificationCount
                player: Appearance.lockMedia && authController.surfacesWanted ? MprisRegistry.currentPlayer : null
            }
        }
    }
}
