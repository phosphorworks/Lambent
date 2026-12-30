// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "trayapps.h"

#include <PhosphorServiceSni/SniStore.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>

#include <algorithm>
#include <memory>
#include <utility>

namespace Lambent::ControlModule {

namespace {

const QString kWatcher = QStringLiteral("org.kde.StatusNotifierWatcher");
const QString kWatcherPath = QStringLiteral("/StatusNotifierWatcher");
const QString kItem = QStringLiteral("org.kde.StatusNotifierItem");
const QString kProperties = QStringLiteral("org.freedesktop.DBus.Properties");
// The shell waits as long for an app that does not answer.
constexpr int kTimeoutMs = 2000;

/// The store refuses a complete list with a key that it does not take, so the page has no row for such an app.
[[nodiscard]] bool isValidKey(const QString& key)
{
    return !key.isEmpty()
        && PhosphorTheme::AppearanceStore::checkSetting(QStringLiteral("trayOrder"), QVariantList{key}).has_value();
}

} // namespace

TrayApps::TrayApps(const QDBusConnection& bus, QObject* parent)
    : QObject(parent)
    , m_bus(bus)
{
    auto* const services = new QDBusServiceWatcher(kWatcher, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(services, &QDBusServiceWatcher::serviceOwnerChanged, this, [this] {
        refresh({});
    });
    for (const QString& signal :
         {QStringLiteral("StatusNotifierItemRegistered"), QStringLiteral("StatusNotifierItemUnregistered")}) {
        m_bus.connect(kWatcher, kWatcherPath, kWatcher, signal, this, SLOT(refresh(QString)));
    }
    refresh({});
}

const QList<TrayApps::App>& TrayApps::apps() const
{
    return m_apps;
}

void TrayApps::refresh(const QString&)
{
    const int read = ++m_read;
    QDBusMessage call = QDBusMessage::createMethodCall(kWatcher, kWatcherPath, kProperties, QStringLiteral("Get"));
    call << kWatcher << QStringLiteral("RegisteredStatusNotifierItems");
    // A tray that is not there stays away: a read must not start a program.
    call.setAutoStartService(false);
    auto* const watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, kTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, read] {
        watcher->deleteLater();
        if (read != m_read) {
            return;
        }
        const QDBusPendingReply<QVariant> reply = *watcher;
        readItems(reply.isError() ? QStringList() : reply.value().toStringList());
    });
}

void TrayApps::readItems(const QStringList& items)
{
    struct Round
    {
        QList<App> apps;
        qsizetype open = 0;
    };
    const auto round = std::make_shared<Round>();
    round->apps.resize(items.size());
    round->open = items.size();
    if (items.isEmpty()) {
        take({});
        return;
    }
    const int read = m_read;
    for (qsizetype i = 0; i < items.size(); ++i) {
        // The name of the service, then the path.
        const qsizetype slash = items.at(i).indexOf(u'/');
        const QString service = items.at(i).first(slash < 0 ? items.at(i).size() : slash);
        const QString path = slash < 0 ? QStringLiteral("/StatusNotifierItem") : items.at(i).sliced(slash);
        QDBusMessage call = QDBusMessage::createMethodCall(service, path, kProperties, QStringLiteral("GetAll"));
        call << kItem;
        call.setAutoStartService(false);
        auto* const watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, kTimeoutMs), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, read, round, i, path] {
            watcher->deleteLater();
            if (read != m_read) {
                return;
            }
            const QDBusPendingReply<QVariantMap> reply = *watcher;
            if (!reply.isError()) {
                const QString id = reply.value().value(QStringLiteral("Id")).toString();
                const QString title = reply.value().value(QStringLiteral("Title")).toString();
                round->apps[i] = {PhosphorServiceSni::TrayPolicyTable::makePreferenceKey(id, title, path),
                                  title.trimmed().isEmpty() ? id.trimmed() : title.trimmed()};
            }
            if (--round->open == 0) {
                take(std::move(round->apps));
            }
        });
    }
}

void TrayApps::take(QList<App> apps)
{
    QList<App> next;
    for (App& app : apps) {
        // An item with no answer has no key.
        if (isValidKey(app.key) && !std::ranges::contains(next, app.key, &App::key)) {
            next.append(std::move(app));
        }
    }
    if (next != m_apps) {
        m_apps = std::move(next);
        Q_EMIT changed();
    }
}

} // namespace Lambent::ControlModule
