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
#include <QDBusVirtualObject>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantMap>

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
        QDBusMessage reply = message.createReply();
        if (member == QLatin1String("ListInhibitors")) {
            reply << QVariant::fromValue(inhibitors);
        } else if (member.startsWith(QLatin1String("Can"))) {
            reply << can.value(member.sliced(3), QStringLiteral("yes"));
        } else {
            actions.append(QStringLiteral("%1 %2").arg(member, message.arguments().value(0).toString()));
            if (refuses) {
                reply = message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Not today"));
            }
        }
        return connection.send(reply);
    }

    /// It takes each call and answers none.
    bool silent = false;
    bool refuses = false;
    /// The answers of CanSuspend and the others, by the name of the action.
    QHash<QString, QString> can;
    QList<Inhibitor> inhibitors;
    /// Each action with its argument `interactive`.
    QStringList actions;

private:
    QDBusConnection m_bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("fake-logind"));
};

/// The idle time of Phosphor.
class FakePhosphorIdle final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT
public:
    FakePhosphorIdle()
    {
        QObject::connect(&router, &PhosphorIpc::IpcRouter::connectionClosed, this, [this] {
            holds.clear();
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
    }
    [[nodiscard]] QString socket() const
    {
        return dir.filePath(QStringLiteral("phosphor.sock"));
    }

    Q_INVOKABLE QVariantMap status()
    {
        return {{QStringLiteral("lockBeforeSleep"), true},   {QStringLiteral("sleepInhibitorHeld"), true},
                {QStringLiteral("idleLockTimeoutSec"), 300}, {QStringLiteral("idleDpmsTimeoutSec"), 600},
                {QStringLiteral("idle"), m_isIdle},          {QStringLiteral("idleInhibited"), !holds.isEmpty()}};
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
