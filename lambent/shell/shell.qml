// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// NO `pragma ComponentBehavior: Bound` here, and it must not be added back.
// Inline Components in this file are instantiated from C++ with a context
// that is not their declaring one: PerScreenPanels builds each BarHost with a
// fresh QQmlContext carrying `modelData`, and LayerPopoutTransport builds
// modal popout components against the engine's root context.

import Phosphor.Bar
import Phosphor.ControlCenter
import Phosphor.Dashboard
import Phosphor.Design as Design
import Phosphor.Ipc
import Phosphor.Launcher
import Phosphor.Lock
import Phosphor.Notifications
import Phosphor.OSD
import Phosphor.Picker
import Phosphor.Polkit
import Phosphor.Popout
import Phosphor.Power
import Phosphor.Shell
import Phosphor.Theme
import QtQuick
import org.phosphor.surface as PhosphorSurface

// Composition root for the floating bar, unified ShellBody drawer, Stage
// overview and system modal surfaces.
Item {
    id: root

    // Sync reduced motion and design tokens into both Phosphor.Theme and
    // Phosphor.Design so every surface follows the persisted appearance store.
    Binding {
        target: Motion
        property: "reducedMotion"
        value: ShellMotion.reducedMotion || !Appearance.settings.motion
    }
    Binding {
        target: Design.Motion
        property: "reduced"
        value: ShellMotion.reducedMotion || !Appearance.settings.motion
    }
    Binding {
        target: Design.Theme
        property: "scheme"
        value: Appearance.light ? "light" : "dark"
    }
    Binding {
        target: Design.Theme
        property: "glow"
        value: Appearance.glow
    }
    Binding {
        target: Design.Theme
        property: "material"
        value: Appearance.glass ? "glass" : "solid"
    }
    // One source of color: the roles of the appearance. Every Phosphor.Design
    // surface retints with the shell's own colors, and the shell's focus
    // choice (-1 follows the theme) picks the focus color.
    Binding {
        target: Design.Theme
        property: "palette"
        value: AppearanceStore.roles
    }
    Binding {
        target: Design.Theme
        property: "focusStop"
        value: Appearance.settings.focusStop
    }
    Binding {
        target: Design.Theme
        property: "backdropLuminance"
        value: AppearanceStore.backdropLuminance
    }
    // One glass: the Phosphor.Design surfaces take the opacity of the shell.
    Binding {
        target: Design.Theme
        property: "glassOpacity"
        value: Appearance.surfaceOpacity
    }
    // The status colors, the focus and the drop target of the shell are
    // Design.Theme's: harmonized with the palette and checked for contrast.
    // The focus follows the focus choice of the shell.
    Binding {
        target: Appearance
        property: "focus"
        value: Design.Theme.focus
    }
    Binding {
        target: Appearance
        property: "target"
        value: Design.Theme.target
    }
    Binding {
        target: Appearance
        property: "danger"
        value: Design.Theme.danger
    }
    Binding {
        target: Appearance
        property: "success"
        value: Design.Theme.success
    }
    Binding {
        target: Appearance
        property: "warning"
        value: Design.Theme.warning
    }
    Binding {
        target: Design.Metrics
        property: "corners"
        value: Appearance.radius
    }
    Binding {
        target: Design.Metrics
        property: "density"
        value: Appearance.compact ? "compact" : "comfortable"
    }
    Binding {
        target: Design.Metrics
        property: "spread"
        value: Appearance.gap
    }

    // ─── Unified One-Drawer State ───────────────────────────────────────
    // Every bar-anchored panel opens inside BarHost's ShellBody drawer.
    // Switching from one chip to another updates drawerSpec atomically
    // without closing, so the same drawer glides across the bar and resizes.
    property var drawerSpec: null
    // Each open, switch, rebuild, flash and close of a drawer writes a new
    // drawerSpec, so this one handler sees all of them. A drawer is no popout
    // surface. Tell the idle heap trim to wait until the drawer has settled.
    onDrawerSpecChanged: HeapTrim.postpone()
    readonly property string drawerId: root.drawerSpec ? String(root.drawerSpec.id || "") : ""
    readonly property string drawerScreen: root.drawerSpec ? String(root.drawerSpec.screen || "") : ""
    property int _drawerRevision: 0
    property Item _lastPanelSource: null

    function closeDrawer(): void {
        transientDrawer.stop();
        if (root.drawerId === "")
            return;
        root.drawerSpec = null;
        BarRegistry.setOpenPanel("", null);
    }

    readonly property bool sessionLocked: sessionCoordinator.lock ? sessionCoordinator.lock.state !== 0 : false

    function openDrawer(id: string, anchor: string, content: Component, props: var, source: Item, screenName: string, opts: var): void {
        if (Popouts.modalActive || root.sessionLocked)
            return;
        transientDrawer.stop();
        const target = screenName ? BarRegistry.screenNamed(screenName) : BarRegistry.screenOf(source);
        const resolvedScreen = target ? target.name : (screenName || "");
        root._lastPanelSource = source;
        root._drawerRevision += 1;
        root.drawerSpec = {
            "id": id,
            "anchor": anchor || id,
            "screen": resolvedScreen,
            "content": content,
            "props": props || ({}),
            "interactive": opts?.interactive !== undefined ? opts.interactive : true,
            "keyboard": opts?.keyboard !== undefined ? opts.keyboard : true,
            "dismissOnOutsideClick": opts?.dismissOnOutsideClick !== undefined ? opts.dismissOnOutsideClick : true,
            "revision": root._drawerRevision
        };
        BarRegistry.setOpenPanel(id, source);
    }

    function toggleDrawer(id: string, anchor: string, content: Component, props: var, source: Item, screenName: string, opts: var): void {
        const target = screenName ? BarRegistry.screenNamed(screenName) : BarRegistry.screenOf(source);
        const resolvedScreen = target ? target.name : (screenName || "");
        if (root.drawerId === id && (resolvedScreen === "" || root.drawerScreen === resolvedScreen)) {
            root.closeDrawer();
            return;
        }
        root.openDrawer(id, anchor, content, props, source, resolvedScreen, opts);
    }

    // Flash a transient chip-anchored panel (OSD or arrival toast). Never
    // interrupts a user-opened drawer.
    function flashDrawer(id: string, anchor: string, content: Component, props: var, screenName: string, durationMs: int, opts: var): void {
        root._showTransient(root._transientSpec(id, anchor, content, props, screenName, opts), durationMs);
    }

    function _transientSpec(id: string, anchor: string, content: Component, props: var, screenName: string, opts: var): var {
        return {
            "id": id,
            "anchor": anchor,
            "screen": screenName || "",
            "content": content,
            "props": props || ({}),
            "interactive": opts?.interactive !== undefined ? opts.interactive : false,
            "keyboard": false,
            "dismissOnOutsideClick": false
        };
    }

    // The drawer's toast of a notification.
    function _toastSpec(notification: var): var {
        return root._transientSpec("toast", "notification", toastDrawerComponent, {
            "notification": notification,
            "hidePreview": !Appearance.notificationPreviews
        }, "", {
            "interactive": true
        });
    }

    // The toast's time for timeoutMs from the notification rules: 0 for no
    // limit, and -1 for the default 4 s.
    function _toastDuration(timeoutMs: int): int {
        return timeoutMs === 0 ? 0 : (timeoutMs > 0 ? timeoutMs : 4000);
    }

    function _showTransient(spec: var, durationMs: int): void {
        if (Popouts.modalActive || root.sessionLocked)
            return;
        if (root.drawerId !== "" && root.drawerId !== "osd" && root.drawerId !== "toast")
            return;
        root._drawerRevision += 1;
        const next = Object.assign({}, spec, {
            "revision": root._drawerRevision
        });
        transientDrawer.flash(next, durationMs, root.drawerSpec);
        root.drawerSpec = next;
    }

    // An OSD that comes over a toast holds it, and the toast comes back
    // for the rest of its time after the OSD.
    TransientDrawer {
        id: transientDrawer

        onEnded: {
            if (root.drawerId === "osd" || root.drawerId === "toast")
                root.closeDrawer();
        }
        onToastReturned: (spec, durationMs) => {
            if (root.drawerId !== "osd")
                return;
            root._showTransient(spec, durationMs);
            if (root.drawerId === "osd")
                root.closeDrawer();
        }
    }

    Connections {
        target: Popouts
        function onModalActiveChanged(): void {
            if (Popouts.modalActive)
                root.closeDrawer();
        }
    }

    readonly property bool nativeOverviewAvailable: typeof CompositorLive !== "undefined" && CompositorLive !== null && CompositorLive.connected

    Connections {
        target: typeof CompositorLive !== "undefined" ? CompositorLive : null
        function onOverviewActiveChanged(): void {
            if (CompositorLive && CompositorLive.overviewActive) {
                root.closeDrawer();
                Popouts.close(Popouts.handleFor("dashboard"));
            }
        }
    }

    Connections {
        target: typeof IdleRegistry !== "undefined" ? IdleRegistry : null
        function onLockRequested(): void {
            root.closeDrawer();
            if (sessionCoordinator.lock)
                sessionCoordinator.lock.lock();
        }
    }

    // ShellChrome resolves the daemon's effective decoration tree for each surface path.
    Component {
        id: chromeDecoration

        PhosphorSurface.SurfaceDecoration {
            property string surfacePath: ""
            property bool focused: true

            decorationChain: ShellChrome.revision >= 0 && surfacePath !== "" ? ShellChrome.chainFor(surfacePath) : []
            decorationReloadGeneration: ShellChrome.decorationReloadGeneration
            decorationOuterPadding: ShellChrome.revision >= 0 && surfacePath !== "" ? ShellChrome.outerPaddingFor(surfacePath) : 0
            surfaceFocused: focused
            animationsPaused: !Appearance.motion
            layeredStages: true
        }
    }
    Component.onCompleted: ShellChrome.decorationComponent = chromeDecoration

    PerScreenPanels {
        id: wallpapers

        model: PhosphorShell.screens

        delegate: WallpaperSurface {
            fallbackWallpaper: Component {
                DefaultWallpaper {}
            }
            service: PhosphorShell.wallpaper
        }
    }

    PerScreenPanels {
        id: bars

        model: PhosphorShell.screens

        delegate: BarHost {
            id: bar

            readonly property bool _drawerHere: root.drawerSpec !== null && root.drawerId !== "" && (root.drawerScreen === "" || (bar.screen && root.drawerScreen === bar.screen.name))

            decoration: ShellChrome.decorationComponent
            drawerSpec: bar._drawerHere ? root.drawerSpec : null
            onDrawerCloseRequested: root.closeDrawer()

            paneAnchor: "controlcenter"
            paneWidth: Tokens.pane_width
            paneDepth: Tokens.pane_depth
            paneOpen: bar.screen ? ControlCenterRegistry.openScreen === bar.screen.name : false

            onOverviewRequested: root.toggleDashboard(bar.screen)

            readonly property string blurMaterial: Appearance.settings.material
            onBlurMaterialChanged: applyBlur()
            readonly property var bandWindow: bar.bandItem ? bar.bandItem.Window.window : null
            readonly property real bandBlurRadius: bar.bandItem ? bar.bandItem.radius : 0
            readonly property real mapBlurRadius: Appearance.radius
            function applyBlur(): void {
                if (bar.bandWindow)
                    ShellEffects.setBlurBehind(bar.bandItem, Appearance.settings.material !== "solid" ? bar.bandRect : Qt.rect(0, 0, 0, 0), Appearance.settings.material !== "solid" ? bar.mapBlurRect : Qt.rect(0, 0, 0, 0), bar.bandBlurRadius, bar.mapBlurRadius);
            }
            onBandWindowChanged: applyBlur()
            onBandRectChanged: applyBlur()
            onMapBlurRectChanged: applyBlur()
            onBandBlurRadiusChanged: applyBlur()
            onMapBlurRadiusChanged: applyBlur()
            Component.onCompleted: {
                applyBlur();
            }

            paneContent: Component {
                QuickSettingsSurface {
                    decoration: ShellChrome.decorationComponent
                    onCloseRequested: root.closeDrawer()
                }
            }
        }
    }

    Loader {
        id: dockLoader

        active: false
        Component.onCompleted: active = Appearance.dockEnabled

        sourceComponent: Component {
            PerScreenPanels {
                id: docks

                model: PhosphorShell.screens

                delegate: DockHost {
                    appsModel: AppRegistry
                    locked: root.sessionLocked
                }
            }
        }
    }

    // ─── Chip-Anchored OSD Bridge ───────────────────────────────────────
    Component {
        id: osdDrawerComponent

        OsdDrawerPanel {}
    }

    QtObject {
        id: osdDrawerBridge

        // Untyped parameters so C++ QMetaObject::invokeMethod(..., Q_ARG(QVariant, ...)) matches.
        function show(kind, value, active, targetScreen) {
            const k = String(kind || "");
            if (!k || OsdRegistry.factoryIds.indexOf(k) < 0)
                return false;
            root.flashDrawer("osd", "controlcenter", osdDrawerComponent, {
                "kind": k,
                "value": Number(value ?? 0),
                "active": active === true
            }, String(targetScreen || ""), 1500, {
                "interactive": false,
                "keyboard": false,
                "dismissOnOutsideClick": false
            });
            return true;
        }
    }

    Component {
        id: toastDrawerComponent

        ToastDrawerCard {
            onOpenInboxRequested: root.toggleWidgetPanel("notification", null)
            onDismissRequested: id => {
                if (id > 0)
                    NotificationRegistry.setExpiryPaused(id, false, "toast");
                transientDrawer.dropToast();
                if (root.drawerId === "toast")
                    root.closeDrawer();
            }
        }
    }

    // Attach OSD bridge on startup and detach on reload.
    Item {
        Component.onCompleted: OsdRegistry.attachHost(osdDrawerBridge)
        Component.onDestruction: OsdRegistry.detachHost(osdDrawerBridge)
    }

    NotificationSurfaces {
        id: notificationSurfaces

        locked: root.sessionLocked
        centerOpen: root.drawerId === "notification"
        toastOpen: transientDrawer.toastShown
        popupBlocked: Popouts.modalActive || (root.drawerId !== "" && root.drawerId !== "osd" && root.drawerId !== "toast")
        rules: NotificationRulesRegistry
        onOpenCenterRequested: root.toggleWidgetPanel("notification", null)
        onCloseCenterRequested: {
            // A hide also takes the toast that an OSD covers.
            transientDrawer.dropToast();
            if (root.drawerId === "notification" || root.drawerId === "toast")
                root.closeDrawer();
        }
        onToastFlashRequested: (notification, timeoutMs) => {
            root._showTransient(root._toastSpec(notification), root._toastDuration(timeoutMs));
        }
        // An OSD that covers the toast keeps its time, and the toast
        // returns with the change after it.
        onToastUpdateRequested: (notification, timeoutMs) => {
            const spec = root._toastSpec(notification);
            const duration = root._toastDuration(timeoutMs);
            if (!transientDrawer.replaceHeld(spec, duration))
                root._showTransient(spec, duration);
        }
        onToastDismissRequested: {
            transientDrawer.dropToast();
            if (root.drawerId === "toast")
                root.closeDrawer();
        }
    }

    AppearanceSurfaces {
        locked: root.sessionLocked
    }

    StatusIconSurfaces {
        id: statusSurfaces

        locked: root.sessionLocked
        drawerOpen: root.drawerId === "status-icons"
        onDrawerRequested: (content, props, source, screenName) => {
            root.openDrawer("status-icons", "controlcenter", content, props, source, screenName, {
                "interactive": true,
                "keyboard": true,
                "dismissOnOutsideClick": true
            });
        }
        onDrawerCloseRequested: {
            if (root.drawerId === "status-icons")
                root.closeDrawer();
        }
        onDetailRequested: (panelId, source, screenName) => {
            if (panelId === "notification")
                root.toggleWidgetPanel(panelId, source, screenName);
            else
                root.toggleControlCenter(source, panelId, screenName);
        }
    }

    // ─── Drawer Panel Components ────────────────────────────────────────
    Component {
        id: paneComponent

        QuickSettingsSurface {
            decoration: ShellChrome.decorationComponent
            onCloseRequested: root.closeDrawer()
        }
    }

    SessionLockCoordinator {
        id: sessionCoordinator
    }

    SessionLockScreens {
        coordinator: sessionCoordinator
        notificationCount: NotificationRegistry.unreadCount
    }

    Component {
        id: powerMenuComponent

        PowerMenu {
            onCloseRequested: root.closeDrawer()
        }
    }

    function openQuickSettingsPanel(panelId: string): void {
        const source = root._lastPanelSource;
        const screenName = root.drawerScreen || ControlCenterRegistry.screenOf(source)?.name || "";
        if (panelId === "appearance") {
            root.closeDrawer();
            PickerRegistry.show(screenName);
        } else {
            root.toggleWidgetPanel(panelId, source, screenName);
        }
    }

    Connections {
        target: ControlCenterRegistry
        function onPanelRequested(panelId: string): void {
            root.openQuickSettingsPanel(panelId);
        }
        function onControlCenterRequested(panelId: string): void {
            root.toggleControlCenter(root._lastPanelSource);
        }
    }

    Connections {
        target: PickerRegistry
        function onOpeningFailed(error: string): void {
            NotificationRegistry.send(qsTr("Could not open Appearance"), error);
        }
    }

    function toggleControlCenter(source: Item, initialPanel = "", screenName = ""): void {
        root._lastPanelSource = source;
        const target = screenName ? BarRegistry.screenNamed(screenName) : ControlCenterRegistry.screenOf(source);
        const centre = BarRegistry.anchorCenterFor(source);
        const anchored = centre >= 0;
        const railT = anchored && target && target.geometry.width > 0 ? Math.max(0, Math.min(1, centre / target.geometry.width)) : 0.5;
        const props = {
            "railT": railT,
            "panelWidth": Appearance.panelWidth,
            "initialPanel": initialPanel
        };
        if (initialPanel !== "")
            root.openDrawer("controlcenter", "controlcenter", paneComponent, props, source, target ? target.name : screenName, {
                "interactive": true,
                "keyboard": true,
                "dismissOnOutsideClick": true
            });
        else
            root.toggleDrawer("controlcenter", "controlcenter", paneComponent, props, source, target ? target.name : screenName, {
                "interactive": true,
                "keyboard": true,
                "dismissOnOutsideClick": true
            });
    }

    // Power menu opens in the unified bar drawer anchored to the power chip.
    function togglePowerMenu(source: Item): void {
        root.toggleDrawer("power", "power", powerMenuComponent, {
            "session": sessionCoordinator.session
        }, source, "", {
            "interactive": true,
            "keyboard": true,
            "dismissOnOutsideClick": true
        });
    }

    readonly property var widgetPanels: ({
            "tray": {
                "component": trayPanelComponent,
                "anchor": "tray",
                "keyboard": true
            },
            "systemmetrics": {
                "component": statsPanelComponent,
                "anchor": "systemmetrics",
                "keyboard": true
            },
            "network": {
                "component": networkPanelComponent,
                "anchor": "controlcenter",
                "keyboard": true
            },
            "bluetooth": {
                "component": bluetoothPanelComponent,
                "anchor": "controlcenter",
                "keyboard": true
            },
            "audio": {
                "component": audioPanelComponent,
                "anchor": "controlcenter",
                "keyboard": true
            },
            "battery": {
                "component": batteryPanelComponent,
                "anchor": "controlcenter",
                "keyboard": true
            },
            "media": {
                "component": mediaPanelComponent,
                "anchor": "media",
                "keyboard": false
            },
            "notification": {
                "component": notificationPanelComponent,
                "anchor": "notification",
                "keyboard": true
            },
            "clock": {
                "component": calendarPanelComponent,
                "anchor": "clock",
                "keyboard": true
            }
        })

    Component {
        id: networkPanelComponent

        NetworkPanel {
            onBackRequested: ControlCenterRegistry.requestControlCenter("network")
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: bluetoothPanelComponent

        BluetoothPanel {
            onBackRequested: ControlCenterRegistry.requestControlCenter("bluetooth")
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: audioPanelComponent

        AudioPanel {
            onBackRequested: ControlCenterRegistry.requestControlCenter("audio")
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: batteryPanelComponent

        BatteryPanel {
            onBackRequested: ControlCenterRegistry.requestControlCenter("battery")
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: mediaPanelComponent

        MediaPanel {}
    }

    Component {
        id: notificationPanelComponent

        NotificationPanel {
            rulesModel: NotificationRulesRegistry
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: statsPanelComponent
        StatsPanel {
            onCloseRequested: root.closeDrawer()
            onNetworkSettingsRequested: ControlCenterRegistry.requestControlCenter("systemmetrics")
        }
    }

    Component {
        id: trayPanelComponent
        TrayPanel {
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: calendarPanelComponent

        CalendarPanel {
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: appWindowsPanelComponent

        AppWindowsPanel {
            id: appWindowsPanel

            property string appId: ""
            property int _modelRev: 0

            app: {
                void _modelRev;
                if (appId === "")
                    return null;
                const found = AppRegistry.appById(appId);
                return found && found.id ? found : null;
            }

            onAppChanged: {
                if (appId !== "" && app === null && root.drawerId === "appstrip-windows")
                    root.closeDrawer();
            }

            Connections {
                target: AppRegistry
                function onItemsChanged(): void {
                    appWindowsPanel._modelRev += 1;
                }
            }

            onWindowActivated: windowId => AppRegistry.focusWindow(windowId)
            onWindowClosed: windowId => AppRegistry.closeWindow(windowId)
            onNewWindowRequested: appId => AppRegistry.launchApp(appId)
            onTogglePinRequested: appId => AppRegistry.togglePinned(appId)
            onQuitRequested: appId => AppRegistry.quitApp(appId)
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: appOverflowPanelComponent

        AppOverflowPanel {
            id: appOverflowPanel

            property Item sourceWidget: null
            property bool overflowOnly: false

            hiddenApps: {
                if (overflowOnly)
                    return sourceWidget ? (sourceWidget.hiddenApps || []) : [];
                return AppRegistry ? AppRegistry.items.filter(e => e.separator !== true) : [];
            }

            onHiddenAppsChanged: {
                if (overflowOnly && hiddenApps.length === 0 && root.drawerId === "appstrip-more")
                    root.closeDrawer();
            }

            onAppActivated: (appId, windowId) => {
                if (windowId !== "") {
                    AppRegistry.focusWindow(windowId);
                    root.closeDrawer();
                    return;
                }
                const entry = AppRegistry.appById(appId);
                if (!entry || !entry.id || !entry.running) {
                    AppRegistry.launchApp(appId);
                    root.closeDrawer();
                } else if ((entry.windows ?? 0) === 1) {
                    AppRegistry.focusApp(appId);
                    root.closeDrawer();
                } else {
                    root.openDrawer("appstrip-windows", "appstrip", appWindowsPanelComponent, {
                        "appId": String(entry.id)
                    }, root._lastPanelSource, root.drawerScreen, {
                        "interactive": true,
                        "keyboard": true,
                        "dismissOnOutsideClick": true
                    });
                }
            }
            onAppMenuRequested: appId => {
                root.openDrawer("appstrip-windows", "appstrip", appWindowsPanelComponent, {
                    "appId": appId
                }, root._lastPanelSource, root.drawerScreen, {
                    "interactive": true,
                    "keyboard": true,
                    "dismissOnOutsideClick": true
                });
            }
            onCloseRequested: root.closeDrawer()
        }
    }

    function toggleWidgetPanel(id: string, source: Item, screenName = ""): void {
        const panel = root.widgetPanels[id];
        if (!panel)
            return;
        root._lastPanelSource = source;
        const anchorSource = id === "tray" && source?.requestAnchor ? source.requestAnchor : source;
        const centre = BarRegistry.anchorCenterFor(anchorSource);
        const anchored = centre >= 0;
        const screen = screenName ? BarRegistry.screenNamed(screenName) : BarRegistry.screenOf(source);
        const railT = anchored && screen && screen.geometry.width > 0 ? Math.max(0, Math.min(1, centre / screen.geometry.width)) : 0.5;
        const directMenu = id === "tray" ? source?.requestedMenuKey || "" : "";
        if (directMenu) {
            const entry = TrayModel.lookup(directMenu);
            if (!entry.menuPath || entry.menuPath === "/") {
                const point = anchorSource.mapToGlobal(anchorSource.width / 2, anchorSource.height / 2);
                source.requestedMenuKey = "";
                Qt.callLater(() => TrayModel.context(entry, point));
                return;
            }
        }
        const props = id === "tray" ? {
            "railT": railT,
            "sourceWidget": source,
            "initialMenuKey": directMenu
        } : {
            "railT": railT
        };
        const targetName = screen ? screen.name : screenName;
        if (directMenu)
            root.openDrawer(id, panel.anchor, panel.component, props, source, targetName, {
                "interactive": true,
                "keyboard": panel.keyboard,
                "dismissOnOutsideClick": true
            });
        else
            root.toggleDrawer(id, panel.anchor, panel.component, props, source, targetName, {
                "interactive": true,
                "keyboard": panel.keyboard,
                "dismissOnOutsideClick": true
            });
        if (id === "tray" && source)
            source.requestedMenuKey = "";
    }

    Connections {
        target: BarRegistry

        function onWidgetActivated(id: string, source: Item): void {
            if (id !== "placementmap") {
                Popouts.close(Popouts.handleFor("dashboard"));
                if (root.nativeOverviewAvailable && CompositorLive.overviewActive)
                    CompositorLive.setOverview(false);
            }
            if (Popouts.modalActive && id !== "power")
                return;
            if (id === "placementmap" && source)
                source.expandRequested(false);
            else if (id === "compositor") {
                if (typeof CompositorLive !== "undefined" && CompositorLive)
                    CompositorLive.cycleLayoutMode("");
            } else if (id === "power")
                root.togglePowerMenu(source);
            else if (id === "appearance") {
                root.closeDrawer();
                PickerRegistry.toggle(ControlCenterRegistry.screenOf(source)?.name || "");
            } else if (id === "launcher")
                root.toggleLauncher(source);
            else if (id === "appstrip") {
                const action = source?.requestedAction || "";
                const appId = source?.requestedAppId || "";
                root._lastPanelSource = source;
                if (action === "more") {
                    root.toggleDrawer("appstrip-more", "appstrip", appOverflowPanelComponent, {
                        "sourceWidget": source,
                        "overflowOnly": true
                    }, source, "", {
                        "interactive": true,
                        "keyboard": true,
                        "dismissOnOutsideClick": true
                    });
                } else if (appId !== "") {
                    const sameOpen = root.drawerId === "appstrip-windows" && String(root.drawerSpec?.props?.appId || "") === appId;
                    if (sameOpen) {
                        root.closeDrawer();
                    } else {
                        root.openDrawer("appstrip-windows", "appstrip", appWindowsPanelComponent, {
                            "appId": appId
                        }, source, "", {
                            "interactive": true,
                            "keyboard": true,
                            "dismissOnOutsideClick": true
                        });
                    }
                } else {
                    root.toggleDrawer("appstrip-more", "appstrip", appOverflowPanelComponent, {
                        "sourceWidget": null,
                        "overflowOnly": false
                    }, source, "", {
                        "interactive": true,
                        "keyboard": true,
                        "dismissOnOutsideClick": true
                    });
                }
                if (source) {
                    source.requestedAction = "";
                    source.requestedAppId = "";
                }
            } else if (id === "controlcenter" && source?.requestedStatusPage) {
                statusSurfaces.show(source.requestedStatusPage, source, "");
                source.requestedStatusPage = "";
                source.requestAnchor = null;
            } else if (id === "controlcenter")
                root.toggleControlCenter(source);
            else
                root.toggleWidgetPanel(id, source);
        }
    }

    // Typed commands also drive the nested harness through its private socket.
    IpcTarget {
        target: "appearance"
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

    IpcTarget {
        target: "bar"

        function activate(id: string): bool {
            return BarRegistry.activateWidget(id);
        }
    }

    IpcTarget {
        target: "dock"

        function enable(enabled: bool): bool {
            return AppearanceStore.setValue("dockEnabled", enabled);
        }
        function edge(name: string): bool {
            return AppearanceStore.setValue("dockEdge", name);
        }
        function autoHide(mode: string): bool {
            return AppearanceStore.setValue("dockAutoHide", mode);
        }
        function iconSize(size: int): bool {
            return AppearanceStore.setValue("dockIconSize", size);
        }
        function magnify(percent: int): bool {
            return AppearanceStore.setValue("dockMagnify", percent);
        }
        function scope(mode: string): bool {
            return AppearanceStore.setValue("appsScope", mode);
        }
        function grouping(mode: string): bool {
            return AppearanceStore.setValue("appsGrouping", mode);
        }
        function pin(appId: string): void {
            AppRegistry.pinApp(appId);
        }
        function unpin(appId: string): void {
            AppRegistry.unpinApp(appId);
        }
        function openApp(appId: string): bool {
            if (!appId)
                return false;
            const entry = AppRegistry.appById(appId);
            if (!entry || !entry.id)
                return false;
            root.openDrawer("appstrip-windows", "appstrip", appWindowsPanelComponent, {
                "appId": String(entry.id)
            }, null, "", {
                "interactive": true,
                "keyboard": true,
                "dismissOnOutsideClick": true
            });
            return true;
        }
    }

    IpcTarget {
        target: "power"

        function show(): void {
            if (root.drawerId !== "power")
                root.togglePowerMenu(null);
        }

        function toggle(): void {
            root.togglePowerMenu(null);
        }

        function hide(): void {
            if (root.drawerId === "power")
                root.closeDrawer();
        }
    }

    IpcTarget {
        target: "control-center"

        function show(): void {
            if (root.drawerId !== "controlcenter")
                root.toggleControlCenter(null);
        }

        function toggle(): void {
            root.toggleControlCenter(null);
        }

        function hide(): void {
            if (root.drawerId === "controlcenter")
                root.closeDrawer();
        }
    }

    // Launcher opens from the launcher chip in the unified bar drawer.
    Component {
        id: launcherComponent

        Launcher {
            results: LauncherResults
            catalog: LauncherCatalog
            decoration: ShellChrome.decorationComponent
            map: Screen.name ? PlacementMap.forScreen(Screen.name) : null
            Component.onCompleted: reset()
            onActivated: root.closeDrawer()
            onDismissed: root.closeDrawer()
        }
    }

    function openLauncherWith(props: var, source = null): void {
        const merged = {
            "initialQuery": props && props.initialQuery !== undefined ? props.initialQuery : "",
            "initialFilter": props && props.initialFilter !== undefined ? props.initialFilter : "",
            "initialCategory": props && props.initialCategory !== undefined ? props.initialCategory : "recent",
            "openRevision": root._drawerRevision + 1
        };
        root.openDrawer("launcher", "launcher", launcherComponent, merged, source, "", {
            "interactive": true,
            "keyboard": true,
            "dismissOnOutsideClick": true
        });
    }

    function toggleLauncher(source = null): void {
        const defaults = {
            "initialQuery": "",
            "initialFilter": "",
            "initialCategory": "recent",
            "openRevision": root._drawerRevision + 1
        };
        root.toggleDrawer("launcher", "launcher", launcherComponent, defaults, source, "", {
            "interactive": true,
            "keyboard": true,
            "dismissOnOutsideClick": true
        });
    }

    IpcTarget {
        target: "osd"

        function show(kind: string, value: int): bool {
            return OsdRegistry.show(kind, value, "");
        }
    }

    IpcTarget {
        target: "launcher"

        function show(): void {
            if (root.drawerId !== "launcher")
                root.toggleLauncher(null);
        }

        function showEmoji(): void {
            root.openLauncherWith({
                "initialFilter": "emoji"
            }, null);
        }

        function open(query: string, filter: string, category: string): void {
            root.openLauncherWith({
                "initialQuery": query || "",
                "initialFilter": filter || "",
                "initialCategory": category || "recent"
            }, null);
        }

        function toggle(): void {
            root.toggleLauncher(null);
        }

        function toggleEmoji(): void {
            if (root.drawerId === "launcher") {
                root.closeDrawer();
            } else {
                showEmoji();
            }
        }

        function hide(): void {
            if (root.drawerId === "launcher")
                root.closeDrawer();
        }
    }

    IpcTarget {
        target: "lock"

        function lock(): void {
            root.closeDrawer();
            if (sessionCoordinator.lock)
                sessionCoordinator.lock.lock();
        }
    }

    IpcTarget {
        target: "picker"

        function show(): bool {
            root.closeDrawer();
            return PickerRegistry.show("");
        }

        function toggle(): bool {
            root.closeDrawer();
            return PickerRegistry.toggle("");
        }

        function hide(): void {
            PickerRegistry.hide();
        }
    }

    // ─── Modal Surfaces (Do Not Open From the Bar) ──────────────────────
    property string polkitHandle: ""
    property var polkitRequest: null

    Connections {
        target: Popouts
        function onPopoutClosed(popoutId: string, handle: string): void {
            if (popoutId !== "polkit" || handle !== root.polkitHandle)
                return;
            const request = root.polkitRequest;
            root.polkitHandle = "";
            root.polkitRequest = null;
            if (request && PolkitRegistry.activeRequest === request)
                PolkitRegistry.cancel();
        }
    }

    Component {
        id: polkitComponent
        PolkitSurface {
            agent: PolkitRegistry
            decoration: ShellChrome.decorationComponent
            surfaceEffects: ShellEffects
            keyboard: LockKeyboard {}
            errorText: PolkitRegistry.lastError
            Component.onDestruction: {
                if (request && PolkitRegistry.activeRequest === request)
                    PolkitRegistry.cancel();
            }
        }
    }

    function openPolkitPrompt(): void {
        root.closeDrawer();
        const request = PolkitRegistry.activeRequest;
        const pid = PolkitRegistry.requesterPid;
        const compositorWindows = typeof CompositorLive !== "undefined" && CompositorLive && CompositorLive.connected ? CompositorLive.windows : [];
        const toplevelEntries = typeof Toplevels !== "undefined" && Toplevels && Toplevels.toplevels ? Toplevels.toplevels : [];
        const matched = PolkitRegistry.findWindowByPid(pid, compositorWindows, toplevelEntries);
        const windowId = matched && matched.windowId ? String(matched.windowId) : "";
        let screenName = matched && matched.screenName ? String(matched.screenName) : "";
        let anchorRect = matched && matched.anchorRect ? matched.anchorRect : Qt.rect(0, 0, 0, 0);
        if (windowId !== "") {
            const names = screenName !== "" ? [screenName] : PolkitRegistry.screenNames();
            for (let i = 0; i < names.length; ++i) {
                const map = PlacementMap.forScreen(names[i]);
                if (!map)
                    continue;
                const r = map.cellRect(windowId);
                if (r && r.width > 0 && r.height > 0) {
                    if (screenName === "")
                        screenName = names[i];
                    anchorRect = r;
                    break;
                }
            }
        }
        const screen = PolkitRegistry.screenNamed(screenName);
        if (!screen) {
            PolkitRegistry.cancel();
            return;
        }
        if (screenName !== "" && screen.name !== screenName)
            anchorRect = Qt.rect(0, 0, 0, 0);
        PolkitRegistry.setPlacement(screen.name, anchorRect);
        const handle = Popouts.open({
            "popoutId": "polkit",
            "content": polkitComponent,
            "targetScreen": screen,
            "anchor": PhosphorPopout.Anchor.ScreenCenter,
            "exclusive": PhosphorPopout.ExclusiveMode.Modal,
            "keyboardFocus": true,
            "exclusiveKeyboard": true,
            "dismissOnFocusLoss": false,
            "props": {
                "request": request,
                "requester": PolkitRegistry.requesterName,
                "requesterProgram": PolkitRegistry.requesterProgram,
                "resourceText": PolkitRegistry.requesterResource
            }
        });
        if (handle === "") {
            if (PolkitRegistry.activeRequest === request)
                PolkitRegistry.cancel();
        } else {
            root.polkitHandle = handle;
            root.polkitRequest = request;
        }
    }

    Connections {
        target: sessionCoordinator.lock
        function onStateChanged(): void {
            if (root.sessionLocked) {
                root.closeDrawer();
                PolkitRegistry.cancel();
                if (root.nativeOverviewAvailable && CompositorLive.overviewActive)
                    CompositorLive.setOverview(false);
            }
        }
    }

    Connections {
        target: PolkitRegistry

        function onActiveRequestChanged(): void {
            if (PolkitRegistry.activeRequest) {
                if (!root.sessionLocked)
                    root.openPolkitPrompt();
                else
                    PolkitRegistry.cancel();
            } else
                Popouts.close(Popouts.handleFor("polkit"));
        }
    }

    Component {
        id: dashboardComponent

        StageOverview {
            id: stageOverview

            property Item _popoutHost: null

            implicitWidth: Screen.width
            implicitHeight: Screen.height
            screenName: Screen.name || ""
            workspaces: Workspaces
            surfaceEffects: ShellEffects
            mapFor: index => Screen.name ? PlacementMap.forScreenDesktop(Screen.name, index) : null
            open: true
            onCloseRequested: open = false
            onReleased: Popouts.close(Popouts.handleFor("dashboard"))

            Connections {
                target: stageOverview._popoutHost
                function onOpenChanged(): void {
                    if (stageOverview._popoutHost && !stageOverview._popoutHost.open)
                        stageOverview.open = false;
                }
            }
        }
    }

    function toggleDashboard(target = null): void {
        if (root.sessionLocked)
            return;
        if (root.nativeOverviewAvailable) {
            if (CompositorLive.overviewActive) {
                CompositorLive.setOverview(false);
                return;
            }
            if (Popouts.modalActive)
                return;
            root.closeDrawer();
            Popouts.close(Popouts.handleFor("dashboard"));
            CompositorLive.toggleOverview();
            return;
        }
        if (!Popouts.isOpen("dashboard") && Popouts.modalActive)
            return;
        root.closeDrawer();
        const request = {
            "popoutId": "dashboard",
            "content": dashboardComponent,
            "anchor": PhosphorPopout.Anchor.ScreenCenter,
            "exclusive": PhosphorPopout.ExclusiveMode.Modal,
            "keyboardFocus": true,
            "dismissOnFocusLoss": true
        };
        if (target)
            request.targetScreen = target;
        Popouts.toggle(request);
    }

    IpcTarget {
        target: "dashboard"

        function show(): void {
            if (root.sessionLocked || Popouts.modalActive)
                return;
            if (root.nativeOverviewAvailable) {
                root.closeDrawer();
                Popouts.close(Popouts.handleFor("dashboard"));
                CompositorLive.setOverview(true);
                return;
            }
            if (!Popouts.isOpen("dashboard"))
                root.toggleDashboard();
        }

        function toggle(): void {
            root.toggleDashboard();
        }

        function hide(): void {
            if (root.nativeOverviewAvailable)
                CompositorLive.setOverview(false);
            Popouts.close(Popouts.handleFor("dashboard"));
        }
    }

    CheatsheetSurface {
        locked: root.sessionLocked
    }

    FilePickerSurface {
        locked: root.sessionLocked
    }
}
