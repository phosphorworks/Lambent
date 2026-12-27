// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServiceWatcher>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace PhosphorShellApp {

class IdleHolds;

/// D-Bus `org.freedesktop.impl.portal.Inhibit` backend (version 3), published
/// to QML as `InhibitRegistry`.
///
/// Implements `Inhibit`, `CreateMonitor`, `QueryEndResponse`, `StateChanged`,
/// per-inhibit `org.freedesktop.impl.portal.Request` (`Close`), and per-monitor
/// `org.freedesktop.impl.portal.Session` (`Close`, `Closed`, `version`).
///
/// Each idle inhibition (`flags & InhibitIdle`) is a hold of `IdleHolds`, which
/// stops the idle timers of Lambent and of the compositor. Active logout,
/// user-switch, suspend, and idle states are exposed as properties for shell
/// session coordination.
class InhibitPortal final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registeredChanged)
    Q_PROPERTY(bool logoutInhibited READ isLogoutInhibited NOTIFY inhibitorsChanged)
    Q_PROPERTY(bool userSwitchInhibited READ isUserSwitchInhibited NOTIFY inhibitorsChanged)
    Q_PROPERTY(bool suspendInhibited READ isSuspendInhibited NOTIFY inhibitorsChanged)
    Q_PROPERTY(bool idleInhibited READ isIdleInhibited NOTIFY inhibitorsChanged)
    Q_PROPERTY(quint32 activeFlags READ activeFlags NOTIFY inhibitorsChanged)
    Q_PROPERTY(int inhibitorCount READ inhibitorCount NOTIFY inhibitorsChanged)
    Q_PROPERTY(QVariantList activeInhibitors READ activeInhibitors NOTIFY inhibitorsChanged)
    Q_PROPERTY(
        bool screensaverActive READ isScreensaverActive WRITE setScreensaverActive NOTIFY screensaverActiveChanged)
    Q_PROPERTY(SessionState sessionState READ sessionState NOTIFY sessionStateChanged)
    Q_PROPERTY(int monitorCount READ monitorCount NOTIFY monitorCountChanged)
    Q_PROPERTY(bool queryEndActive READ isQueryEndActive NOTIFY queryEndActiveChanged)

public:
    static constexpr const char* kDefaultServiceName = "org.freedesktop.impl.portal.desktop.lambent";
    static constexpr const char* kDesktopObjectPath = "/org/freedesktop/portal/desktop";
    static constexpr const char* kInhibitInterface = "org.freedesktop.impl.portal.Inhibit";
    static constexpr const char* kRequestInterface = "org.freedesktop.impl.portal.Request";
    static constexpr const char* kSessionInterface = "org.freedesktop.impl.portal.Session";
    static constexpr const char* kPropertiesInterface = "org.freedesktop.DBus.Properties";

    static constexpr quint32 kInhibitVersion = 3u;
    static constexpr quint32 kSessionVersion = 1u;
    static constexpr std::size_t kMaxActiveInhibitors = 256;
    static constexpr std::size_t kMaxActiveSessions = 128;
    static constexpr int kDefaultQueryEndTimeoutMs = 1000;

    enum InhibitFlag : quint32 {
        InhibitLogout = 1u << 0,
        InhibitUserSwitch = 1u << 1,
        InhibitSuspend = 1u << 2,
        InhibitIdle = 1u << 3,
    };
    static constexpr quint32 kValidFlagsMask = InhibitLogout | InhibitUserSwitch | InhibitSuspend | InhibitIdle;

    enum class SessionState : quint32 {
        Running = 1u,
        QueryEnd = 2u,
        Ending = 3u,
    };
    Q_ENUM(SessionState)

    explicit InhibitPortal(IdleHolds* idleHolds = nullptr, QObject* parent = nullptr);
    InhibitPortal(QDBusConnection connection, QString serviceName, IdleHolds* idleHolds = nullptr,
                  QObject* parent = nullptr);
    ~InhibitPortal() override;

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

    [[nodiscard]] bool isLogoutInhibited() const noexcept
    {
        return (m_activeFlags & InhibitLogout) != 0u;
    }
    [[nodiscard]] bool isUserSwitchInhibited() const noexcept
    {
        return (m_activeFlags & InhibitUserSwitch) != 0u;
    }
    [[nodiscard]] bool isSuspendInhibited() const noexcept
    {
        return (m_activeFlags & InhibitSuspend) != 0u;
    }
    [[nodiscard]] bool isIdleInhibited() const noexcept
    {
        return (m_activeFlags & InhibitIdle) != 0u;
    }
    [[nodiscard]] quint32 activeFlags() const noexcept
    {
        return m_activeFlags;
    }
    [[nodiscard]] int inhibitorCount() const noexcept
    {
        return static_cast<int>(m_inhibitors.size());
    }
    [[nodiscard]] QVariantList activeInhibitors() const;
    /// The IDs of the apps that stop a logout. An ID can be empty. An app that
    /// did not answer the last query in time cannot stop it, because its
    /// inhibitor can be from before. An app with no ID always can: another app
    /// with no ID looks the same, and it can have work to save.
    [[nodiscard]] Q_INVOKABLE QStringList logoutBlockers() const;
    struct Blocker
    {
        QString appId;
        QString reason;
    };
    /// The first app that does not let the computer sleep.
    [[nodiscard]] std::optional<Blocker> sleepBlocker() const;

    [[nodiscard]] bool isScreensaverActive() const noexcept
    {
        return m_screensaverActive;
    }
    Q_INVOKABLE void setScreensaverActive(bool active);

    [[nodiscard]] SessionState sessionState() const noexcept
    {
        return m_sessionState;
    }
    [[nodiscard]] int monitorCount() const noexcept
    {
        return static_cast<int>(m_sessions.size());
    }
    [[nodiscard]] bool isQueryEndActive() const noexcept
    {
        return m_queryEndActive;
    }
    [[nodiscard]] int queryEndTimeoutMs() const noexcept
    {
        return m_queryEndTimeoutMs;
    }
    void setQueryEndTimeoutMs(int timeoutMs);

    /// Enter `QueryEnd` state and notify all active monitors via `StateChanged`.
    /// Emits `queryEndCompleted(true)` immediately when no monitors exist, or
    /// once all active monitors call `QueryEndResponse` (or close). Emits
    /// `queryEndCompleted(false)` if the bounded timeout expires first.
    Q_INVOKABLE bool beginSessionQueryEnd();

    /// Abort an in-flight query-end handshake and transition back to `Running`,
    /// broadcasting `StateChanged` so monitored apps can release logout inhibits.
    Q_INVOKABLE void cancelSessionQueryEnd();

    /// Transition session state to `Ending` and broadcast `StateChanged`.
    Q_INVOKABLE void markSessionEnding();

    /// Snapshot of current inhibit and monitor state for diagnostics or IPC.
    [[nodiscard]] Q_INVOKABLE QVariantMap status() const;

