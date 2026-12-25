// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a surface reads from the current player. It is on no bus.
#pragma once

#include <QQmlComponent>
#include <QQmlEngine>
#include <QUrl>

#include <memory>

/// Null when the QML of the fake is wrong.
inline std::unique_ptr<QObject> makeFakeTrack(QQmlEngine& engine)
{
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQml
        QtObject {
            property string identity: "Sample Player"
            property string trackTitle: "Halcyon"
            property string trackArtist: "Orbital"
            property string trackArtUrl: ""
            property bool isPlaying: false
            property bool canControl: true
            property bool canPlay: true
            property bool canPause: true
            property bool canGoNext: true
            property bool canGoPrevious: true
        }
    )",
                      QUrl(QStringLiteral("qrc:/fake-track.qml")));
    return std::unique_ptr<QObject>(component.create());
}
