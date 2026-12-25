// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import Phosphor.Theme
import Phosphor.Bar
import Phosphor.ControlCenter
import Phosphor.Service.Mpris
import Phosphor.Service.UPower

ControlCenter {
    id: root
    property string initialPanel: ""
    // The drawer keeps this item when it opens again before it is closed. A new
    // number shows the first page again, also the one that the user has left.
    property int openRevision: 0
    onInitialPanelChanged: root._showInitialPanel()
    onOpenRevisionChanged: root._showInitialPanel()
    Component.onCompleted: root._showInitialPanel()
    function _showInitialPanel(): void {
        if (root.initialPanel)
            root.openPanel(root.initialPanel);
        else
            root.closeDetail();
    }
    readonly property string outputName: root.Window.window && root.Window.window.screen ? root.Window.window.screen.name : ""
    readonly property var wallpaper: AppearanceStore.values.wallpapers[outputName] || AppearanceStore.values.wallpapers[""] || ({})
    function openAppearance(page) {
        PickerRegistry.page = page;
        PickerRegistry.selectedScreen = outputName;
        ControlCenterRegistry.requestPanel("appearance");
    }
    provider: ControlCenterRegistry
    // Popout content is created in the engine root context, outside shell.qml.
    onPanelRequested: panelId => ControlCenterRegistry.requestPanel(panelId)
    tileIds: ControlCenterRegistry.tileIds
    detailPanels: ({
            "network": networkPanel,
            "bluetooth": bluetoothPanel,
            "audio": audioPanel,
            "microphone": microphonePanel,
            "nightlight": nightLightPanel,
            "power": powerPanel,
            "airplane": airplanePanel,
            "darkmode": darkModePanel,
            "wallpaper": wallpaperPanel,
            "battery": batteryPanel
        })
    Component {
        id: networkPanel
        NetworkPanel {}
    }
    Component {
        id: bluetoothPanel
        BluetoothPanel {}
    }
    Component {
        id: audioPanel
        AudioPanel {}
    }
    Component {
        id: microphonePanel
        AudioPanel {
            tab: "input"
        }
    }
    Component {
        id: nightLightPanel
        NightLightPanel {
            controller: QuickSettings
        }
    }
    Component {
        id: powerPanel
        PowerProfilesPanel {
            controller: QuickSettings
            serviceHost: power
        }
    }
    Component {
        id: airplanePanel
        AirplanePanel {
            controller: Airplane
        }
    }
    Component {
        id: darkModePanel
        DarkModePanel {
            controller: ColorMode
            onAppearanceRequested: page => root.openAppearance(page)
        }
    }
    Component {
        id: wallpaperPanel
        WallpaperPanel {
            screenName: root.outputName
            // The desktop knows which picture it shows.
            defaultImage: Qt.resolvedUrl(desktopWallpaper.source)
            onAppearanceRequested: page => root.openAppearance(page)
            readonly property DefaultWallpaper desktopWallpaper: DefaultWallpaper {
                visible: false
            }
        }
    }
    Component {
        id: batteryPanel
        BatteryPanel {
            controller: QuickSettings
            serviceHost: power
            deviceModel: powerDevices
        }
    }
    MprisHost {
        id: media
    }
    UPowerHost {
        id: power
    }
    UPowerDeviceModel {
        id: powerDevices
        host: power
    }
    mediaPlayer: media.playerCount > 0 ? media.playerAt(0) : null
    focusEnabled: NotificationRegistry.doNotDisturb
    focusAvailable: NotificationRegistry.serverActive
    nightLightEnabled: QuickSettings.nightLightEnabled
    nightLightAvailable: QuickSettings.nightLightAvailable
    nightLightSummary: !QuickSettings.nightLightAvailable ? i18n("Unavailable") : QuickSettings.nightLightPaused || QuickSettings.nightLightInhibited ? i18n("Paused") : !QuickSettings.nightLightEnabled ? i18n("Off") : QuickSettings.nightLightNeedsLocation ? i18n("Needs a location") : QuickSettings.nightLightRunning ? i18n("On") : i18n("Scheduled")
    darkModeEnabled: ColorMode.effectiveDark
    darkModeSummary: ColorMode.mode === "system" ? i18n("Follow system") : ColorMode.effectiveDark ? i18n("Dark") : i18n("Light")
    airplaneEnabled: Airplane.enabled
    airplaneSummary: !Airplane.available ? i18n("Unavailable") : Airplane.pending ? i18n("Updating") : Airplane.enabled ? i18n("On") : i18n("Off")
    wallpaperSummary: wallpaper.path ? wallpaper.path.split("/").pop() : i18n("Choose an image")
    airplaneAvailable: Airplane.available
    batteryAvailable: power.available && power.displayDevice !== null && power.displayDevice.isPresent
    powerAvailable: QuickSettings.powerAvailable
    readonly property int batteryMinutes: !batteryAvailable ? 0 : Math.round((batteryCharging ? power.displayDevice.timeToFull : power.displayDevice.timeToEmpty) / 60)
    batteryCharging: batteryAvailable && power.displayDevice.state === UPowerDevice.Charging
    batterySummary: batteryAvailable && Number.isFinite(power.displayDevice.percentage) ? i18n("%1%").arg(Math.round(Math.max(0, Math.min(100, power.displayDevice.percentage)))) : i18n("Battery")
    batteryTime: batteryMinutes <= 0 ? "" : batteryMinutes < 60 ? i18n("%1 min").arg(batteryMinutes) : i18n("%1 h %2 min").arg(Math.floor(batteryMinutes / 60)).arg(batteryMinutes % 60)
    powerProfile: QuickSettings.powerProfile
    onFocusToggled: NotificationRegistry.doNotDisturb = !NotificationRegistry.doNotDisturb
    onNightLightToggled: QuickSettings.toggleNightLight()
    onDarkModeToggled: ColorMode.setMode(ColorMode.effectiveDark ? "light" : "dark")
    onAirplaneToggled: {
        if (!Airplane.pending)
            Airplane.setEnabled(!Airplane.enabled);
    }
}
