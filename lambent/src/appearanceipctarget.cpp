// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppearanceIpcTarget.h"

#include "AppearancePublisher.h"

#include <PhosphorIpc/IpcRouter.h>

#include <QDir>
#include <QJsonArray>

#include <utility>

namespace PhosphorShellApp {
namespace {
QJsonObject payloadOf(const AppearancePublisher* publisher)
{
    if (!publisher || !publisher->snapshot()) {
        return {};
    }
    return Appearance::toJson(*publisher->snapshot());
}
}

AppearanceIpcTarget::AppearanceIpcTarget(AppearancePublisher* publisher, QObject* parent)
    : QObject(parent)
    , m_publisher(publisher)
    , m_payload(payloadOf(publisher))
{
    if (publisher) {
        connect(publisher, &AppearancePublisher::changed, this, &AppearanceIpcTarget::publish);
    }
}

AppearanceIpcTarget::~AppearanceIpcTarget()
{
    for (const auto& router : std::as_const(m_routers)) {
        if (router) {
            router->unregisterTarget(QString::fromLatin1(kTargetName), this);
        }
    }
}

QString AppearanceIpcTarget::socketPath()
{
    const QString path = PhosphorIpc::IpcRouter::socketPathForApp(QString::fromLatin1(kSocketAppName));
    return QDir::isAbsolutePath(path) ? path : QString();
}

bool AppearanceIpcTarget::attach(PhosphorIpc::IpcRouter* router)
{
    if (!router || m_routers.contains(router)) {
        return false;
    }
    if (!router->registerTarget(QString::fromLatin1(kTargetName), this)) {
        return false;
    }
    m_routers.append(router);
    return true;
}

QJsonObject AppearanceIpcTarget::get() const
{
    return m_payload;
}

void AppearanceIpcTarget::publish()
{
    // A change of the snapshot that is not on the wire (followsSystem)
    // sends no event.
    QJsonObject payload = payloadOf(m_publisher);
    if (payload == m_payload) {
        return;
    }
    m_payload = std::move(payload);
    Q_EMIT changed(m_payload);
    const QJsonArray arguments{m_payload};
    for (const auto& router : std::as_const(m_routers)) {
        if (router) {
            router->broadcastEvent(QString::fromLatin1(kTargetName), QString::fromLatin1(kChangedEvent), arguments);
        }
    }
}

} // namespace PhosphorShellApp
