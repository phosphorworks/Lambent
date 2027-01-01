// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// An app that the launcher starts, until its program is found. The launcher stays open for that time. One that closes,
// opens again or goes to another monitor starts nothing later.
Item {
    id: root

    // What the drawer shows. It is a new object each time that the drawer opens, and null after a close.
    required property var drawerSpec
    // LauncherCatalog.
    required property QtObject catalog

    signal closeRequested

    onDrawerSpecChanged: root.catalog.cancelStart()

    Connections {
        target: root.catalog

        function onAppStarted(): void {
            if (root.drawerSpec?.id === "launcher")
                root.closeRequested();
        }
    }
}
