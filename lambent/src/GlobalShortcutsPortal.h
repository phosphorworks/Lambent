// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorIpc/IpcClient.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServiceWatcher>
#include <QJsonArray>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace PhosphorShellApp {

/// D-Bus `(sa{sv})` shortcut tuple for `org.freedesktop.impl.portal.GlobalShortcuts`.
struct PortalShortcut
{
    QString id;
    QVariantMap data;

    [[nodiscard]] bool operator==(const PortalShortcut&) const = default;
};

using PortalShortcutList = QList<PortalShortcut>;

QDBusArgument& operator<<(QDBusArgument& argument, const PortalShortcut& shortcut);
const QDBusArgument& operator>>(const QDBusArgument& argument, PortalShortcut& shortcut);

/// D-Bus `org.freedesktop.impl.portal.GlobalShortcuts` backend (version 1).
///
/// Implements `CreateSession`, `BindShortcuts`, `ListShortcuts`, `Activated`,
/// `Deactivated`, `ShortcutsChanged`, per-call `org.freedesktop.impl.portal.Request`
/// (`Close`), and per-session `org.freedesktop.impl.portal.Session` (`Close`,
/// `Closed`, `version`).
///
/// Connects asynchronously to Phosphor's `shortcuts` IPC target over
/// `PHOSPHOR_SOCKET` (when set to an absolute path) without blocking startup.
/// Stays inert when no compositor socket is configured and replies cleanly with
/// portal response `2` if IPC is unavailable.
class GlobalShortcutsPortal final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registeredChanged)
    Q_PROPERTY(bool ipcAvailable READ isIpcAvailable NOTIFY ipcAvailableChanged)
    Q_PROPERTY(bool ipcConnected READ isIpcConnected NOTIFY ipcConnectedChanged)
    Q_PROPERTY(int sessionCount READ sessionCount NOTIFY sessionCountChanged)

public:
    static constexpr const char* kDefaultServiceName = "org.freedesktop.impl.portal.desktop.lambent";
    static constexpr const char* kDesktopObjectPath = "/org/freedesktop/portal/desktop";
    static constexpr const char* kGlobalShortcutsInterface = "org.freedesktop.impl.portal.GlobalShortcuts";
    static constexpr const char* kRequestInterface = "org.freedesktop.impl.portal.Request";
    static constexpr const char* kSessionInterface = "org.freedesktop.impl.portal.Session";
    static constexpr const char* kPropertiesInterface = "org.freedesktop.DBus.Properties";

    static constexpr quint32 kGlobalShortcutsVersion = 1u;
    static constexpr quint32 kSessionVersion = 1u;
    static constexpr std::size_t kMaxActiveSessions = 64;
    static constexpr std::size_t kMaxShortcutsPerSession = 128;
    static constexpr std::size_t kMaxPendingRequests = 64;
    static constexpr int kInitialReconnectDelayMs = 500;
    static constexpr int kMaxReconnectDelayMs = 5000;
    static constexpr int kDefaultRequestTimeoutMs = 5000;
    static constexpr int kStopFlushTimeoutMs = 80;

    explicit GlobalShortcutsPortal(QObject* parent = nullptr);
    GlobalShortcutsPortal(QDBusConnection connection, QString serviceName, QObject* parent = nullptr);
    ~GlobalShortcutsPortal() override;

    /// Register the custom `(sa{sv})` and `a(sa{sv})` D-Bus metatypes.
    static void registerDBusTypes();

    /// Overrides `PHOSPHOR_SOCKET` (empty disables, `std::nullopt` reads env).
    void setSocketPathOverride(std::optional<QString> path);
    [[nodiscard]] QString effectiveSocketPath() const;

    /// Start or stop the asynchronous Phosphor IPC bridge.
    void start();
    void stop();

    [[nodiscard]] bool isIpcAvailable() const noexcept
    {
        return m_ipcAvailable;
    }
    [[nodiscard]] bool isIpcConnected() const noexcept
    {
        return m_ipcConnected;
    }
    [[nodiscard]] int requestTimeoutMs() const noexcept
    {
        return m_requestTimeoutMs;
    }
    void setRequestTimeoutMs(int timeoutMs);

    /// Register standalone on `m_serviceName` and `/org/freedesktop/portal/desktop`.
    bool registerPortal();
    void unregisterPortal();
    [[nodiscard]] bool isRegistered() const noexcept
    {
        return m_registered;
    }

    /// Introspection XML fragment, properties, and message dispatcher for a shared `PortalDesktopHost`.
    [[nodiscard]] static QString desktopIntrospectionXml();
    [[nodiscard]] static QVariantMap desktopProperties();
    bool handleDesktopMessage(const QDBusMessage& message);
    void setExternallyRegistered(bool registered);

    [[nodiscard]] int sessionCount() const noexcept
    {
        return static_cast<int>(m_sessions.size());
    }

    /// Snapshot of current portal and IPC state for diagnostics.
    [[nodiscard]] Q_INVOKABLE QVariantMap status() const;

