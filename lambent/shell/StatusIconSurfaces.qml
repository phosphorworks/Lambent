// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import Phosphor.Bar
import Phosphor.Ipc
import Phosphor.Theme

Item {
    id: root

    property bool locked: false
    property bool drawerOpen: false
    property Item sourceWidget: null
    property Item sourceAnchor: null
    property string openPage: ""
    property string screenName: ""

    signal detailRequested(string panelId, Item source, string screenName)
    signal drawerRequested(Component content, var props, Item source, string screenName)
    signal drawerCloseRequested

    function close(): void {
        if (!root.drawerOpen && root.openPage === "")
            return;
        root.openPage = "";
        root.sourceWidget = null;
        root.sourceAnchor = null;
        root.drawerCloseRequested();
    }

    function show(page: string, source: Item, output: string): bool {
        if (root.locked || Popouts.modalActive)
            return false;
        if (page !== "settings" && page !== "overflow" && !StatusIcons.icons.some(icon => icon.id === page))
            return false;
        if (PickerRegistry.openScreen !== "") {
            PickerRegistry.requestPanel("status-icons");
            return true;
        }
        const anchor = source?.requestAnchor || source;
        const target = output ? BarRegistry.screenNamed(output) : BarRegistry.screenOf(anchor);
        const targetName = target?.name || "";
        const repeated = root.drawerOpen && root.openPage === page && root.sourceWidget === source && root.screenName === targetName;
        if (repeated) {
            root.close();
            return true;
        }
        root.sourceWidget = source;
        root.sourceAnchor = anchor;
        root.openPage = page;
        root.screenName = targetName;
        const centre = BarRegistry.anchorCenterFor(anchor);
        const railT = centre >= 0 && target?.geometry.width > 0 ? Math.max(0, Math.min(1, centre / target.geometry.width)) : 0.5;
        root.drawerRequested(panelComponent, {
            "routing": root,
            "page": page,
            "railT": railT,
            // The first control shows its ring only after a key.
            "focusReason": source?.openReason ?? Qt.OtherFocusReason
        }, source, targetName);
        return true;
    }

    onDrawerOpenChanged: {
        if (!drawerOpen) {
            root.openPage = "";
            root.sourceWidget = null;
            root.sourceAnchor = null;
        }
    }

    Binding {
        target: root.sourceWidget
        property: "expandedStatusPage"
        value: root.openPage
        when: target !== null && root.drawerOpen
        restoreMode: Binding.RestoreBindingOrValue
    }

    Component {
        id: panelComponent
        StatusIconsPanel {
            required property QtObject routing
            controller: StatusIcons
            decoration: ShellChrome.decorationComponent
            onPageChanged: {
                if (routing)
                    routing.openPage = page;
            }
            onCloseRequested: routing.close()
            onDetailRequested: panelId => {
                const source = routing.sourceWidget;
                const output = routing.screenName;
                routing.detailRequested(panelId, source, output);
            }
        }
    }

    Connections {
        target: PickerRegistry
        function onPanelRequested(panelId: string, output: string): void {
            if (panelId === "status-icons")
                root.show("settings", null, output);
        }
    }

    onLockedChanged: {
        if (locked)
            root.close();
    }

    IpcTarget {
        target: "status-icons"
        function show(page: string): bool {
            return root.show(page || "settings", null, "");
        }
        function hide(): void {
            root.close();
        }
    }
}
