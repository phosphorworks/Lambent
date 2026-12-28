// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QJsonArray>
#include <QJsonObject>

namespace PhosphorServiceMpris {
class MprisPlayer;
}

namespace PhosphorShellApp {

/// The target `media`: the players that apps offer over MPRIS. An empty ID is
/// the current player of the host, which the media panel shows.
class MediaIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit MediaIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] Q_INVOKABLE QJsonArray list() const;
    [[nodiscard]] Q_INVOKABLE QJsonObject status(const QString& player = QString());
    Q_INVOKABLE void play(const QString& player = QString());
    Q_INVOKABLE void pause(const QString& player = QString());
    Q_INVOKABLE void playPause(const QString& player = QString());
    Q_INVOKABLE void stop(const QString& player = QString());
    Q_INVOKABLE void next(const QString& player = QString());
    Q_INVOKABLE void previous(const QString& player = QString());
    Q_INVOKABLE void seek(double seconds, const QString& player = QString());
    Q_INVOKABLE void setPosition(double seconds, const QString& player = QString());
    Q_INVOKABLE void setShuffle(bool shuffle, const QString& player = QString());
    Q_INVOKABLE void setLoop(const QString& mode, const QString& player = QString());
    Q_INVOKABLE void setVolume(int percent, const QString& player = QString());

Q_SIGNALS:
    void changed(const QJsonObject& state);
    void playersChanged(const QJsonArray& state);

private:
    using Player = PhosphorServiceMpris::MprisPlayer;
    /// Null: the error is sent.
    Player* find(const QString& id);
    /// The player @p id when it can do the action. Null: the error is sent.
    Player* operate(const QString& id, bool (Player::*can)() const);
    void watch(Player* player);
    /// Sends one event for the changes that come together. @p always sends it
    /// also when its fields are the same, as for a new track.
    void scheduleEvent(bool always = false);

    QueryEvent* m_playersEvent = nullptr;
    QJsonObject m_sent;
    bool m_eventScheduled = false;
    bool m_always = false;
    /// A status left the track out, because the session was locked.
    bool m_leftOut = false;
};

} // namespace PhosphorShellApp
