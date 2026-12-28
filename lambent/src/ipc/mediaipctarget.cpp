// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/MediaIpcTarget.h"

#include "ipc/ShellScene.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorServiceMpris/MprisHost.h>
#include <PhosphorServiceMpris/MprisPlayer.h>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcResultField;
using PhosphorServiceMpris::MprisHost;
using PhosphorServiceMpris::MprisPlayer;

namespace {

// A week. It keeps a number out of the range of the microseconds of MPRIS.
constexpr int kLongestTrackSeconds = 604800;

QString playerId(const MprisPlayer* player)
{
    return player->serviceName().sliced(
        qMin(qsizetype(QLatin1StringView("org.mpris.MediaPlayer2.").size()), player->serviceName().size()));
}

QString playerState(const MprisPlayer* player)
{
    switch (player->playbackState()) {
    case MprisPlayer::Playing:
        return QStringLiteral("playing");
    case MprisPlayer::Paused:
        return QStringLiteral("paused");
    case MprisPlayer::Stopped:
        break;
    }
    return QStringLiteral("stopped");
}

QString loopName(MprisPlayer::LoopState state)
{
    switch (state) {
    case MprisPlayer::LoopTrack:
        return QStringLiteral("track");
    case MprisPlayer::LoopPlaylist:
        return QStringLiteral("playlist");
    case MprisPlayer::LoopNone:
        break;
    }
    return QStringLiteral("none");
}

/// The fields of the event. The title of a track is private, so it is not here.
QJsonObject playerSummary(const MprisPlayer* player)
{
    return {{QStringLiteral("player"), player ? playerId(player) : QString()},
            {QStringLiteral("state"), player ? playerState(player) : QStringLiteral("stopped")},
            {QStringLiteral("shuffle"), player && player->shuffle()},
            {QStringLiteral("loop"), loopName(player ? player->loopState() : MprisPlayer::LoopNone)},
            {QStringLiteral("volume"), player ? qRound(player->volume() * 100) : 0},
            {QStringLiteral("canSeek"), player && player->canSeek()},
            {QStringLiteral("canGoNext"), player && player->canGoNext()},
            {QStringLiteral("canGoPrevious"), player && player->canGoPrevious()}};
}

IpcArgumentInfo playerArgument()
{
    return {.name = QStringLiteral("player"),
            .description =
                QStringLiteral("The ID of a player. An empty text is the player that the media panel shows."),
            .defaultValue = QString()};
}

IpcErrorInfo noPlayerError()
{
    return {.code = QString::fromLatin1(ShellErrorCode::NoPlayer),
            .description = QStringLiteral("No player has the ID, or there is none.")};
}

IpcFunctionInfo playerAction(const QString& name, const QString& description,
                             const QList<IpcArgumentInfo>& arguments = {})
{
    return {.name = name,
            .lockClass = IpcLockClass::Allowed,
            .description = description,
            .arguments = arguments + QList<IpcArgumentInfo>{playerArgument()},
            .errors = {noPlayerError(),
                       {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                        .description = QStringLiteral("The player cannot do this now.")}}};
}

QList<IpcFunctionInfo> mediaFunctions()
{
    const QString text = QStringLiteral("string");
    const QString number = QStringLiteral("number");
    const QString truth = QStringLiteral("boolean");
    const QString seconds = QStringLiteral("s");
    return {
        {.name = QStringLiteral("list"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("Every player."),
         .result = {.fields = {{.name = QStringLiteral("player"), .type = text},
                               {.name = QStringLiteral("name"), .type = text},
                               {.name = QStringLiteral("state"),
                                .description = QStringLiteral("playing, paused or stopped."),
                                .type = text}}}},
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Reduced,
         .description = QStringLiteral("The state of a player and its track."),
         .arguments = {playerArgument()},
         .result = {.fields = {{.name = QStringLiteral("player"), .type = text},
                               {.name = QStringLiteral("state"),
                                .description = QStringLiteral("playing, paused or stopped."),
                                .type = text},
                               {.name = QStringLiteral("position"), .type = number, .unit = seconds},
                               {.name = QStringLiteral("length"),
                                .description = QStringLiteral("0: the player does not tell it."),
                                .type = number,
                                .unit = seconds},
                               {.name = QStringLiteral("shuffle"), .type = truth},
                               {.name = QStringLiteral("loop"),
                                .description = QStringLiteral("none, track or playlist."),
                                .type = text},
                               {.name = QStringLiteral("volume"),
                                .type = QStringLiteral("integer"),
                                .unit = QStringLiteral("%")},
                               {.name = QStringLiteral("canSeek"), .type = truth},
                               {.name = QStringLiteral("canGoNext"), .type = truth},
                               {.name = QStringLiteral("canGoPrevious"), .type = truth},
                               {.name = QStringLiteral("title"), .type = text, .isPrivate = true},
                               {.name = QStringLiteral("artist"), .type = text, .isPrivate = true},
                               {.name = QStringLiteral("album"), .type = text, .isPrivate = true},
                               {.name = QStringLiteral("artUrl"),
                                .description = QStringLiteral("The address of the picture."),
                                .type = text,
                                .isPrivate = true}}},
         .errors = {noPlayerError()}},
        playerAction(QStringLiteral("play"), QStringLiteral("Starts the player.")),
        playerAction(QStringLiteral("pause"), QStringLiteral("Pauses the player.")),
        playerAction(QStringLiteral("playPause"), QStringLiteral("Pauses the player, or starts it again.")),
        playerAction(QStringLiteral("stop"), QStringLiteral("Stops the player.")),
        playerAction(QStringLiteral("next"), QStringLiteral("Goes to the next track.")),
        playerAction(QStringLiteral("previous"), QStringLiteral("Goes to the previous track.")),
        playerAction(QStringLiteral("seek"), QStringLiteral("Moves in the track."),
                     {{.name = QStringLiteral("seconds"),
                       .description = QStringLiteral("The step. A negative number goes back."),
                       .minimum = -kLongestTrackSeconds,
                       .maximum = kLongestTrackSeconds,
                       .unit = seconds}}),
        playerAction(QStringLiteral("setPosition"), QStringLiteral("Goes to a position in the track."),
                     {{.name = QStringLiteral("seconds"),
                       .description = QStringLiteral("The time from the start, up to the length of the track."),
                       .minimum = 0,
                       .maximum = kLongestTrackSeconds,
                       .unit = seconds}}),
        playerAction(QStringLiteral("setShuffle"), QStringLiteral("Turns the random order on or off."),
                     {{.name = QStringLiteral("shuffle"), .description = QStringLiteral("True turns it on.")}}),
        playerAction(
            QStringLiteral("setLoop"), QStringLiteral("Sets what the player repeats."),
            {{.name = QStringLiteral("mode"),
              .description = QStringLiteral("What it repeats."),
              .allowedValues = {QStringLiteral("none"), QStringLiteral("track"), QStringLiteral("playlist")}}}),
        playerAction(QStringLiteral("setVolume"), QStringLiteral("Sets the volume of the player."),
                     {{.name = QStringLiteral("percent"),
                       .description = QStringLiteral("The volume."),
                       .minimum = 0,
                       .maximum = 100,
                       .unit = QStringLiteral("%")}}),
    };
}

} // namespace