Q_SIGNALS:
    void registeredChanged();
    void inhibitorsChanged();
    void screensaverActiveChanged();
    void sessionStateChanged();
    void monitorCountChanged();
    void queryEndActiveChanged();
    void queryEndCompleted(bool allResponded);
    void queryEndCanceled();

private:
    class DesktopVirtualObject;
    class RequestVirtualObject;
    class SessionVirtualObject;

    struct ActiveInhibitor
    {
        QString handlePath;
        QString ownerService;
        QString appId;
        QString window;
        QString reason;
        quint32 flags = 0u;
        /// The ID of the hold in `IdleHolds`.
        QString idleHold;
        QPointer<RequestVirtualObject> requestObject;
    };

    struct MonitorSession
    {
        QString sessionHandle;
        QString ownerService;
        QString appId;
        QString window;
        QPointer<SessionVirtualObject> sessionObject;
    };

    bool handleInhibitCall(const QDBusMessage& message);
    bool handleCreateMonitorCall(const QDBusMessage& message);
    bool handleQueryEndResponseCall(const QDBusMessage& message);
    bool handlePropertiesCall(const QDBusMessage& message);

    void handleRequestClose(const QString& handlePath, const QDBusMessage& message);
    void handleSessionClose(const QString& sessionHandle, const QDBusMessage& message);
    void handlePeerDisconnected(const QString& serviceName);
    void handleQueryEndTimeout();

    [[nodiscard]] bool hasObjectPathInUse(const QString& path) const;
    void watchPeer(const QString& serviceName);
    void unwatchPeerIfUnused(const QString& serviceName);
    void releaseInhibitorEntry(ActiveInhibitor& entry, bool synchronous);
    void closeSessionEntry(MonitorSession& entry, bool emitClosedSignal, bool synchronous);
    void recomputeActiveFlags(bool emitSignals);
    void sendStateChangedFor(const QString& sessionHandle) const;
    void broadcastStateChanged() const;
    void checkQueryEndCompletion();
    void clearAll(bool synchronous, bool emitSignals);
    void unregisterPortalInternal(bool emitSignals);

    QDBusConnection m_connection;
    QString m_serviceName;
    QPointer<IdleHolds> m_idleHolds;
    QDBusServiceWatcher m_serviceWatcher;
    QSet<QString> m_watchedPeers;
    std::unique_ptr<DesktopVirtualObject> m_desktopObject;
    std::vector<ActiveInhibitor> m_inhibitors;
    std::vector<MonitorSession> m_sessions;
    QSet<QString> m_pendingQueryEndSessions;
    struct App
    {
        QString ownerService;
        QString appId;

        bool operator==(const App&) const = default;
    };
    /// The apps that did not answer the last query in time.
    QList<App> m_silentApps;
    QTimer m_queryEndTimer;

    quint32 m_activeFlags = 0u;
    SessionState m_sessionState = SessionState::Running;
    int m_queryEndTimeoutMs = kDefaultQueryEndTimeoutMs;
    bool m_screensaverActive = false;
    bool m_queryEndActive = false;
    bool m_registered = false;
    bool m_ownsDesktopRegistration = false;
};

} // namespace PhosphorShellApp
