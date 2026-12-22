// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "WindowGapController.h"

#include <PhosphorProtocol/ServiceConstants.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QScopedValueRollback>

#include <utility>

namespace PhosphorShellApp {
namespace {
namespace Service = PhosphorProtocol::Service;
const QString GapSetting = QStringLiteral("gap");

QDBusMessage settingsCall(const QString& service, const QString& method)
{
    auto call = QDBusMessage::createMethodCall(service, Service::ObjectPath, Service::Interface::Settings, method);
    // A shell on another compositor must not start a placement service.
    call.setAutoStartService(false);
    return call;
}
}
WindowGapController::WindowGapController(PhosphorTheme::AppearanceStore* store, QObject* parent)
    : WindowGapController(store, QDBusConnection::sessionBus(), Service::Name, parent)
{
}
WindowGapController::WindowGapController(PhosphorTheme::AppearanceStore* store, const QDBusConnection& bus,
                                         const QString& service, QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_bus(bus)
    , m_service(service)
    , m_gap(storeGap())
    , m_savedGap(m_gap)
    , m_editing(store && store->editing())
    , m_unreadable(store && store->unreadable())
{
    if (!store)
        return;
    connect(store, &PhosphorTheme::AppearanceStore::changed, this, &WindowGapController::storeChanged);
    // The store tells its new values first and clears its error after that.
    // So a change that comes later is one of the user. A file that is gone, or
    // that has the values of the store, gives only this signal.
    connect(store, &PhosphorTheme::AppearanceStore::errorChanged, this, [this] {
        const bool recovered = m_unreadable && !m_store->unreadable();
        m_unreadable = m_store->unreadable();
        if (recovered)
            adopt();
    });
    m_bus.connect(m_service, Service::ObjectPath, Service::Interface::Settings, QStringLiteral("settingsChanged"), this,
                  SLOT(read()));
    auto* watcher = new QDBusServiceWatcher(m_service, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString&, const QString&, const QString& owner) {
                if (!owner.isEmpty()) {
                    read();
                    return;
                }
                ++m_generation;
                m_reading = false;
                compositorAway();
            });
    read();
}
int WindowGapController::storeGap() const
{
    return m_store ? m_store->values().value(GapSetting).toInt() : 0;
}
void WindowGapController::setAvailable(bool available)
{
    if (m_available == available)
        return;
    m_available = available;
    Q_EMIT availableChanged();
}
void WindowGapController::compositorAway()
{
    m_resend = m_resend || m_draftSent;
    setAvailable(false);
}
void WindowGapController::storeChanged()
{
    const int gap = storeGap();
    const bool ended = m_editing && !m_store->editing();
    m_editing = m_store->editing();
    if (!m_store->dirty())
        m_savedGap = gap;
    if (m_unreadable && !m_store->unreadable()) {
        // The values of a file that is readable again, not a change of the
        // user. As at the start, the compositor has the word.
        m_unreadable = false;
        m_gap = gap;
        adopt();
    } else if (gap != m_gap) {
        m_gap = gap;
        if (!m_adopting && m_available)
            send(gap);
    } else if (ended) {
        // The answer brings a value of another program that came during the
        // preview, and shows that the compositor holds no draft.
        read();
    }
}
void WindowGapController::dropDraft()
{
    // A pending resend goes out now: the answer to a read can come too late.
    const bool pending = std::exchange(m_resend, false);
    if (pending || (m_editing && m_available && m_gap != m_savedGap))
        send(m_savedGap);
}
void WindowGapController::send(int gap)
{
    m_draftSent = m_draftSent || m_editing;
    auto call = settingsCall(m_service, QStringLiteral("setSetting"));
    call << QString(Service::SettingProperty::InnerGap) << QVariant::fromValue(QDBusVariant(gap));
    m_bus.asyncCall(call);
    // The bus keeps the order, so this read gives the value that the
    // compositor took, or the old value when it refused.
    read();
}
void WindowGapController::read()
{
    const auto generation = ++m_generation;
    m_reading = true;
    auto call = settingsCall(m_service, QStringLiteral("getSetting"));
    call << QString(Service::SettingProperty::InnerGap);
    auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, generation](QDBusPendingCallWatcher* finished) {
        finished->deleteLater();
        if (generation != m_generation)
            return;
        const QDBusPendingReply<QDBusVariant> reply = *finished;
        const auto error = reply.error().type();
        if (error == QDBusError::NoReply || error == QDBusError::Timeout || error == QDBusError::TimedOut) {
            // A busy compositor still has the value.
            read();
            return;
        }
        m_reading = false;
        bool number = false;
        const int gap = reply.isError() ? 0 : reply.value().variant().toInt(&number);
        if (!number) {
            compositorAway();
            return;
        }
        m_compositorGap = gap;
        setAvailable(true);
        if (std::exchange(m_resend, false) && m_compositorGap != m_gap) {
            send(m_gap);
            return;
        }
        m_draftSent = m_editing && m_draftSent;
        adopt();
    });
}
void WindowGapController::adopt()
{
    // While a preview is open, the setting is the draft of the user. While
    // the store cannot read its file, its values are not the user's.
    if (!m_store || !m_available || m_reading || m_store->editing() || m_store->unreadable()
        || m_compositorGap == storeGap())
        return;
    QScopedValueRollback guard(m_adopting, true);
    m_store->setValue(GapSetting, m_compositorGap);
}
}
