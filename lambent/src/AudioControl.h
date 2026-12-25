// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "PendingValue.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <optional>

namespace PhosphorServicePipeWire {
class PipeWireHost;
class PwNode;
}

namespace PhosphorShellApp {

/// An output or an input. A volume is in percent, and is not set while the
/// device has not told it.
struct AudioDevice
{
    QString id;
    QString name;
    std::optional<int> volume;
    bool muted = false;
    bool operator==(const AudioDevice&) const = default;
};

/// The sound that an app plays.
struct AudioStream
{
    QString id;
    QString app;
    QString title;
    std::optional<int> volume;
    bool muted = false;
    /// Empty: the stream goes to the default output.
    QString outputId;
    bool canMove = false;
    bool operator==(const AudioStream&) const = default;
};

struct AudioState
{
    /// The audio service answers.
    bool available = false;
    /// The IDs of the default devices. Empty: there is none.
    QString outputId;
    QString inputId;
    QList<AudioDevice> outputs;
    QList<AudioDevice> inputs;
    QList<AudioStream> streams;
    bool operator==(const AudioState&) const = default;
};

/// Reads and changes the sound for the `audio` IPC target. A test gives its own.
class AudioControl : public QObject
{
    Q_OBJECT
public:
    enum class Kind {
        Output,
        Input,
        Stream,
    };

    ~AudioControl() override;

    /// A change that was just made is in here, also before the service has
    /// answered. So two steps that come close together both count.
    [[nodiscard]] virtual AudioState state() const = 0;

    /// The ID must be one of state().
    virtual void setVolume(Kind kind, const QString& id, int percent) = 0;
    virtual void setMuted(Kind kind, const QString& id, bool muted) = 0;
    /// @p kind is Output or Input.
    virtual void setDefault(Kind kind, const QString& id) = 0;
    /// An empty @p outputId is the default output. False: the service refused.
    [[nodiscard]] virtual bool setStreamOutput(const QString& id, const QString& outputId) = 0;

Q_SIGNALS:
    void changed();

protected:
    explicit AudioControl(QObject* parent = nullptr);
};

/// The sound of PipeWire.
class PipeWireAudioControl final : public AudioControl
{
    Q_OBJECT
public:
    explicit PipeWireAudioControl(QObject* parent = nullptr);
    ~PipeWireAudioControl() override;

    /// Each scene has a host of its own, so a reload gives another one. The
    /// status icons connect it again when the service restarts.
    void setHost(PhosphorServicePipeWire::PipeWireHost* host);

    [[nodiscard]] AudioState state() const override;
    void setVolume(Kind kind, const QString& id, int percent) override;
    void setMuted(Kind kind, const QString& id, bool muted) override;
    void setDefault(Kind kind, const QString& id) override;
    [[nodiscard]] bool setStreamOutput(const QString& id, const QString& outputId) override;

private:
    struct Request
    {
        PendingValue<std::optional<int>> volume;
        PendingValue<bool> muted;
        PendingValue<QString> outputId;
    };

    [[nodiscard]] PhosphorServicePipeWire::PwNode* node(Kind kind, const QString& id) const;
    [[nodiscard]] QString streamOutput(const PhosphorServicePipeWire::PwNode* stream) const;
    void watch(PhosphorServicePipeWire::PwNode* node);
    void settle(PhosphorServicePipeWire::PwNode* node);
    /// Ends the request with @p ticket after its time.
    void requested(quint64 ticket);
    void expire(quint64 ticket);
    void forgetRequests();

    QPointer<PhosphorServicePipeWire::PipeWireHost> m_host;
    QHash<quint32, Request> m_requests;
    PendingValue<QString> m_requestedOutput;
    PendingValue<QString> m_requestedInput;
    quint64 m_ticket = 0;
    /// The next operationFailed is for a request that is already handled.
    bool m_failureHandled = false;
};

} // namespace PhosphorShellApp
