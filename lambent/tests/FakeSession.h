// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusVirtualObject>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantMap>

#include <functional>
#include <utility>
#include <vector>

namespace SessionTestSupport {

/// One entry of `ListInhibitors` of logind.
struct Inhibitor
{
    QString what;
    QString who;
    QString why;
    QString mode;
    uint user = 0;
    uint process = 0;
};

inline QDBusArgument& operator<<(QDBusArgument& argument, const Inhibitor& entry)
{
    argument.beginStructure();
    argument << entry.what << entry.who << entry.why << entry.mode << entry.user << entry.process;
    argument.endStructure();
    return argument;
}

inline const QDBusArgument& operator>>(const QDBusArgument& argument, Inhibitor& entry)
{
    argument.beginStructure();
    argument >> entry.what >> entry.who >> entry.why >> entry.mode >> entry.user >> entry.process;
    argument.endStructure();
    return argument;
}

/// The part of logind that lets the computer sleep and end. It has a name of its own on the bus of the test.
class FakeLogind final : public QDBusVirtualObject
{
public:
    inline static const QString Service = QStringLiteral("org.example.Logind");

    FakeLogind()
    {
        qDBusRegisterMetaType<Inhibitor>();
        qDBusRegisterMetaType<QList<Inhibitor>>();
        m_bus.registerVirtualObject(QStringLiteral("/org/freedesktop/login1"), this);
        m_bus.registerService(Service);
    }
    ~FakeLogind() override
    {
        m_bus.unregisterService(Service);
        m_bus.unregisterObject(QStringLiteral("/org/freedesktop/login1"));
        QDBusConnection::disconnectFromBus(m_bus.name());
    }
    Q_DISABLE_COPY_MOVE(FakeLogind)

    [[nodiscard]] QString introspect(const QString&) const override
    {
        return {};
    }
    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        const QString member = message.member();
        if (silent) {
            message.setDelayedReply(true);
            return true;
        }
        if (onQuestion) {
            onQuestion(member);
        }
        QDBusMessage reply = message.createReply();
        if (member == QLatin1String("ListInhibitors")) {
            reply << QVariant::fromValue(inhibitors);
        } else if (member.startsWith(QLatin1String("Can"))) {
            reply << can.value(member.sliced(3), QStringLiteral("yes"));
        } else {
            // systemd 257 and later has the actions with flags. In the older ones, an unknown flag is a wrong argument.
            const bool hasFlags = member.endsWith(QLatin1String("WithFlags"));
            actions.append(QStringLiteral("%1 %2").arg(member, message.arguments().value(0).toString()));
            if (hasFlags) {
                actions.last() += message.isInteractiveAuthorizationAllowed() ? QStringLiteral(" asks") : QString();
            }
            if (onAction) {
                onAction();
            }
            if (hasFlags && !flagsError.isEmpty()) {
                reply = message.createErrorReply(flagsError, QStringLiteral("Unknown flags"));
            } else if (refuses) {
                reply = message.createErrorReply(refusal, QStringLiteral("Not today"));
            }
        }
        return connection.send(reply);
    }

    /// Tells that a program started or stopped to block.
    void tellInhibitors()
    {
        QDBusMessage signal = QDBusMessage::createSignal(QStringLiteral("/org/freedesktop/login1"),
                                                         QStringLiteral("org.freedesktop.DBus.Properties"),
                                                         QStringLiteral("PropertiesChanged"));
        signal << QStringLiteral("org.freedesktop.login1.Manager")
               << QVariantMap{{QStringLiteral("BlockInhibited"), QString()}} << QStringList{};
        m_bus.send(signal);
    }

    /// It takes each call and answers none.
    bool silent = false;
    bool refuses = false;
    /// The error of an action that it refuses. A canceled password has this one. So has a block before systemd 258.
    QString refusal = QStringLiteral("org.freedesktop.DBus.Error.AccessDenied");
    /// What a systemd without the flags answers to an action with flags. Empty: it knows them.
    QString flagsError;
    /// What happens when any call comes, with its name.
    std::function<void(const QString&)> onQuestion;
    /// What happens when an action comes, before its answer.
    std::function<void()> onAction;
    /// The answers of CanSuspend and the others, by the name of the action.
    QHash<QString, QString> can;
    QList<Inhibitor> inhibitors;
    /// Each action with its argument `interactive`.
    QStringList actions;

private:
    QDBusConnection m_bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("fake-logind"));
};

/// An app that uses the Inhibit portal, on a bus connection of its own.
class PortalApp
{
public:
    PortalApp(QString portal, QString id)
        : m_portal(std::move(portal))
        , m_id(std::move(id))
        , m_name(QStringLiteral("app-%1").arg(QString::number(quintptr(this), 16)))
        , m_bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus, m_name))
    {
    }
    ~PortalApp()
    {
        QDBusConnection::disconnectFromBus(m_name);
    }
    Q_DISABLE_COPY_MOVE(PortalApp)

    /// Asks for the state of the session, so that a logout waits for answer().
    void watch()
    {
        call(QStringLiteral("CreateMonitor"),
             {path(QStringLiteral("watch")), path(QStringLiteral("session")), m_id, QString()});
    }
    void answer()
    {
        call(QStringLiteral("QueryEndResponse"), {path(QStringLiteral("session"))});
    }
    /// Holds the end of the session.
    void hold(const QString& reason = {}, const QString& what = QStringLiteral("work"))
    {
        call(QStringLiteral("Inhibit"),
             {path(what), m_id, QString(), 1U, QVariantMap{{QStringLiteral("reason"), reason}}});
    }
    void letGo(const QString& what = QStringLiteral("work"))
    {
        m_bus.asyncCall(QDBusMessage::createMethodCall(m_portal, path(what).value<QDBusObjectPath>().path(),
                                                       QStringLiteral("org.freedesktop.impl.portal.Request"),
                                                       QStringLiteral("Close")));
    }

