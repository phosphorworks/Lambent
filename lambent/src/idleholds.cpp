// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "IdleHolds.h"

#include "IdleController.h"

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QLoggingCategory>
#include <QPointer>

#include <algorithm>
#include <utility>

Q_LOGGING_CATEGORY(lcIdleHolds, "lambent.idleholds")

namespace PhosphorShellApp {

namespace {

void uninhibitScreenSaver(const QDBusConnection& bus, quint32 cookie)
{
    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(IdleHolds::kScreenSaverService), QString::fromLatin1(IdleHolds::kScreenSaverObjectPath),
        QString::fromLatin1(IdleHolds::kScreenSaverInterface), QStringLiteral("UnInhibit"));
    call << cookie;
    bus.asyncCall(call);
}

/// An app does not need to give a reason, but Phosphor needs one.
QString reasonOf(const IdleHolds::Hold& hold)
{
    return hold.reason.trimmed().isEmpty() ? QStringLiteral("Application inhibited idle") : hold.reason;
}

} // namespace

IdleHolds::IdleHolds(IdleController* idle, QDBusConnection bus, Phosphor phosphor)
    : m_idle(idle)
    , m_bus(std::move(bus))
    , m_phosphor(std::move(phosphor))
{
}

IdleHolds::~IdleHolds()
{
    const auto entries = std::exchange(m_entries, {});
    for (const auto& entry : entries) {
        releaseAtCompositor(*entry);
        (void)m_idle->release(entry->cookie);
    }
}

IdleHolds::Entry* IdleHolds::find(const QString& id) const
{
    const auto found = std::ranges::find_if(m_entries, [&id](const auto& entry) {
        return entry->hold.id == id;
    });
    return found == m_entries.cend() ? nullptr : found->get();
}

bool IdleHolds::contains(const QString& id) const
{
    return find(id) != nullptr;
}

QList<IdleHolds::Hold> IdleHolds::holds() const
{
    QList<Hold> list;
    for (const auto& entry : m_entries) {
        list.append(entry->hold);
    }
    return list;
}

QString IdleHolds::add(const Request& request, Answer answer)
{
    const QPointer<IdleHolds> self(this);
    const int cookie = m_idle->inhibit();
    if (!self) {
        return {};
    }
    if (cookie == 0) {
        if (answer) {
            answer(std::unexpected(QStringLiteral("There are too many holds already.")));
        }
        return {};
    }
    const QString id = QString::number(++m_lastId);
    const auto& entry = m_entries.emplace_back(std::make_unique<Entry>());
    entry->hold = {.id = id, .app = request.app, .reason = request.reason, .source = request.source};
    entry->cookie = cookie;
    if (request.duration.count() > 0) {
        entry->end.setSingleShot(true);
        entry->end.setInterval(request.duration);
        QObject::connect(&entry->end, &QTimer::timeout, this, [this, id] {
            (void)release(id);
        });
        entry->end.start();
    }
    if (answer) {
        entry->answer = std::move(answer);
        entry->deadline.setSingleShot(true);
        QObject::connect(&entry->deadline, &QTimer::timeout, this, [this, id] {
            refuse(id, QStringLiteral("Phosphor did not answer."));
        });
        entry->deadline.start(kAnswerMs);
    }
    askCompositor(*entry);
    if (self) {
        Q_EMIT changed();
    }
    return id;
}

bool IdleHolds::release(const QString& id)
{
    return remove(id, QStringLiteral("The hold ended before Phosphor confirmed it."));
}

void IdleHolds::refuse(const QString& id, const QString& error)
{
    qCWarning(lcIdleHolds) << "a hold of the idle time ended:" << error;
    (void)remove(id, error);
}

