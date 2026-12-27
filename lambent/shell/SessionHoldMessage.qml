// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The message when an app or a program holds a logout, a restart or a shutdown of the power menu. SessionEnd tells when
// it shows and who the holders are. They can change while it shows.
import QtQml
import Phosphor.Popout
import Phosphor.Power
import Phosphor.Theme

QtObject {
    id: root

    property QtObject sessionEnd: null
    property QtObject popouts: null
    // Gives the screen with a name, or null.
    property var screenNamed: name => null

    // The message opens now, so the drawer must go.
    signal opening
    // The action did not start, and no message shows the reason.
    signal failed(title: string, reason: string)

    property string _handle: ""
    // The monitor of the power menu, which is gone when the message shows.
    property string _screenName: ""

    // For the power menu on @p screenName, with the ID of its row.
    function ask(action: string, screenName: string): void {
        root._screenName = screenName;
        root.sessionEnd.ask(action);
    }

    function _tellFailure(action: string, reason: string): void {
        const titles = {
            "logout": qsTr("Could not log out"),
            "reboot": qsTr("Could not restart"),
            "poweroff": qsTr("Could not shut down"),
            "suspend": qsTr("Could not sleep"),
            "hibernate": qsTr("Could not hibernate")
        };
        root.failed(titles[action], reason);
    }

    function _sync(): void {
        if (!root.sessionEnd.asking) {
            const handle = root._handle;
            root._handle = "";
            if (handle !== "")
                root.popouts.close(handle);
            return;
        }
        if (root._handle !== "")
            return;
        root.opening();
        root._handle = root.popouts.open({
            "popoutId": "session-hold",
            "content": root._content,
            "targetScreen": root._screenName !== "" ? root.screenNamed(root._screenName) : null,
            "anchor": PhosphorPopout.Anchor.ScreenCenter,
            "exclusive": PhosphorPopout.ExclusiveMode.Modal,
            "keyboardFocus": true,
            "exclusiveKeyboard": true,
            "dismissOnFocusLoss": false,
            "props": {
                "sessionEnd": root.sessionEnd
            }
        });
        // Without the message, the apps would wait for an answer that cannot come.
        if (root._handle === "") {
            const action = root.sessionEnd.action;
            root.sessionEnd.cancel();
            root._tellFailure(action, qsTr("A program is blocking it."));
        }
    }

    property Component _content: Component {
        // The host creates it in a context of its own, so `root` does not exist here.
        SessionHoldSurface {
            id: surface

            property QtObject sessionEnd: null
            property var _popoutHost: null

            action: surface.sessionEnd?.action ?? ""
            holders: surface.sessionEnd?.holders ?? []
            textScale: Appearance.textScale
            onAccepted: surface.sessionEnd.goOn()
            onRejected: surface.sessionEnd.cancel()
        }
    }

    property Connections _endConnections: Connections {
        target: root.sessionEnd
        function onMessageChanged(): void {
            root._sync();
        }
        function onFailed(action: string, reason: string): void {
            root._tellFailure(action, reason);
        }
    }

    property Connections _popoutConnections: Connections {
        target: root.popouts
        // The host can close the message too, such as for a modal surface of another part. That is a "Cancel". A
        // message that closed before can tell it late, so only the last one counts.
        function onPopoutClosed(popoutId: string, handle: string): void {
            if (handle !== root._handle || handle === "")
                return;
            root._handle = "";
            root.sessionEnd.cancel();
        }
    }
}
