// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorIpc/IpcRouter.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

/// The part of the target `placement` that tells the lock.
class FakePlacementStatus : public QObject
{
    Q_OBJECT
Q_SIGNALS:
    void statusChanged(const QJsonObject& status);
};

/// The target `settings` of a placement host, with its socket. As the real one, it takes a preview back when the
/// connection of the preview closes or a value of it gets another one. It refuses a value out of the range, and each
/// change while the session is locked.
class FakePlacementSettings : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT
public:
    /// What the file of the host has.
    QJsonObject saved{{QStringLiteral("innerGap"), 8}};
    std::optional<QJsonObject> draft;
    int maximumGap = 200;
    int writes = 0;
    /// The next reads and writes that get no answer.
    int silentReads = 0;
    int silentWrites = 0;
    int silentEnds = 0;
    int silentPreviews = 0;
    /// Another program has a preview.
    bool isBusy = false;
    /// The host cannot write its file.
    bool isReadOnly = false;
    /// Settings that the host leaves out, as it does while the session is locked.
    QStringList leftOut;
    int reads = 0;
    /// Each call.
    int calls = 0;

    [[nodiscard]] QString socketPath() const
    {
        return m_directory.filePath(QStringLiteral("placement.sock"));
    }
    bool publish()
    {
        m_router = std::make_unique<PhosphorIpc::IpcRouter>();
        connect(m_router.get(), &PhosphorIpc::IpcRouter::connectionClosed, this, [this](quint64 connection) {
            if (connection == m_previewer)
                draft.reset();
        });
        return m_router->registerTarget(QStringLiteral("settings"), this)
            && m_router->registerTarget(QStringLiteral("placement"), &m_status) && m_router->start(socketPath());
    }
    /// The host ends, and the preview with it.
    void withdraw()
    {
        // First the connections: an answer that goes away before them tells the client that the call failed.
        m_router.reset();
        m_unanswered.clear();
        draft.reset();
    }
    /// The target goes and comes back, and the connections stay.
    void removeTarget()
    {
        m_router->unregisterTarget(QStringLiteral("settings"), this);
        draft.reset();
    }
    bool restoreTarget()
    {
        return m_router->registerTarget(QStringLiteral("settings"), this);
    }
    [[nodiscard]] int savedGap() const
    {
        return saved.value(QLatin1StringView("innerGap")).toInt();
    }
    /// The gap that the windows have.
    [[nodiscard]] int shownGap() const
    {
        return inEffect().value(QLatin1StringView("innerGap")).toInt();
    }
    /// Another program changes a setting.
    void change(const QString& key, const QJsonValue& value)
    {
        saved.insert(key, value);
        if (draft && draft->contains(key) && draft->value(key) != value)
            draft.reset();
        tell({key});
    }
    void lock()
    {
        m_isLocked = true;
        tellStatus();
    }
    /// The unlock tells the settings that a client asked for and did not get.
    void unlock()
    {
        m_isLocked = false;
        leftOut.clear();
        tellStatus();
        if (!m_missed.isEmpty())
            tell(std::exchange(m_missed, {}));
    }
    void tell(const QStringList& keys)
    {
        m_router->broadcastEvent(QStringLiteral("settings"), QStringLiteral("changed"),
                                 {QJsonObject{{QStringLiteral("keys"), QJsonArray::fromStringList(keys)}}});
    }

    Q_INVOKABLE QJsonObject get(const QJsonArray& keys)
    {
        ++calls;
        ++reads;
        if (silentReads > 0) {
            --silentReads;
            m_unanswered.push_back(deferReply());
            return {};
        }
        QJsonObject values;
        for (const QJsonValue& key : keys) {
            const QString name = key.toString();
            if (!inEffect().contains(name)) {
                sendErrorReply(QStringLiteral("NO_KEY"), QStringLiteral("no setting"));
                return {};
            }
            if (!leftOut.contains(name))
                values.insert(name, inEffect().value(name));
            else if (!m_missed.contains(name))
                m_missed.append(name);
        }
        return values;
    }
    Q_INVOKABLE QJsonObject set(const QJsonObject& values)
    {
        ++calls;
        if (isRefused() || !isTaken(values))
            return {};
        if (isReadOnly) {
            sendErrorReply(QStringLiteral("WRITE_FAILED"), QStringLiteral("not written"));
            return {};
        }
        if (silentWrites > 0) {
            // The host has the call and ends before it does it.
            --silentWrites;
            m_unanswered.push_back(deferReply());
            return {};
        }
        ++writes;
        for (auto it = values.constBegin(); it != values.constEnd(); ++it)
            change(it.key(), it.value());
        return values;
    }
    Q_INVOKABLE void preview(const QJsonObject& values)
    {
        ++calls;
        if (silentPreviews > 0) {
            --silentPreviews;
            m_unanswered.push_back(deferReply());
            return;
        }
        if (isRefused() || !isTaken(values))
            return;
        if (isBusy) {
            sendErrorReply(QStringLiteral("BUSY"), QStringLiteral("another client has a preview"));
            return;
        }
        draft = values;
        m_previewer = connectionId();
        tell(values.keys());
    }
    Q_INVOKABLE void endPreview()
    {
        ++calls;
        if (silentEnds > 0) {
            --silentEnds;
            m_unanswered.push_back(deferReply());
            return;
        }
        if (isRefused())
            return;
        if (isBusy) {
            sendErrorReply(QStringLiteral("BUSY"), QStringLiteral("another client has a preview"));
            return;
        }
        if (draft)
            tell(std::exchange(draft, std::nullopt)->keys());
    }
Q_SIGNALS:
    void changed(const QJsonObject& change);

private:
    [[nodiscard]] QJsonObject inEffect() const
    {
        QJsonObject values = saved;
        if (draft) {
            for (auto it = draft->constBegin(); it != draft->constEnd(); ++it)
                values.insert(it.key(), it.value());
        }
        return values;
    }
    bool isRefused()
    {
        if (m_isLocked)
            sendErrorReply(QStringLiteral("SESSION_LOCKED"), QStringLiteral("the session is locked"));
        return m_isLocked;
    }
    void tellStatus()
    {
        if (m_router)
            m_router->broadcastEvent(QStringLiteral("placement"), QStringLiteral("statusChanged"),
                                     {QJsonObject{{QStringLiteral("locked"), m_isLocked}}});
    }
    bool isTaken(const QJsonObject& values)
    {
        if (values.value(QLatin1StringView("innerGap")).toInt() <= maximumGap)
            return true;
        sendErrorReply(QStringLiteral("INVALID_ARG"), QStringLiteral("out of range"));
        return false;
    }

    QTemporaryDir m_directory;
    std::vector<PhosphorIpc::IpcPendingReply> m_unanswered;
    quint64 m_previewer = 0;
    QStringList m_missed;
    bool m_isLocked = false;
    FakePlacementStatus m_status;
    std::unique_ptr<PhosphorIpc::IpcRouter> m_router;
};