private:
    [[nodiscard]] QVariant path(const QString& what) const
    {
        QString app = m_name;
        app.replace(u'-', u'_');
        return QVariant::fromValue(
            QDBusObjectPath(QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(app, what)));
    }
    void call(const QString& member, const QVariantList& arguments)
    {
        QDBusMessage message =
            QDBusMessage::createMethodCall(m_portal, QStringLiteral("/org/freedesktop/portal/desktop"),
                                           QStringLiteral("org.freedesktop.impl.portal.Inhibit"), member);
        message.setArguments(arguments);
        m_bus.asyncCall(message);
    }

    QString m_portal;
    QString m_id;
    QString m_name;
    QDBusConnection m_bus;
};

/// The idle time of Phosphor.
class FakePhosphorIdle final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT
public:
    FakePhosphorIdle()
    {
        QObject::connect(&router, &PhosphorIpc::IpcRouter::connectionClosed, this, [this](quint64 connection) {
            holds.clear();
            claims.remove(connection);
        });
    }
    [[nodiscard]] bool start()
    {
        return dir.isValid() && (router.listTargets().size() || router.registerTarget(QStringLiteral("session"), this))
            && router.start(socket());
    }
    void stop()
    {
        router.stop();
        holds.clear();
        claims.clear();
    }
    [[nodiscard]] QString socket() const
    {
        return dir.filePath(QStringLiteral("phosphor.sock"));
    }

    Q_INVOKABLE QVariantMap status()
    {
        return {{QStringLiteral("fullSession"), isFullSession},     {QStringLiteral("lockBeforeSleep"), true},
                {QStringLiteral("sleepInhibitorHeld"), true},       {QStringLiteral("idleLockTimeoutSec"), 300},
                {QStringLiteral("idleDpmsTimeoutSec"), 600},        {QStringLiteral("idle"), m_isIdle},
                {QStringLiteral("idleInhibited"), !holds.isEmpty()}};
    }
    Q_INVOKABLE QVariantMap inhibitIdle(const QString& reason, int minutes, bool untilDisconnect)
    {
        if (refuses) {
            ++refused;
            sendErrorReply(QStringLiteral("UNAVAILABLE"), QStringLiteral("There are 256 holds already."));
            return {};
        }
        if (minutes != 0 || !untilDisconnect) {
            sendErrorReply(QStringLiteral("The shell keeps the time itself."));
            return {};
        }
        const QString id = QStringLiteral("phosphor-%1").arg(++m_last);
        holds.insert(id, reason);
        tellIdle(m_isIdle);
        if (silent) {
            waiting.push_back(deferReply());
            waitingIds.append(id);
        }
        return {{QStringLiteral("id"), id}};
    }
    Q_INVOKABLE bool releaseIdle(const QString& id)
    {
        const bool isGone = holds.remove(id);
        tellIdle(m_isIdle);
        return isGone;
    }
    /// The shell runs the idle times until its connection ends.
    Q_INVOKABLE bool claimIdle()
    {
        if (refusesClaims) {
            sendErrorReply(QStringLiteral("UNAVAILABLE"), QStringLiteral("The session does not run."));
            return false;
        }
        claims.insert(connectionId());
        if (silentClaims) {
            waitingClaim = deferReply();
        }
        return true;
    }
    void answer()
    {
        for (qsizetype i = 0; i < waitingIds.size(); ++i) {
            waiting[size_t(i)].finish(QJsonObject{{QStringLiteral("id"), waitingIds.at(i)}});
        }
        waiting.clear();
        waitingIds.clear();
    }
    /// Phosphor also tells each change of its holds.
    void tellIdle(bool idle)
    {
        m_isIdle = idle;
        router.broadcastEvent(QStringLiteral("session"), QStringLiteral("idleChanged"),
                              {QJsonObject{{QStringLiteral("idle"), idle},
                                           {QStringLiteral("inhibited"), !holds.isEmpty()},
                                           {QStringLiteral("inhibitorCount"), int(holds.size())}}});
    }

    /// It makes the hold, and answers with answer().
    bool silent = false;
    bool refuses = false;
    int refused = 0;
    /// The connections that run the idle times. Without one, Phosphor runs them.
    QSet<quint64> claims;
    bool refusesClaims = false;
    bool isFullSession = true;
    /// It accepts the claim, and the test answers with waitingClaim.
    bool silentClaims = false;
    PhosphorIpc::IpcPendingReply waitingClaim;
    /// The reasons of the holds by their ID.
    QHash<QString, QString> holds;
    std::vector<PhosphorIpc::IpcPendingReply> waiting;
    QStringList waitingIds;

Q_SIGNALS:
    void idleChanged(const QVariantMap& state);

private:
    QTemporaryDir dir;
    PhosphorIpc::IpcRouter router;
    int m_last = 0;
    bool m_isIdle = false;
};

} // namespace SessionTestSupport

Q_DECLARE_METATYPE(SessionTestSupport::Inhibitor)
