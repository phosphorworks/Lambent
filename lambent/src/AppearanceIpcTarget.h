// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorIpc/IpcAccess.h>

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>

namespace PhosphorIpc {
class IpcRouter;
}

namespace PhosphorShellApp {

class AppearancePublisher;

/// The IPC target `appearance`: the published appearance, read-only.
///
/// `get()` gives the wire form of the snapshot (AppearanceSnapshot.h), and
/// the event `changed` carries the same object when it changes. An empty
/// object means that the shell publishes nothing: a reader uses its own
/// colors. The event with an empty object is the withdrawal of a clean
/// shutdown.
///
/// The appearance socket, `IpcRouter::socketPathForApp("phosphor-appearance")`,
/// has only this target: an app of the suite reads its colors there, and the
/// shell API stays off the socket that every app opens. On the shell's own
/// socket the target of the same name (ipc/AppearanceControlTarget.h) has the
/// commands that change the appearance, and gives `get()` and `changed` of
/// this object beside them (`lambentctl call appearance.get`).
class AppearanceIpcTarget : public QObject
{
    Q_OBJECT
public:
    static constexpr const char* kTargetName = "appearance";
    static constexpr const char* kChangedEvent = "changed";
    /// The app name of the appearance socket, by the phosphor-ipc convention.
    static constexpr const char* kSocketAppName = "phosphor-appearance";

    explicit AppearanceIpcTarget(AppearancePublisher* publisher, QObject* parent = nullptr);
    ~AppearanceIpcTarget() override;

    /// The path of the appearance socket: $PHOSPHOR_APPEARANCE_SOCKET, else
    /// `phosphor-appearance.sock` in $XDG_RUNTIME_DIR. Empty when there is
    /// none, and for a relative name: a reader takes only an absolute path,
    /// so a socket at a relative name has no reader.
    static QString socketPath();

    /// What the schema tells about `get` and `changed`, and the lock class of
    /// `get`: it has nothing private, so it answers while the session is
    /// locked.
    static PhosphorIpc::IpcFunctionInfo functionInfo();
    static PhosphorIpc::IpcEventInfo eventInfo();

    /// Registers the target on `router` and sends the events there too.
    bool attach(PhosphorIpc::IpcRouter* router);

    Q_INVOKABLE QJsonObject get() const;

Q_SIGNALS:
    /// On the wire, an event of the same name carries `appearance`.
    void changed(const QJsonObject& appearance);

private:
    void publish();
    QPointer<AppearancePublisher> m_publisher;
    QList<QPointer<PhosphorIpc::IpcRouter>> m_routers;
    QJsonObject m_payload;
};

} // namespace PhosphorShellApp