MediaIpcTarget::MediaIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("media"), mediaFunctions(),
          {{.name = QStringLiteral("changed"),
            .description = QStringLiteral(
                "The player that an empty ID means is another one, or has another state or track. The event does not "
                "tell the track, and the position alone brings no event. It also comes after an unlock, when status "
                "left the track out."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("player, state, shuffle, loop, volume, canSeek, canGoNext and "
                                                         "canGoPrevious. player is empty when "
                                                         "there is none.")}},
            .query = QStringLiteral("status")},
           {.name = QStringLiteral("playersChanged"),
            .description = QStringLiteral("A player comes, goes, or has another name or state."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("The players, as list gives them.")}},
            .query = QStringLiteral("list")}})
{
    m_playersEvent = makeEvent(
        &MediaIpcTarget::playersChanged,
        [this] {
            return QJsonValue(list());
        },
        std::function([this] {
            return list();
        }));
    connect(context.media, &MprisHost::playerRemoved, m_playersEvent, &QueryEvent::schedule);
    connect(context.media, &MprisHost::playerAdded, this, &MediaIpcTarget::watch);
    connect(context.media, &MprisHost::currentPlayerChanged, this, [this] {
        scheduleEvent();
    });
    // Who asked while the session was locked asks again after this event.
    connect(context.scene, &ShellScene::lockedChanged, this, [this] {
        if (!this->context().scene->isLocked() && std::exchange(m_leftOut, false)) {
            scheduleEvent(true);
        }
    });
    const auto players = context.media->players();
    for (MprisPlayer* player : players) {
        watch(player);
    }
    m_sent = playerSummary(context.media->currentPlayer());
}

