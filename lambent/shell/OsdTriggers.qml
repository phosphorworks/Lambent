// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
// The small displays that follow a service and not a key binding: the keyboard
// light, the power profile and the start of a track. A binding calls the "osd"
// IPC target, which only takes a number.
import QtQml
import Phosphor.Service.Brightness

QtObject {
    id: root

    // The sources. A test gives its own.
    property var keyboards: root._keyboards()
    property var players: root._players()
    property string profile: ""
    property string profileName: ""

    // The BrightnessHost of the shell. A host of its own would scan the monitors.
    property var brightness: null

    // The MprisHost of the shell. Each host asks the players for their position.
    property var mpris: null

    // The OsdController of the shell. A command shows its own change of a light.
    property var osd: null

    // Show the display @p kind with @p props of OsdDrawerPanel.
    signal requested(string kind, var props)

    // The time in which the services report the state at the start.
    property int startTime: 3000
    // The last track of each player. The list of players makes new watchers.
    readonly property var _tracks: ({})
    property Timer _starting: Timer {
        interval: root.startTime
        running: true
    }
    property string _shownProfile: ""

    function _keyboards(): var {
        const list = [];
        for (let i = 0; i < (root.brightness?.deviceCount ?? 0); ++i) {
            const device = root.brightness.deviceAt(i);
            if (device && device.kind === BrightnessDevice.Keyboard)
                list.push(device);
        }
        return list;
    }

    function _players(): var {
        const list = [];
        for (let i = 0; i < (root.mpris?.playerCount ?? 0); ++i)
            list.push(root.mpris.playerAt(i));
        return list;
    }

    // The first profile is the state at the start, and not a change. The
    // service can restart: then the profile is empty for a moment.
    onProfileChanged: {
        if (root.profile === "" || root.profile === root._shownProfile)
            return;
        const changed = root._shownProfile !== "";
        root._shownProfile = root.profile;
        // The name of the profile and the profile change together.
        if (changed)
            Qt.callLater(root._showProfile);
    }

    function _showProfile(): void {
        root.requested("profile", {
            "profile": root.profile,
            "text": root.profileName
        });
    }

    property Instantiator _keyboardWatch: Instantiator {
        model: root.keyboards

        delegate: Connections {
            required property var modelData

            target: modelData

            function onBrightnessChanged(): void {
                const percent = Math.round(100 * modelData.brightness / Math.max(1, modelData.maxBrightness));
                if (!root.osd?.takeExpected("keyboard", percent))
                    root.requested("keyboard", {
                        "value": percent
                    });
            }
        }
    }

    property Instantiator _playerWatch: Instantiator {
        model: root.players

        delegate: QtObject {
            id: watch

            required property var modelData
            readonly property string track: modelData ? modelData.trackTitle + "\n" + modelData.trackArtist : ""
            readonly property bool playing: modelData ? modelData.isPlaying : false
            onTrackChanged: settle.restart()
            onPlayingChanged: settle.restart()

            // A player sends the parts of a new track one after the other.
            property Timer _settle: Timer {
                id: settle

                interval: 250
                onTriggered: {
                    const player = watch.modelData?.serviceName ?? "";
                    if (!watch.playing || !watch.modelData.trackTitle || watch.track === root._tracks[player])
                        return;
                    root._tracks[player] = watch.track;
                    // A track that plays when the shell starts does not start now.
                    if (root._starting.running)
                        return;
                    root.requested("track", {
                        "text": watch.modelData.trackTitle,
                        "subtext": watch.modelData.trackArtist
                    });
                }
            }
            Component.onCompleted: settle.restart()
        }
    }
}