bool IdleHolds::remove(const QString& id, const QString& error)
{
    const auto found = std::ranges::find_if(m_entries, [&id](const auto& entry) {
        return entry->hold.id == id;
    });
    if (found == m_entries.end()) {
        return false;
    }
    // A slot of the signals below can add and release holds. The timer that calls this belongs to the entry, so the
    // entry goes with the next pass of the event loop.
    const std::shared_ptr<Entry> entry = std::move(*found);
    m_entries.erase(found);
    entry->end.stop();
    entry->deadline.stop();
    QTimer::singleShot(0, this, [entry] { });
    releaseAtCompositor(*entry);
    const QPointer<IdleHolds> self(this);
    (void)m_idle->release(entry->cookie);
    if (entry->answer) {
        std::exchange(entry->answer, {})(std::unexpected(error));
    }
    if (self) {
        Q_EMIT changed();
    }
    return true;
}

void IdleHolds::confirm(Entry& entry)
{
    entry.deadline.stop();
    if (entry.answer) {
        std::exchange(entry.answer, {})(entry.hold.id);
    }
}

void IdleHolds::releaseAtCompositor(Entry& entry)
{
    entry.request = 0;
    if (const QString id = std::exchange(entry.phosphorId, {}); !id.isEmpty()) {
        m_phosphor.release(id);
    }
    if (const quint32 cookie = std::exchange(entry.screenSaverCookie, 0); cookie != 0) {
        uninhibitScreenSaver(m_bus, cookie);
    }
}

void IdleHolds::compositorChanged()
{
    for (const Hold& hold : holds()) {
        if (Entry* entry = find(hold.id)) {
            // The hold ended with the last connection.
            entry->phosphorId.clear();
            askCompositor(*entry);
        }
    }
}

void IdleHolds::askCompositor(Entry& entry)
{
    entry.request = ++m_lastRequest;
    if (m_phosphor.isConnected && m_phosphor.isConnected()) {
        askPhosphor(entry);
    } else if (!m_phosphor.isCompositor || !m_phosphor.isCompositor()) {
        // The timers of the shell are the main ones here, so nothing waits for this answer.
        if (entry.screenSaverCookie == 0) {
            askScreenSaver(entry);
        }
        confirm(entry);
    }
}

void IdleHolds::askPhosphor(Entry& entry)
{
    const QPointer<IdleHolds> self(this);
    m_phosphor.inhibit(reasonOf(entry.hold),
                       [self, id = entry.hold.id, request = entry.request,
                        release = m_phosphor.release](const std::expected<QString, QString>& done) {
                           Entry* entry = self ? self->find(id) : nullptr;
                           if (!entry || entry->request != request) {
                               if (done) {
                                   release(*done);
                               }
                               return;
                           }
                           if (!done && entry->hold.source == Source::Portal) {
                               // The app has its answer already, so the hold stays for the timers of the shell.
                               // The next connection asks again.
                               qCWarning(lcIdleHolds) << "Phosphor refused the hold of an app:" << done.error();
                               return;
                           }
                           if (!done) {
                               self->refuse(id, done.error());
                               return;
                           }
                           // The one of org.freedesktop.ScreenSaver is from the time before Phosphor.
                           self->releaseAtCompositor(*entry);
                           entry->phosphorId = *done;
                           self->confirm(*entry);
                       });
}

void IdleHolds::askScreenSaver(Entry& entry)
{
    if (!m_bus.isConnected()) {
        // The watcher below never finishes without a bus.
        return;
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(kScreenSaverService), QString::fromLatin1(kScreenSaverObjectPath),
        QString::fromLatin1(kScreenSaverInterface), QStringLiteral("Inhibit"));
    call << QStringLiteral("lambent") << reasonOf(entry.hold);
    // The answer can come after the end of the hold, so nothing here owns the watcher.
    auto* const watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call));
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
                     [self = QPointer<IdleHolds>(this), bus = m_bus, id = entry.hold.id,
                      request = entry.request](QDBusPendingCallWatcher* done) {
                         done->deleteLater();
                         const QDBusPendingReply<quint32> reply = *done;
                         const quint32 cookie = reply.isError() ? 0 : reply.value();
                         if (cookie == 0) {
                             return;
                         }
                         Entry* const entry = self ? self->find(id) : nullptr;
                         if (entry && entry->request == request) {
                             entry->screenSaverCookie = cookie;
                         } else {
                             uninhibitScreenSaver(bus, cookie);
                         }
                     });
}

} // namespace PhosphorShellApp