MprisPlayer* MediaIpcTarget::find(const QString& id)
{
    if (id.isEmpty()) {
        MprisPlayer* player = context().media->currentPlayer();
        if (!player) {
            fail(ShellErrorCode::NoPlayer, QStringLiteral("There is no player."));
        }
        return player;
    }
    const auto players = context().media->players();
    const auto found = std::ranges::find(players, id, playerId);
    if (found != players.cend()) {
        return *found;
    }
    fail(ShellErrorCode::NoPlayer, QStringLiteral("No player has the ID \"%1\".").arg(id),
         {{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), QStringLiteral("player")}});
    return nullptr;
}

MprisPlayer* MediaIpcTarget::operate(const QString& id, bool (MprisPlayer::*can)() const)
{
    MprisPlayer* player = find(id);
    if (!player) {
        return nullptr;
    }
    if (!player->canControl() || !(player->*can)()) {
        fail(PhosphorIpc::ErrorCode::NotSupported, QStringLiteral("The player cannot do this now."));
        return nullptr;
    }
    return player;
}

QJsonArray MediaIpcTarget::list() const
{
    QJsonArray result;
    const auto players = context().media->players();
    for (const MprisPlayer* player : players) {
        result.append(QJsonObject{{QStringLiteral("player"), playerId(player)},
                                  {QStringLiteral("name"), player->identity()},
                                  {QStringLiteral("state"), playerState(player)}});
    }
    return result;
}

QJsonObject MediaIpcTarget::status(const QString& player)
{
    const MprisPlayer* target = find(player);
    if (!target) {
        return {};
    }
    QJsonObject result = playerSummary(target);
    result.insert(QStringLiteral("position"), target->position());
    result.insert(QStringLiteral("length"), target->length());
    if (isReduced()) {
        m_leftOut = true;
    } else {
        result.insert(QStringLiteral("title"), target->trackTitle());
        result.insert(QStringLiteral("artist"), target->trackArtist());
        result.insert(QStringLiteral("album"), target->trackAlbum());
        result.insert(QStringLiteral("artUrl"), target->trackArtUrl());
    }
    return result;
}

void MediaIpcTarget::play(const QString& player)
{
    if (MprisPlayer* target = operate(player, &MprisPlayer::canPlay)) {
        target->play();
    }
}

void MediaIpcTarget::pause(const QString& player)
{
    if (MprisPlayer* target = operate(player, &MprisPlayer::canPause)) {
        target->pause();
    }
}

void MediaIpcTarget::stop(const QString& player)
{
    if (MprisPlayer* target = operate(player, &MprisPlayer::canControl)) {
        target->stop();
    }
}

void MediaIpcTarget::next(const QString& player)
{
    if (MprisPlayer* target = operate(player, &MprisPlayer::canGoNext)) {
        target->next();
    }
}

void MediaIpcTarget::previous(const QString& player)
{
    if (MprisPlayer* target = operate(player, &MprisPlayer::canGoPrevious)) {
        target->previous();
    }
}

