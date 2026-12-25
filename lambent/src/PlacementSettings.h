// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorIpc/IpcReconnectingClient.h>

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace PhosphorShellApp {

/**
 * @brief The settings of the placement host: the target `settings` on its socket `phosphor-placement`.
 *
 * It connects again after each restart of the host. A preview belongs to this connection, so the host takes it back
 * when the shell ends, also after a crash.
 */
class PlacementSettings final : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const PhosphorIpc::IpcReply& reply)>;

    explicit PlacementSettings(const QString& socketPath, QObject* parent = nullptr);
    /// The socket of the host on this display.
    [[nodiscard]] static QString defaultSocketPath();

    /// Connects. Call it when each user has its connections to the signals.
    void start();
    /// The host did not answer in time. It can still do the call.
    [[nodiscard]] static bool isTimeout(const PhosphorIpc::IpcReply& reply);
    /// Another program has a preview.
    [[nodiscard]] static bool isBusy(const PhosphorIpc::IpcReply& reply);
    /// Whether the host can do the call later: there was no answer, the session is locked, or the host starts or
    /// stops. After it, `ready` or `unlocked` comes, except after a timeout.
    [[nodiscard]] static bool isForLater(const PhosphorIpc::IpcReply& reply);
    /// The calls come to the host in the order of this object. No callback comes after the end of `context`.
    void get(const QObject* context, const QStringList& keys, Callback callback);
    void set(const QObject* context, const QJsonObject& values, Callback callback);
    /// Shows the values and writes no file. The host ends the preview when a value of it gets another one.
    void preview(const QObject* context, const QJsonObject& values, Callback callback);
    void endPreview(const QObject* context, Callback callback);
Q_SIGNALS:
    /// The host is there. Changes can be missing before it, so read the values again.
    void ready();
    void lost();
    /// The session is not locked anymore, so the host takes changes again.
    void unlocked();
    void changed(const QStringList& keys);

private:
    void call(const QObject* context, const QString& function, const QJsonArray& args, Callback callback);

    PhosphorIpc::IpcReconnectingClient m_client;
    bool m_isLocked = false;
};
}