Q_SIGNALS:
    void registeredChanged();
    void ipcAvailableChanged();
    void ipcConnectedChanged();
    void sessionCountChanged();

private:
    class DesktopVirtualObject;
    class RequestVirtualObject;
    class SessionVirtualObject;

    enum class PendingKind {
        CreateSession,
        BindShortcuts,
        ListShortcuts,
    };

    struct PendingRequest
    {
        quint64 id = 0u;
        quint64 connectionGeneration = 0u;
        PendingKind kind = PendingKind::CreateSession;
        QString handlePath;
        QString sessionHandle;
        QString appId;
        QString ownerService;
        QDBusMessage message;
        QPointer<RequestVirtualObject> requestObject;
        QPointer<QTimer> timeoutTimer;
    };

    struct ActiveSession
    {
        QString sessionHandle;
        QString ownerService;
        QString appId;
        QPointer<SessionVirtualObject> sessionObject;
    };

    void updateIpcAvailability();
    void attemptConnect();
    void scheduleReconnect();
    void subscribeShortcutsEvents();
    void handleIpcConnected();
    void handleIpcClosed(const QString& reason);
    void handleIpcEvent(qint64 subscriptionId, const QString& target, const QString& signalName,
                        const QJsonArray& args);

    bool handleCreateSessionCall(const QDBusMessage& message);
    bool handleBindShortcutsCall(const QDBusMessage& message);
    bool handleListShortcutsCall(const QDBusMessage& message);
    bool handlePropertiesCall(const QDBusMessage& message);

    void handleRequestClose(const QString& handlePath, const QDBusMessage& message);
    void handleRequestTimeout(quint64 requestId);
    void handleSessionClose(const QString& sessionHandle, const QDBusMessage& message);
    void handlePeerDisconnected(const QString& serviceName);

    [[nodiscard]] bool hasObjectPathInUse(const QString& path) const;
    [[nodiscard]] bool hasActiveSession(const QString& sessionHandle) const;
    [[nodiscard]] std::size_t pendingCreateSessionCount() const;
    [[nodiscard]] std::optional<PendingRequest> takePendingRequest(quint64 requestId);
    void watchPeer(const QString& serviceName);
    void unwatchPeerIfUnused(const QString& serviceName);
    void sendPortalReply(const QDBusMessage& message, quint32 responseCode, const QVariantMap& results = {}) const;
    void cleanupPendingRequest(PendingRequest& request, bool synchronous);
    void closeSessionEntry(ActiveSession& entry, bool emitClosedSignal, bool synchronous);
    void closeRemoteSession(const QString& sessionHandle);
    void abortPendingForSession(const QString& sessionHandle);
    void clearAll(bool emitClosedSignals, bool closeRemote, bool synchronous, bool emitQtSignals);
    void unregisterPortalInternal(bool emitSignals);

    QDBusConnection m_connection;
    QString m_serviceName;
    QDBusServiceWatcher m_serviceWatcher;
    QSet<QString> m_watchedPeers;
    std::unique_ptr<DesktopVirtualObject> m_desktopObject;
    std::vector<PendingRequest> m_pendingRequests;
    std::vector<ActiveSession> m_sessions;

    PhosphorIpc::IpcClient m_client;
    QTimer m_reconnectTimer;
    QTimer m_stopCloseTimer;
    std::optional<QString> m_socketOverride;
    quint64 m_connectionGeneration = 0u;
    quint64 m_stopCloseGeneration = 0u;
    quint64 m_nextRequestId = 0u;
    int m_pendingStopCloseReplies = 0;
    int m_reconnectDelayMs = kInitialReconnectDelayMs;
    int m_requestTimeoutMs = kDefaultRequestTimeoutMs;
    bool m_started = false;
    bool m_ipcAvailable = false;
    bool m_ipcConnected = false;
    bool m_registered = false;
    bool m_ownsDesktopRegistration = false;
};

} // namespace PhosphorShellApp

Q_DECLARE_METATYPE(PhosphorShellApp::PortalShortcut)
Q_DECLARE_METATYPE(PhosphorShellApp::PortalShortcutList)
