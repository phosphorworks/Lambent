// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Window
import Phosphor.Design as Design
import Phosphor.Desktop
import Phosphor.Service.Files
import Phosphor.Shell
import Phosphor.Theme

// The cards of the desktop above the windows: the file tasks at the place of the notifications of the primary monitor,
// and the questions, in the middle of the monitor on which the user started the action. One question shows at a time. A
// dialog comes before the question about a name that is taken, because the user can type in it just then. The
// properties ask nothing, so they come last.
Item {
    id: root

    property bool locked: false
    // The bars, whose drawers and notifications stay free.
    property var bars: []
    // The DesktopLayer of each monitor.
    property var layers: []
    property var surfaceEffects: ShellEffects

    function _hasMonitor(name: string): bool {
        return panels.count > 0 && Array.from(Application.screens).some(screen => screen.name === name);
    }

    // The question came while the user worked on the desktop, so it gets the keyboard at once. In another window, the
    // user can type, and the question gets the keyboard with a click.
    property bool _takesKeyboard: false
    // The next question of the same action mostly comes a moment after an answer. Until then, the surface of this
    // monitor stays. Else the window below would get the keyboard, and then the Return for that question. The wait has a
    // limit, because a large file can come first, and a surface that shows nothing must not hold the keyboard.
    property string _waitsOn: ""
    property bool _hadQuestion: false

    readonly property bool _asksName: DesktopFileTasks.conflict !== null
    readonly property bool _hasDialog: DesktopDialogs.number !== 0 && !(_asksName && DesktopDialogs.kind === "Properties")

    function _followQuestion(): void {
        const asks = DesktopFileTasks.conflict !== null || DesktopDialogs.number !== 0;
        if (asks && layers.some(layer => layer.hasKeyboard)) {
            // Also when an older question waits with no keyboard: the user started this one on the desktop.
            _takesKeyboard = true;
        } else if (_waitsOn === "" && asks !== _hadQuestion) {
            if (!asks && _takesKeyboard)
                answered.restart();
            _takesKeyboard = asks && answered.running;
        }
        _hadQuestion = asks;
        if (asks) {
            next.stop();
            _waitsOn = "";
        }
    }

    function _answer(monitor: string, number: real, choice: int, forAll: bool): void {
        if (!forAll && DesktopFileTasks.conflict?.others > 0) {
            _waitsOn = monitor;
            next.restart();
        }
        DesktopFileTasks.answer(number, choice, forAll);
    }

    Component.onCompleted: _followQuestion()

    Connections {
        target: DesktopFileTasks

        function onConflictChanged(): void {
            root._followQuestion();
        }
    }
    Connections {
        target: DesktopDialogs

        function onNumberChanged(): void {
            root._followQuestion();
        }
    }

    Timer {
        id: next

        interval: 1000
        onTriggered: {
            root._waitsOn = "";
            root._takesKeyboard = false;
        }
    }

    // An answer can give another question after a look at the disk. The window below has the keyboard by then, and the
    // desktop does not get it back.
    Timer {
        id: answered

        interval: 1000
    }

    PerScreenPanels {
        id: panels

        model: PhosphorShell.screens

        delegate: PanelWindow {
            id: surface

            objectName: "desktopCards"

            readonly property string monitor: screen ? screen.name : ""
            readonly property bool isPrimary: Boolean(modelData && modelData.isPrimary)
            readonly property bool showsTasks: !root.locked && isPrimary && DesktopFileTasks.tasks.length > 0
            readonly property bool asks: _holdsQuestion && (root._hasDialog || root._asksName)
            // One binding reads all of it, so the surface does not go for a moment between two questions.
            readonly property bool _holdsQuestion: {
                if (root.locked)
                    return false;
                if (!root._hasDialog && !root._asksName)
                    return root._waitsOn === monitor && monitor !== "";
                const wanted = root._hasDialog ? DesktopDialogs.monitor : DesktopFileTasks.conflictMonitor;
                return root._hasMonitor(wanted) ? wanted === monitor : isPrimary;
            }

            readonly property var _bar: root.bars.find(bar => bar.screen === screen) ?? null
            readonly property real _barSpace: _bar ? _bar.thickness : 0
            readonly property rect _tasksRect: showsTasks ? Qt.rect(tasks.x, tasks.y, tasks.width, tasks.height) : Qt.rect(0, 0, 0, 0)
            readonly property Item _question: root._hasDialog ? dialog : question
            readonly property rect _questionRect: asks ? Qt.rect(_question.x, _question.y, _question.width, _question.height) : Qt.rect(0, 0, 0, 0)
            readonly property bool _isBlurred: mapped && Appearance.settings.material !== "solid"

            // The card stays beside an open drawer, which can be a notification.
            function _tasksX(): real {
                const right = width - tasks.width - Design.Metrics.space16;
                const drawer = _bar ? _bar.drawerRect : Qt.rect(0, 0, 0, 0);
                const isBelow = drawer.width > 0 && drawer.x < right + tasks.width && right < drawer.x + drawer.width;
                return isBelow ? Math.max(Design.Metrics.space16, drawer.x - tasks.width - Design.Metrics.space16) : right;
            }

            function _applyBlur(): void {
                if (!root.surfaceEffects || !Window.window)
                    return;
                const none = Qt.rect(0, 0, 0, 0);
                root.surfaceEffects.setBlurBehind(surface, _isBlurred ? _tasksRect : none, _isBlurred ? _questionRect : none, Design.Metrics.radiusSurface);
            }

            function _focusQuestion(): void {
                if (!asks)
                    return;
                if (root._hasDialog)
                    dialog.focusCard();
                else
                    question.forceActiveFocus();
            }

            // A full-screen surface holds its buffers for as long as it is mapped.
            mapped: showsTasks || _holdsQuestion
            edge: PanelWindow.Top
            alignment: PanelWindow.Fill
            thickness: modelData.height
            panelLayer: PanelWindow.LayerOverlay
            exclusiveZoneEnabled: false
            keyboardFocus: !_holdsQuestion ? PanelWindow.None : root._takesKeyboard ? PanelWindow.Exclusive : PanelWindow.OnDemand
            inputRegion: [_tasksRect, _questionRect].filter(area => area.width > 0)

            on_TasksRectChanged: Qt.callLater(_applyBlur)
            on_QuestionRectChanged: Qt.callLater(_applyBlur)
            on_IsBlurredChanged: Qt.callLater(_applyBlur)
            onAsksChanged: Qt.callLater(_focusQuestion)
            on_QuestionChanged: Qt.callLater(_focusQuestion)
            Window.onWindowChanged: {
                Qt.callLater(_applyBlur);
                Qt.callLater(_focusQuestion);
            }

            FileTasks {
                id: tasks

                objectName: "fileTasks"
                x: surface._tasksX()
                y: Appearance.bottom ? surface.height - surface._barSpace - height - Design.Metrics.space16 : surface._barSpace + Design.Metrics.space16
                tasks: surface.showsTasks ? DesktopFileTasks.tasks : []
                onStopped: id => DesktopFileTasks.stop(id)
                onRetried: (id, fileNames) => DesktopFileTasks.retry(id, fileNames)
                onDismissed: id => DesktopFileTasks.dismiss(id)
            }

            DesktopDialogCard {
                id: dialog

                objectName: "desktopDialog"
                x: Math.round((surface.width - width) / 2)
                y: Math.round((surface.height - height) / 2)
                holds: surface.asks && root._hasDialog
                maximumHeight: surface.height - 2 * Design.Metrics.space32
                onCardChanged: Qt.callLater(surface._focusQuestion)
            }

            NameConflictDialog {
                id: question

                objectName: "nameConflict"
                x: Math.round((surface.width - width) / 2)
                y: Math.round((surface.height - height) / 2)
                visible: surface.asks && !root._hasDialog
                conflict: visible ? DesktopFileTasks.conflict : null
                canReplace: conflict?.canReplace ?? false
                onSkipRequested: (number, forAll) => root._answer(surface.monitor, number, Files.Skip, forAll)
                onKeepBothRequested: (number, forAll) => root._answer(surface.monitor, number, Files.KeepBoth, forAll)
                onReplaceRequested: (number, forAll) => root._answer(surface.monitor, number, Files.Replace, forAll)
            }
        }
    }
}
