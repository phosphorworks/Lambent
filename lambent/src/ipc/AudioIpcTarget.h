// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AudioControl.h"
#include "ipc/ShellIpcTarget.h"

#include <QJsonArray>
#include <QJsonObject>

#include <functional>

namespace PhosphorShellApp {

/// The target `audio`: the volume, the microphone and the sound of each app.
class AudioIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit AudioIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] Q_INVOKABLE QJsonObject status() const;
    [[nodiscard]] Q_INVOKABLE QJsonArray outputs();
    [[nodiscard]] Q_INVOKABLE QJsonArray inputs();
    [[nodiscard]] Q_INVOKABLE QJsonArray streams();

    Q_INVOKABLE QJsonObject setVolume(int percent, bool showOsd = true);
    Q_INVOKABLE QJsonObject changeVolume(int delta, bool showOsd = true);
    Q_INVOKABLE QJsonObject setMuted(bool muted, bool showOsd = true);
    Q_INVOKABLE QJsonObject toggleMuted(bool showOsd = true);
    Q_INVOKABLE QJsonObject setInputVolume(int percent, bool showOsd = true);
    Q_INVOKABLE QJsonObject changeInputVolume(int delta, bool showOsd = true);
    Q_INVOKABLE QJsonObject setInputMuted(bool muted, bool showOsd = true);
    Q_INVOKABLE QJsonObject toggleInputMuted(bool showOsd = true);
    Q_INVOKABLE QJsonObject setOutput(const QString& id);
    Q_INVOKABLE QJsonObject setInput(const QString& id);

    Q_INVOKABLE QJsonObject setStreamVolume(const QString& streamId, int percent);
    Q_INVOKABLE QJsonObject setStreamMuted(const QString& streamId, bool muted);
    Q_INVOKABLE QJsonObject setStreamOutput(const QString& streamId, const QString& outputId = QString());

Q_SIGNALS:
    void changed(const QJsonObject& state);
    void outputsChanged(const QJsonArray& state);
    void inputsChanged(const QJsonArray& state);
    void streamsChanged(const QJsonArray& state);

private:
    using Kind = AudioControl::Kind;
    enum class Part {
        Level,
        Muted,
    };
    /// Changes @p part of the default device of @p kind, and gives its new state.
    QJsonObject changeDefault(Kind kind, Part part, bool showOsd,
                              const std::function<void(const AudioDevice&)>& change);
    QJsonObject changeLevel(Kind kind, int delta, bool showOsd);
    QJsonObject chooseDefault(Kind kind, const QString& id);
    /// Changes one stream, and gives its new state.
    QJsonObject changeStream(const QString& id, const std::function<void(const AudioStream&)>& change);
    QJsonArray devices(Kind kind);
    /// True when the audio service does not answer. The error is sent.
    bool serviceMissing(const AudioState& state);
    bool volumeMissing(const std::optional<int>& volume);
    void sendChanges();

    QJsonObject m_sent;
};

} // namespace PhosphorShellApp
