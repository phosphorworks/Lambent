// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// NO `pragma ComponentBehavior: Bound` here, and it must not be added back.
// Inline Components in this file are instantiated from C++ with a context
// that is not their declaring one: PerScreenPanels builds each BarHost with a
// fresh QQmlContext carrying `modelData`, and LayerPopoutTransport builds
// modal popout components against the engine's root context.

import Phosphor.Bar
import Phosphor.ControlCenter
import Phosphor.Design as Design
import Phosphor.Launcher
import Phosphor.Lock
import Phosphor.Notifications
import Phosphor.Picker
import Phosphor.Polkit
import Phosphor.Popout
import Phosphor.Power
import Phosphor.Shell
import Phosphor.Theme
import Phosphor.Widgets as Widgets
import QtQuick
import org.phosphor.surface as PhosphorSurface

// Composition root for the floating bar, unified ShellBody drawer and system
// modal surfaces. The overview is the one of Phosphor.
Item {
    id: root

    // The appearance store drives both Phosphor.Theme and Phosphor.Design.
    Widgets.ThemeSync {
        reducedMotion: ShellMotion.reducedMotion
    }

    onSessionLockedChanged: ShellScene.setSceneLocked(ipcScene, root.sessionLocked)
    onLockInUseChanged: ShellScene.setLockInUse(ipcScene, root.lockInUse)

    // What the targets of `lambentctl` (src/ipc/) can do with this scene. They
    // belong to the process, so they stay when the scene reloads. Each function
    // returns true when it did its work, and false when the scene refused.
    // ShellScene::functions() lists them.
    QtObject {
        id: ipcScene

        Component.onCompleted: {
            ShellScene.attach(ipcScene);
            ShellScene.setSceneLocked(ipcScene, root.sessionLocked);
            ShellScene.setLockInUse(ipcScene, root.lockInUse);
            ipcScene.tellLockState();
            ipcScene.tellOpenSurface();
            ShellScene.setTray(ipcScene, ipcScene.tray);
        }
        Component.onDestruction: ShellScene.detach(ipcScene)

        // What the user opened: its ID, its page and its output. Appearance
        // and the modal surfaces are above a drawer.
        readonly property list<string> openSurface: ipcScene.findOpenSurface()
        onOpenSurfaceChanged: ipcScene.tellOpenSurface()

        function tellOpenSurface(): void {
            ShellScene.setOpenSurface(ipcScene, ipcScene.openSurface[0], ipcScene.openSurface[1], ipcScene.openSurface[2]);
        }
        function findOpenSurface(): list<string> {
            if (root._cheatsheetOpen)
                return ["cheatsheet", "", cheatsheet.openScreen];
            if (root.nativeOverviewAvailable && CompositorLive.overviewActive)
                return ["dashboard", "", ""];
            if (PickerRegistry.openScreen !== "")
                return ["appearance", "", PickerRegistry.openScreen];
            if (root.drawerId === "" || root._transientDrawerOpen)
                return ["", "", ""];
            // No bar shows the drawer while its monitor is gone.
            if (root.drawerScreen !== "" && !PickerRegistry.screens.some(screen => screen.value === root.drawerScreen))
                return ["", "", ""];
            return [root.drawerId, ipcScene.openPageOf(root.drawerId), root.drawerScreen];
        }
        function openPageOf(id: string): string {
            return id === "status-icons" ? statusSurfaces.openPage : id === "controlcenter" ? root._quickSettingsPage : "";
        }

        // Null while no surface shows the tray. TrayModel tells the apps that there is a tray, and then an app can
        // close its window. So only the first surface that shows it makes the model.
        readonly property bool barHasTray: JSON.stringify(Appearance.settings.barLayout).includes('"tray"')
        readonly property QtObject tray: ipcScene.barHasTray || root.drawerId === "tray" ? TrayModel.presentation : null
        onTrayChanged: ShellScene.setTray(ipcScene, ipcScene.tray)

        // As a click on the icon does. There is no click, so the app gets the middle of the focused output.
        function activateTrayApp(key: string): bool {
            if (root.sessionLocked || Popouts.modalActive)
                return false;
            const entry = TrayModel.lookup(key);
            if (entry.itemIsMenu)
                return ipcScene.showTrayMenu(key, "");
            TrayModel.primary(entry, ipcScene.middleOf(""));
            return true;
        }
        function showTrayMenu(key: string, output: string): bool {
            if (root.sessionLocked || Popouts.modalActive)
                return false;
            const entry = TrayModel.lookup(key);
            if (!entry.menuPath || entry.menuPath === "/") {
                TrayModel.context(entry, ipcScene.middleOf(output));
                return true;
            }
            const panel = root.widgetPanels["tray"];
            return root.openDrawer("tray", panel.anchor, panel.component, {
                "railT": 0.5,
                "sourceWidget": null,
                "initialMenuKey": key,
                "openRevision": root._drawerRevision + 1
            }, null, ipcScene.outputFor("tray", output), {
                "interactive": true,
                "keyboard": panel.keyboard,
                "dismissOnOutsideClick": true
            });
        }
        function middleOf(output: string): point {
            const screen = output ? BarRegistry.screenNamed(output) : BarRegistry.screenOf(null);
            const area = screen ? screen.geometry : Qt.rect(0, 0, 0, 0);
            return Qt.point(area.x + area.width / 2, area.y + area.height / 2);
        }

        // Opens the drawer @p id. One that is open already stays as it is,
        // unless the call names another page or another output.
        function showPanel(id: string, page: string, output: string): bool {
            if (ipcScene.shows(id, page, output))
                return true;
            const screenName = ipcScene.outputFor(id, output);
            switch (id) {
            case "launcher":
                return root.toggleLauncher(null, screenName);
            case "power":
                return root.togglePowerMenu(null, screenName);
            case "controlcenter":
                return root.toggleControlCenter(null, page, screenName);
            case "status-icons":
                return statusSurfaces.show(page || "settings", null, screenName);
            case "whats-new":
                return root.openWhatsNew(null, screenName);
            default:
                return root.toggleWidgetPanel(id, null, screenName);
            }
        }
        function togglePanel(id: string, page: string, output: string): bool {
            if (!ipcScene.shows(id, page, output))
                return ipcScene.showPanel(id, page, output);
            root.closeDrawer();
            return true;
        }
        // An open drawer can take the focus from the window that tells the
        // focused output. So without a name, the drawer stays on its output.
        function outputFor(id: string, output: string): string {
            return output || (root.drawerId === id && ipcScene.drawerHasScreen() ? root.drawerScreen : "");
        }
        // The monitor of an open drawer can be gone.
        function drawerHasScreen(): bool {
            return root.drawerScreen === "" || BarRegistry.screenNamed(root.drawerScreen) !== null;
        }
        // Without a name, each output counts.
        function shows(id: string, page: string, output: string): bool {
            if (root.drawerId !== id || !ipcScene.drawerHasScreen() || (output !== "" && root.drawerScreen !== output))
                return false;
            return page === "" || page === ipcScene.openPageOf(id);
        }
        // An empty id is the drawer that the user opened.
        function hidePanel(id: string): bool {
            if (id === "notification") {
                // Before the end of the toast, or the next critical one shows.
                notificationSurfaces.handleAllCritical();
                // A hide also takes the toast that an OSD covers.
                transientDrawer.dropToast();
            }
            const isOpen = id === "" ? root.drawerId !== "" && !root._transientDrawerOpen : root.drawerId === id || (id === "notification" && root.drawerId === "toast");
            if (isOpen)
                root.closeDrawer();
            return true;
        }
        function openLauncher(query: string, filter: string, category: string, output: string): bool {
            return root.openLauncherWith({
                "initialQuery": query,
                "initialFilter": filter,
                "initialCategory": category || "recent"
            }, null, ipcScene.outputFor("launcher", output));
        }
        function openAppWindows(appId: string): bool {
            return root.openDrawer("appstrip-windows", "appstrip", appWindowsPanelComponent, {
                "appId": appId
            }, null, "", {
                "interactive": true,
                "keyboard": true,
                "dismissOnOutsideClick": true
            });
        }
        function showCheatsheet(output: string): bool {
            return cheatsheet.show(output);
        }
        function toggleCheatsheet(output: string): bool {
            return cheatsheet.toggle(output);
        }
        function hideCheatsheet(): bool {
            cheatsheet.hide();
            return true;
        }
        function showOverview(): bool {
            if (root.sessionLocked || Popouts.modalActive || !root.nativeOverviewAvailable)
                return false;
            root.closeDrawer();
            return CompositorLive.setOverview(true);
        }
        function toggleOverview(): bool {
            return root.toggleOverview();
        }
        function closeDrawer(): bool {
            root.closeDrawer();
            return true;
        }
        function lockSession(): bool {
            if (!sessionCoordinator.requestLock())
                return false;
            root.closeDrawer();
            return true;
        }
        function tellLockState(): void {
            ShellScene.setLockState(ipcScene, root._lockState, root._lockSupported);
        }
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
    readonly property bool _transientDrawerOpen: root._isTransient(root.drawerId)
    function _isTransient(id: string): bool {
        return id === "osd" || id === "toast" || id === "whats-new-toast";
    }
    readonly property var _whatsNew: typeof WhatsNew !== "undefined" ? WhatsNew : null
    property string _previousDrawerId: ""
    property bool _whatsNewToastChecked: false
    property bool _openingWhatsNew: false
    property int _drawerRevision: 0
    property Item _lastPanelSource: null
    // The quick settings that opened last. The ones of another output can
    // still close. Their page is the one on the screen, also after a click.
    property QuickSettingsSurface _quickSettings: null
    readonly property string _quickSettingsPage: root._quickSettings ? root._quickSettings.detailPanelId : ""

    onDrawerIdChanged: {
        const previous = root._previousDrawerId;
        root._previousDrawerId = root.drawerId;
        if (root.drawerId !== "notification")
            root._fullMessageId = 0;
        if (previous === "whats-new" && root.drawerId !== "whats-new" && root._whatsNew)
            root._whatsNew.reloadState();
        if (root.drawerId === "" && !root._whatsNewToastChecked)
            Qt.callLater(root._checkStartupWhatsNewToast);
    }

    function closeDrawer(): void {
        transientDrawer.stop();
        if (root.drawerId === "")
            return;
        root.drawerSpec = null;
        BarRegistry.setOpenPanel("", null);
    }

    readonly property int _lockState: sessionCoordinator.lock ? sessionCoordinator.lock.state : 0
    readonly property bool _lockSupported: sessionCoordinator.lock ? sessionCoordinator.lock.supported : false
    on_LockStateChanged: ipcScene.tellLockState()
    on_LockSupportedChanged: ipcScene.tellLockState()
    readonly property bool sessionLocked: root._lockState !== 0
    // A reload of the shell waits for this.
    readonly property bool lockInUse: sessionCoordinator.lockInUse

    // The functions that open or toggle a surface return false when they
    // refuse: a dialog is open, or the session is locked.
    function openDrawer(id: string, anchor: string, content: Component, props: var, source: Item, screenName: string, opts: var): bool {
        if (Popouts.modalActive || root.sessionLocked)
            return false;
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
        return true;
    }

    function toggleDrawer(id: string, anchor: string, content: Component, props: var, source: Item, screenName: string, opts: var): bool {
        const target = screenName ? BarRegistry.screenNamed(screenName) : BarRegistry.screenOf(source);
        const resolvedScreen = target ? target.name : (screenName || "");
        if (root.drawerId === id && (resolvedScreen === "" || root.drawerScreen === resolvedScreen)) {
            root.closeDrawer();
            return true;
        }
        return root.openDrawer(id, anchor, content, props, source, resolvedScreen, opts);
    }

    // Flash a transient chip-anchored panel (OSD or arrival toast). Never
    // interrupts a user-opened drawer, or the map or the More menu of a bar.
    function flashDrawer(id: string, anchor: string, content: Component, props: var, screenName: string, durationMs: int, opts: var): bool {
        return root._showTransient(root._transientSpec(id, anchor, content, props, screenName, opts), durationMs);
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
            "dismissOnOutsideClick": false,
            "transient": true
        };
    }

    // The drawer's toast of a notification.
    function _toastSpec(notification: var): var {
        return root._transientSpec("toast", "notification", toastDrawerComponent, {
            "notification": notification
        }, "", {
            "interactive": true
        });
    }

    // The toast's time for timeoutMs from the notification rules: 0 for no
    // limit, and -1 for the default 4 s.
    function _toastDuration(timeoutMs: int): int {
        return timeoutMs === 0 ? 0 : (timeoutMs > 0 ? timeoutMs : 4000);
    }

    function _showTransient(spec: var, durationMs: int): bool {
        if (Popouts.modalActive || root.sessionLocked)
            return false;
        if ((root.drawerId !== "" && !root._transientDrawerOpen) || root._anyBarBodyOpen())
            return false;
        root._drawerRevision += 1;
        const next = Object.assign({}, spec, {
            "revision": root._drawerRevision
        });
        transientDrawer.flash(next, durationMs, root.drawerSpec);
        root.drawerSpec = next;
        return true;
    }

    // An OSD that comes over a toast holds it, and the toast comes back
    // for the rest of its time after the OSD.
    TransientDrawer {
        id: transientDrawer

        onEnded: {
            if (root._transientDrawerOpen)
                root.closeDrawer();
        }
        onToastReturned: (spec, durationMs) => {
            if (root.drawerId !== "osd")
                return;
            if (spec && String(spec.id || "") === "whats-new-toast" && root._whatsNew && !root._whatsNew.hasUnseen) {
                root.closeDrawer();
                return;
            }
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
            else if (!root._whatsNewToastChecked)
                Qt.callLater(root._checkStartupWhatsNewToast);
        }
    }

    readonly property bool nativeOverviewAvailable: typeof CompositorLive !== "undefined" && CompositorLive !== null && CompositorLive.connected

    Connections {
        target: typeof CompositorLive !== "undefined" ? CompositorLive : null
        function onOverviewActiveChanged(): void {
            if (CompositorLive && CompositorLive.overviewActive) {
                root.closeDrawer();
            } else if (!root._whatsNewToastChecked) {
                Qt.callLater(root._checkStartupWhatsNewToast);
            }
        }
    }

    Connections {
        target: typeof IdleRegistry !== "undefined" ? IdleRegistry : null
        function onLockRequested(): void {
            root.closeDrawer();
            sessionCoordinator.requestLock();
        }
    }

    // ShellChrome resolves the decoration tree of the placement host for each surface path.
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
    Component.onCompleted: {
        ShellChrome.decorationComponent = chromeDecoration;
        Qt.callLater(root._checkStartupWhatsNewToast);
    }

    PerScreenPanels {
        id: wallpapers

        model: PhosphorShell.screens

        delegate: WallpaperSurface {
            id: wallpaper

            readonly property bool isPrimary: Boolean(modelData && modelData.isPrimary)

            fallbackWallpaper: Component {
                DefaultWallpaper {}
            }
            service: PhosphorShell.wallpaper
            content: Component {
                DesktopLayer {
                    id: desktopLayer

                    focus: true
                    screen: wallpaper.screen
                    isPrimary: wallpaper.isPrimary
                    isCovered: root.sessionLocked || (root.nativeOverviewAvailable && CompositorLive.overviewActive)
                    isNaming: root._desktopLayers.some(layer => layer.isRenaming)
                    onWallpaperRequested: {
                        root.closeDrawer();
                        PickerRegistry.page = "wallpaper";
                        PickerRegistry.selectedScreen = monitor;
                        PickerRegistry.show(monitor);
                    }
                    panels: root._barHosts.concat(root._dockHosts).filter(panel => panel.screen === wallpaper.screen)
                    Component.onCompleted: root._desktopLayers = root._desktopLayers.concat([desktopLayer])
                    Component.onDestruction: root._desktopLayers = root._desktopLayers.filter(layer => layer !== desktopLayer)
                }
            }
        }
    }

    // The desktop of each monitor, for the keyboard of its questions.
    property var _desktopLayers: []
    // The bars, for the surfaces of their transient panels.
    property var _barHosts: []
    // The docks, for the space that they take from the desktop icons.
    property var _dockHosts: []

    // The outputs where a fullscreen window covers the bar now. The overview
    // shows the bar over each window. Phosphor knows which windows are visible,
    // and with another compositor the window list gives the answer.
    readonly property var _fullscreenOutputs: {
        if (root.nativeOverviewAvailable && CompositorLive.overviewActive)
            return [];
        if (root.nativeOverviewAvailable && CompositorLive.fullscreenOutputsKnown)
            return CompositorLive.fullscreenOutputs;
        return Toplevels.fullscreenOutputs;
    }

    function _fullscreenOn(screen: var): bool {
        return screen ? root._fullscreenOutputs.indexOf(screen.name) >= 0 : false;
    }

    // Appearance covers the output, and the bar stays in view behind it.
    function _appearanceOn(screen: var): bool {
        return screen ? PickerRegistry.openScreen === screen.name : false;
    }

    PerScreenPanels {
        id: bars

        model: PhosphorShell.screens

        delegate: BarHost {
            id: bar

            readonly property bool _drawerHere: root.drawerSpec !== null && root.drawerId !== "" && (root.drawerScreen === "" || (bar.screen && root.drawerScreen === bar.screen.name))

            decoration: ShellChrome.decorationComponent
            drawerSpec: bar._drawerHere ? root.drawerSpec : null
            covered: root._fullscreenOn(bar.screen) || root._appearanceOn(bar.screen)
            onDrawerCloseRequested: root.closeDrawer()
            onOwnBodyOpenChanged: {
                if (!bar.ownBodyOpen && !root._whatsNewToastChecked)
                    Qt.callLater(root._checkStartupWhatsNewToast);
            }

            paneAnchor: "controlcenter"
            paneWidth: Tokens.pane_width
            paneDepth: Tokens.pane_depth
            paneOpen: bar.screen ? ControlCenterRegistry.openScreen === bar.screen.name : false

            overviewAvailable: root.nativeOverviewAvailable
            onOverviewRequested: root.toggleOverview()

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
                root._barHosts = root._barHosts.concat([bar]);
            }
            Component.onDestruction: root._barHosts = root._barHosts.filter(host => host !== bar)

            paneContent: Component {
                QuickSettingsSurface {
                    isOpen: bar.paneOpen
                    decoration: ShellChrome.decorationComponent
                    onCloseRequested: root.closeDrawer()
                }
            }
        }
    }

    // The OSD and the arrival toasts of each bar while a window covers it.
    PerScreenPanels {
        id: transientSurfaces

        model: PhosphorShell.screens

        delegate: TransientSurface {
            id: transientSurface

            bar: root._barHosts.find(host => host.screen === transientSurface.screen) ?? null

            // Appearance leaves the band in view, so the panel goes next to it.
            readonly property bool _bandInView: root._appearanceOn(transientSurface.screen) && !root._fullscreenOn(transientSurface.screen)
            edgeOffset: Appearance.barOffset + (transientSurface._bandInView ? Appearance.barHeight + Design.Metrics.surfaceGap : 0)

            readonly property var surfaceWindow: transientSurface.contentHost.Window.window
            readonly property rect blurRect: Appearance.settings.material !== "solid" ? transientSurface.glassRect : Qt.rect(0, 0, 0, 0)
            function applyBlur(): void {
                if (transientSurface.surfaceWindow)
                    ShellEffects.setBlurBehind(transientSurface.contentHost, transientSurface.blurRect, Qt.rect(0, 0, 0, 0), transientSurface.glassRadius);
            }
            onSurfaceWindowChanged: applyBlur()
            onBlurRectChanged: applyBlur()
            onGlassRadiusChanged: applyBlur()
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
                    id: dock

                    // A dock that hides only behind windows covers the free desktop.
                    readonly property bool takesDesktopSpace: Appearance.dockAutoHide === "dodge"

                    appsModel: AppRegistry
                    locked: root.sessionLocked
                    openLocation: location => AddressOpener.open(location)
                    Component.onCompleted: root._dockHosts = root._dockHosts.concat([dock])
                    Component.onDestruction: root._dockHosts = root._dockHosts.filter(host => host !== dock)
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
            return osdDrawerBridge.showPanel(String(kind), {
                "value": Number(value ?? 0),
                "active": active === true
            }, String(targetScreen || ""));
        }

        function showText(icon, text, targetScreen) {
            return osdDrawerBridge.showPanel("text", {
                "icon": String(icon ?? ""),
                "text": String(text ?? "")
            }, String(targetScreen || ""));
        }

        // The drawer uses one panel again for the next display, so each display
        // sets every property.
        function showPanel(kind: string, props: var, targetScreen: string): bool {
            return root.flashDrawer("osd", "controlcenter", osdDrawerComponent, Object.assign({
                "kind": kind,
                "value": 0,
                "active": false,
                "text": "",
                "subtext": "",
                "icon": "",
                "profile": ""
            }, props), targetScreen, 1500, {
                "interactive": false,
                "keyboard": false,
                "dismissOnOutsideClick": false
            });
        }
    }

    OsdTriggers {
        brightness: PowerPolicyRegistry.brightnessHost
        profile: QuickSettings.powerProfile
        profileName: profile === "balanced" ? i18n("Balanced") : profile === "power-saver" ? i18n("Power saver") : profile === "performance" ? i18n("Performance") : profile
        mpris: MprisRegistry
        osd: OsdRegistry
        onRequested: (kind, props) => osdDrawerBridge.showPanel(kind, props, "")
    }

    Component {
        id: toastDrawerComponent

        ToastDrawerCard {
            id: toastCard

            // A binding and not a value in the props, because the setting can
            // change while the toast is open.
            hidePreview: !Appearance.notificationPreviews
            // The controller knows this. No app can give it.
            fromSystem: toastCard.notification?.fromShell === true
            timeoutProgress: transientDrawer.progress
            paused: transientDrawer.paused
            onHoveredChanged: transientDrawer.setPointer(toastCard, hovered)
            Component.onDestruction: transientDrawer.setPointer(toastCard, false)
            // The popup takes no keys, so a screen reader finds it only when the popup tells its text.
            Component.onCompleted: toastCard.readAloud()
            onNotificationChanged: Qt.callLater(toastCard.readAloud)

            function readAloud(): void {
                const text = notificationSurfaces.takeReadAloud(toastCard.notification, toastCard.hidePreview);
                if (text !== "")
                    toastCard.Accessible.announce(text, toastCard.notification.urgency >= 2 ? Accessible.Assertive : Accessible.Polite);
            }
            // The window goes with the action, because the app that the action
            // opens takes the focus with a token of this window.
            onActionRequested: (id, key) => {
                NotificationRegistry.activate(id, key, toastCard.Window.window);
                toastCard.dismissRequested(id);
            }
            onOpenInboxRequested: root.toggleWidgetPanel("notification", null)
            onFullMessageRequested: id => root.openFullMessage(id)
            onDismissRequested: id => {
                notificationSurfaces.handleCritical(id);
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
        toastPaused: transientDrawer.pointed
        // It reads only drawerId. _transientDrawerOpen changes a moment after it, and a toast that opens would block
        // itself in that moment.
        popupBlocked: Popouts.modalActive || (root.drawerId !== "" && !root._isTransient(root.drawerId)) || root._barHosts.some(host => host.ownBodyOpen)
        osdOpen: root.drawerId === "osd"
        rules: NotificationRulesRegistry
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
            id: quickSettings
            // A drawer that opens again before it is closed keeps its item.
            onOpenRevisionChanged: root._quickSettings = quickSettings
            isOpen: root.drawerId === "controlcenter" && (root.drawerScreen === "" || root.drawerScreen === quickSettings.outputName)
            Component.onCompleted: root._quickSettings = quickSettings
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
            hostEnds: true
            onCloseRequested: root.closeDrawer()
            onEndRequested: id => sessionHoldMessage.ask(id, root.drawerScreen)
            onSleepRequested: id => SessionEndRegistry.sleep(id)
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
            root.toggleControlCenter(root._lastPanelSource, "", root.drawerScreen);
        }
    }

    Connections {
        target: PickerRegistry
        function onOpeningFailed(error: string): void {
            NotificationRegistry.send(qsTr("Could not open Appearance"), error);
        }
    }

    function toggleControlCenter(source: Item, initialPanel = "", screenName = ""): bool {
        root._lastPanelSource = source;
        const target = screenName ? BarRegistry.screenNamed(screenName) : ControlCenterRegistry.screenOf(source);
        const centre = BarRegistry.anchorCenterFor(source);
        const anchored = centre >= 0;
        const railT = anchored && target && target.geometry.width > 0 ? Math.max(0, Math.min(1, centre / target.geometry.width)) : 0.5;
        const props = {
            "railT": railT,
            "initialPanel": initialPanel,
            "openRevision": root._drawerRevision + 1
        };
        if (initialPanel !== "")
            return root.openDrawer("controlcenter", "controlcenter", paneComponent, props, source, target ? target.name : screenName, {
                "interactive": true,
                "keyboard": true,
                "dismissOnOutsideClick": true
            });
        else
            return root.toggleDrawer("controlcenter", "controlcenter", paneComponent, props, source, target ? target.name : screenName, {
                "interactive": true,
                "keyboard": true,
                "dismissOnOutsideClick": true
            });
    }

    // Power menu opens in the unified bar drawer anchored to the power chip.
    function togglePowerMenu(source: Item, screenName = ""): bool {
        return root.toggleDrawer("power", "power", powerMenuComponent, {
            "session": sessionCoordinator.session,
            // A key on the chip, a shortcut and a command light the first row. A pointer does not.
            "keyboard": !source || source["pointerPress"] !== true
        }, source, screenName, {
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
                "keyboard": true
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
            openLocation: location => AddressOpener.open(location)
            onBackRequested: ControlCenterRegistry.requestControlCenter("network")
            onCloseRequested: root.closeDrawer()
        }
    }

    Component {
        id: bluetoothPanelComponent

        BluetoothPanel {
            onAdapterRequested: (path, enable) => Airplane.noteAdapterRequest(path, enable)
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
            openId: root._fullMessageId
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

    // The notification center opens with the message of this ID open.
    property int _fullMessageId: 0

    function openFullMessage(id: int): void {
        root._fullMessageId = id;
        // The user reads all of a critical message there, so its popup does not come back.
        if (root.toggleWidgetPanel("notification", null))
            notificationSurfaces.handleCritical(id);
        else
            root._fullMessageId = 0;
    }

    function toggleWidgetPanel(id: string, source: Item, screenName = ""): bool {
        const panel = root.widgetPanels[id];
        if (!panel)
            return false;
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
                return true;
            }
        }
        const props = id === "tray" ? {
            "railT": railT,
            "sourceWidget": source,
            "initialMenuKey": directMenu,
            "openRevision": root._drawerRevision + 1
        } : {
            "railT": railT
        };
        const targetName = screen ? screen.name : screenName;
        let done = false;
        if (directMenu)
            done = root.openDrawer(id, panel.anchor, panel.component, props, source, targetName, {
                "interactive": true,
                "keyboard": panel.keyboard,
                "dismissOnOutsideClick": true
            });
        else
            done = root.toggleDrawer(id, panel.anchor, panel.component, props, source, targetName, {
                "interactive": true,
                "keyboard": panel.keyboard,
                "dismissOnOutsideClick": true
            });
        if (id === "tray" && source)
            source.requestedMenuKey = "";
        return done;
    }

    Connections {
        target: BarRegistry

        function onWidgetActivated(id: string, source: Item): void {
            if (id !== "placementmap" && root.nativeOverviewAvailable && CompositorLive.overviewActive)
                CompositorLive.setOverview(false);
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
                statusSurfaces.toggle(source.requestedStatusPage, source, "");
                source.requestedStatusPage = "";
                source.requestAnchor = null;
            } else if (id === "controlcenter")
                root.toggleControlCenter(source);
            else
                root.toggleWidgetPanel(id, source);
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
            hasDesktop: DesktopLauncherApps.hasDesktop
            desktopApps: DesktopLauncherApps.apps
            Component.onCompleted: reset()
            onActivated: root.closeDrawer()
            onDismissed: root.closeDrawer()
            onAddToDesktopRequested: appId => DesktopLauncherApps.add(appId)
            onRemoveFromDesktopRequested: appId => DesktopLauncherApps.remove(appId, Screen.name)
        }
    }

    // An action of the launcher. The launcher closes its drawer after it, so an
    // action that opens a drawer runs after that.
    function runLauncherAction(id: string): void {
        switch (id) {
        case "lock":
            sessionCoordinator.requestLock();
            break;
        case "quick-settings":
            root.toggleControlCenter(null);
            break;
        case "notifications":
            root.toggleWidgetPanel("notification", null);
            break;
        case "appearance":
            PickerRegistry.show("");
            break;
        case "shortcuts":
            cheatsheet.show();
            break;
        case "whats-new":
            root.openWhatsNew(null);
            break;
        case "power":
            root.togglePowerMenu(null);
            break;
        }
    }

    Connections {
        target: LauncherCatalog
        function onActionTriggered(id: string): void {
            Qt.callLater(root.runLauncherAction, id);
        }
    }

    LauncherStart {
        drawerSpec: root.drawerSpec
        catalog: LauncherCatalog
        onCloseRequested: root.closeDrawer()
    }

    function openLauncherWith(props: var, source = null, screenName = ""): bool {
        const merged = {
            "initialQuery": props && props.initialQuery !== undefined ? props.initialQuery : "",
            "initialFilter": props && props.initialFilter !== undefined ? props.initialFilter : "",
            "initialCategory": props && props.initialCategory !== undefined ? props.initialCategory : "recent",
            "openRevision": root._drawerRevision + 1
        };
        return root.openDrawer("launcher", "launcher", launcherComponent, merged, source, screenName, {
            "interactive": true,
            "keyboard": true,
            "dismissOnOutsideClick": true
        });
    }

    function toggleLauncher(source = null, screenName = ""): bool {
        const defaults = {
            "initialQuery": "",
            "initialFilter": "",
            "initialCategory": "recent",
            "openRevision": root._drawerRevision + 1
        };
        return root.toggleDrawer("launcher", "launcher", launcherComponent, defaults, source, screenName, {
            "interactive": true,
            "keyboard": true,
            "dismissOnOutsideClick": true
        });
    }

    // ─── Release Notes (What is new) ────────────────────────────────────
    Component {
        id: whatsNewPanelComponent

        WhatsNewPanel {
            id: whatsNewPanel

            failed: root._whatsNew ? root._whatsNew.failed : false
            onIssueActivated: number => {
                if (root._whatsNew)
                    root._whatsNew.openIssue(number);
            }
            onCloseRequested: root.closeDrawer()

            Component.onCompleted: {
                if (root._whatsNew)
                    whatsNewPanel.releases = root._whatsNew.releases;
            }

            Connections {
                target: root._whatsNew

                function onReleasesChanged(): void {
                    if (root.drawerId === "whats-new" && root._whatsNew)
                        whatsNewPanel.releases = root._whatsNew.releases;
                }
            }
        }
    }

    Component {
        id: whatsNewToastComponent

        Item {
            id: toastRoot

            property string version: ""

            implicitWidth: toastRow.implicitWidth + Design.Metrics.space8 * 2
            implicitHeight: toastRow.implicitHeight + Design.Metrics.space4 * 2

            HoverHandler {
                onHoveredChanged: transientDrawer.setPointer(toastRoot, hovered)
            }
            Component.onDestruction: transientDrawer.setPointer(toastRoot, false)

            Row {
                id: toastRow

                anchors.centerIn: parent
                spacing: Design.Metrics.space4

                Design.Toast {
                    objectName: "whatsNewStartupToast"
                    anchors.verticalCenter: parent.verticalCenter
                    shown: true
                    duration: 0
                    color: "transparent"
                    border.width: 0
                    text: toastRoot.version !== "" ? "Updated to " + toastRoot.version : "Updated"
                    actionText: "What is new"
                    onAction: root.openWhatsNew(null)
                }

                Design.IconButton {
                    objectName: "whatsNewToastDismiss"
                    anchors.verticalCenter: parent.verticalCenter
                    iconName: "close"
                    text: "Close"
                    onClicked: {
                        if (root.drawerId === "whats-new-toast")
                            root.closeDrawer();
                    }
                }
            }
        }
    }

    function _anyBarBodyOpen(): bool {
        return root._barHosts.some(barHost => barHost.ownBodyOpen);
    }

    function _checkStartupWhatsNewToast(): void {
        if (root._whatsNewToastChecked || !root._whatsNew)
            return;
        if (Popouts.modalActive || root.sessionLocked)
            return;
        if (root.drawerId !== "" || (root.nativeOverviewAvailable && CompositorLive.overviewActive) || root._anyBarBodyOpen())
            return;
        root._whatsNewToastChecked = true;
        const version = root._whatsNew.takeStartupToast();
        if (version === "")
            return;
        root.flashDrawer("whats-new-toast", "notification", whatsNewToastComponent, {
            "version": version
        }, "", 8000, {
            "interactive": true
        });
    }

    function openWhatsNew(source = null, screenName = ""): bool {
        if (Popouts.modalActive || root.sessionLocked)
            return false;
        if (root._whatsNew && root.drawerId !== "whats-new") {
            root._openingWhatsNew = true;
            try {
                root._whatsNew.prepareForOpen();
            } finally {
                root._openingWhatsNew = false;
            }
        }
        return root.openDrawer("whats-new", "notification", whatsNewPanelComponent, {}, source, screenName, {
            "interactive": true,
            "keyboard": true,
            "dismissOnOutsideClick": true
        });
    }

    Connections {
        target: root._whatsNew

        function onHasUnseenChanged(): void {
            if (!root._openingWhatsNew && root._whatsNew && !root._whatsNew.hasUnseen && root.drawerId === "whats-new-toast")
                root.closeDrawer();
        }
    }

    // ─── Modal Surfaces (Do Not Open From the Bar) ──────────────────────
    property string polkitHandle: ""
    property var polkitRequest: null

    property bool _cheatsheetOpen: false

    Connections {
        target: Popouts
        function onPopoutOpened(popoutId: string, handle: string): void {
            if (popoutId === "cheatsheet")
                root._cheatsheetOpen = true;
        }
        function onPopoutClosed(popoutId: string, handle: string): void {
            if (popoutId === "cheatsheet" && !Popouts.isOpen(popoutId))
                root._cheatsheetOpen = false;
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

    SessionHoldMessage {
        id: sessionHoldMessage
        sessionEnd: SessionEndRegistry
        popouts: Popouts
        screenNamed: name => BarRegistry.screenNamed(name)
        onOpening: root.closeDrawer()
        onFailed: (title, reason) => NotificationRegistry.tellRefusal(title, reason)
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
            } else if (!root._whatsNewToastChecked) {
                Qt.callLater(root._checkStartupWhatsNewToast);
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

    function toggleOverview(): bool {
        if (root.sessionLocked || !root.nativeOverviewAvailable)
            return false;
        if (CompositorLive.overviewActive)
            return CompositorLive.setOverview(false);
        if (Popouts.modalActive)
            return false;
        root.closeDrawer();
        return CompositorLive.toggleOverview();
    }

    CheatsheetSurface {
        id: cheatsheet

        locked: root.sessionLocked
    }

    FilePickerSurface {
        locked: root.sessionLocked
    }

    GlobalShortcutsSurface {
        locked: root.sessionLocked
    }

    SystemBellSurface {
        locked: root.sessionLocked
    }

    DesktopCards {
        locked: root.sessionLocked
        bars: root._barHosts
        layers: root._desktopLayers
    }
}
