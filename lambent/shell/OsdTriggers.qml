// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
// The small displays that follow a service and not a key binding: the keyboard
// light, the power profile and the start of a track. A binding calls the "osd"
// IPC target, which only takes a number.
import QtQml
import Phosphor.Service.Brightness
import Phosphor.Service.Mpris

QtObject {
    id: root

    // The sources. A test gives its own.
    property var keyboards: root._keyboards()
    property var players: root._players()
    property string profile: ""
    property string profileName: ""
    property string powerSource: ""

    // Show the display @p kind with @p props of OsdDrawerPanel.
    signal requested(string kind, var props)

    property BrightnessHost _brightness: BrightnessHost {}
    property MprisHost _mpris: MprisHost {}
    property string _shownProfile: ""

    function _keyboards(): var {
        const list = [];
        for (let i = 0; i < root._brightness.deviceCount; ++i) {
            const device = root._brightness.deviceAt(i);
            if (device && device.kind === BrightnessDevice.Keyboard)
                list.push(device);
        }
        return list;
    }

    function _players(): var {
        const list = [];
        for (let i = 0; i < root._mpris.playerCount; ++i)
            list.push(root._mpris.playerAt(i));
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
            "text": root.profileName,
            "subtext": root.powerSource
        });
    }

    property Instantiator _keyboardWatch: Instantiator {
        model: root.keyboards

        delegate: Connections {
            required property var modelData

            target: modelData

            function onBrightnessChanged(): void {
                root.requested("keyboard", {
                    "value": Math.round(100 * modelData.brightness / Math.max(1, modelData.maxBrightness))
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
            // A track that plays when the shell starts does not start now.
            property string shown

            onTrackChanged: settle.restart()
            onPlayingChanged: settle.restart()

            // A player sends the parts of a new track one after the other.
            property Timer _settle: Timer {
                id: settle

                interval: 250
                onTriggered: {
                    if (!watch.playing || !watch.modelData.trackTitle || watch.track === watch.shown)
                        return;
                    watch.shown = watch.track;
                    root.requested("track", {
                        "text": watch.modelData.trackTitle,
                        "subtext": watch.modelData.trackArtist
                    });
                }
            }
            Component.onCompleted: watch.shown = watch.playing ? watch.track : ""
        }
    }
}