void MediaIpcTarget::playPause(const QString& player)
{
    const MprisPlayer* target = find(player);
    if (!target) {
        return;
    }
    if (MprisPlayer* ready =
            operate(playerId(target), target->isPlaying() ? &MprisPlayer::canPause : &MprisPlayer::canPlay)) {
        ready->togglePlaying();
    }
}

void MediaIpcTarget::seek(double seconds, const QString& player)
{
    if (!acceptArgument(QLatin1StringView("seek"), QLatin1StringView("seconds"), seconds)) {
        return;
    }
    if (MprisPlayer* target = operate(player, &MprisPlayer::canSeek)) {
        target->seek(seconds);
    }
}

void MediaIpcTarget::setPosition(double seconds, const QString& player)
{
    if (!acceptArgument(QLatin1StringView("setPosition"), QLatin1StringView("seconds"), seconds)) {
        return;
    }
    MprisPlayer* target = operate(player, &MprisPlayer::canSetPosition);
    if (!target) {
        return;
    }
    // A player ignores a position after the end, and tells nothing.
    if (target->length() > 0 && seconds > target->length()) {
        refuseArgument(QStringLiteral("seconds"),
                       QStringLiteral("The track has only %1 seconds.").arg(target->length()));
        return;
    }
    target->setPosition(seconds);
}

void MediaIpcTarget::setShuffle(bool shuffle, const QString& player)
{
    if (MprisPlayer* target = operate(player, &MprisPlayer::hasShuffle)) {
        target->setShuffle(shuffle);
    }
}

void MediaIpcTarget::setLoop(const QString& mode, const QString& player)
{
    if (!acceptArgument(QLatin1StringView("setLoop"), QLatin1StringView("mode"), mode)) {
        return;
    }
    if (MprisPlayer* target = operate(player, &MprisPlayer::hasLoopState)) {
        target->setLoopState(mode == QLatin1StringView("track")          ? MprisPlayer::LoopTrack
                                 : mode == QLatin1StringView("playlist") ? MprisPlayer::LoopPlaylist
                                                                         : MprisPlayer::LoopNone);
    }
}

void MediaIpcTarget::setVolume(int percent, const QString& player)
{
    if (!acceptArgument(QLatin1StringView("setVolume"), QLatin1StringView("percent"), percent)) {
        return;
    }
    if (MprisPlayer* target = operate(player, &MprisPlayer::hasVolume)) {
        target->setVolume(percent / 100.0);
    }
}

void MediaIpcTarget::watch(MprisPlayer* player)
{
    for (const auto signal : {&MprisPlayer::identityChanged, &MprisPlayer::playbackStateChanged}) {
        connect(player, signal, m_playersEvent, &QueryEvent::schedule);
    }
    m_playersEvent->schedule();
    connect(player, &MprisPlayer::playbackStateChanged, this, [this] {
        scheduleEvent();
    });
    connect(player, &MprisPlayer::metadataChanged, this, [this, player] {
        scheduleEvent(player == context().media->currentPlayer());
    });
    // The position changes all the time, so it sends no event.
    for (const auto signal :
         {&MprisPlayer::volumeChanged, &MprisPlayer::loopStateChanged, &MprisPlayer::shuffleChanged,
          &MprisPlayer::canSeekChanged, &MprisPlayer::canGoNextChanged, &MprisPlayer::canGoPreviousChanged}) {
        connect(player, signal, this, [this] {
            scheduleEvent();
        });
    }
}

void MediaIpcTarget::scheduleEvent(bool always)
{
    m_always = m_always || always;
    if (std::exchange(m_eventScheduled, true)) {
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_eventScheduled = false;
            const QJsonObject state = playerSummary(context().media->currentPlayer());
            if (!std::exchange(m_always, false) && state == m_sent) {
                return;
            }
            m_sent = state;
            Q_EMIT changed(state);
            if (router()) {
                router()->broadcastEvent(name(), QStringLiteral("changed"), {state});
            }
        },
        Qt::QueuedConnection);
}

} // namespace PhosphorShellApp
