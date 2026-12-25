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
    router->setFunctionInfo(QString::fromLatin1(kTargetName), {functionInfo()});
    router->setEventInfo(QString::fromLatin1(kTargetName), {eventInfo()});
    m_routers.append(router);
    return true;
}

PhosphorIpc::IpcFunctionInfo AppearanceIpcTarget::functionInfo()
{
    const QString text = QStringLiteral("string");
    const QString integer = QStringLiteral("integer");
    return {
        .name = QStringLiteral("get"),
        .lockClass = PhosphorIpc::IpcLockClass::Allowed,
        .description = QStringLiteral("Gives the saved appearance that other programs follow."),
        .result = {
            .description = QStringLiteral("The appearance, or an empty object when the shell publishes none."),
            .fields = {
                {.name = QStringLiteral("version"),
                 .description = QStringLiteral("The version of the format, 1."),
                 .type = integer},
                {.name = QStringLiteral("mode"), .description = QStringLiteral("dark or light."), .type = text},
                {.name = QStringLiteral("roles"),
                 .description = QStringLiteral("The colors by name, as #aarrggbb."),
                 .type = QStringLiteral("object")},
                {.name = QStringLiteral("focusStop"),
                 .description = QStringLiteral("The brand color of the focus, from 0 to 3, or -1 for the primary one."),
                 .type = integer},
                {.name = QStringLiteral("uiFont"),
                 .description = QStringLiteral("The font family of the interface."),
                 .type = text},
                {.name = QStringLiteral("textScale"),
                 .description = QStringLiteral("The size of the text."),
                 .type = integer,
                 .unit = QStringLiteral("%")},
                {.name = QStringLiteral("cornerRadius"),
                 .description = QStringLiteral("The radius of the corners."),
                 .type = integer,
                 .unit = QStringLiteral("px")},
                {.name = QStringLiteral("density"),
                 .description = QStringLiteral("comfortable or compact."),
                 .type = text},
                {.name = QStringLiteral("animations"),
                 .description = QStringLiteral("The animations are on."),
                 .type = QStringLiteral("boolean")},
            }}};
}

PhosphorIpc::IpcEventInfo AppearanceIpcTarget::eventInfo()
{
    return {.name = QString::fromLatin1(kChangedEvent),
            .description = QStringLiteral("The appearance that other programs follow changed."),
            .arguments = {{.name = QStringLiteral("appearance"),
                           .description = QStringLiteral("The new appearance, as get gives it.")}},
            .query = QStringLiteral("get")};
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
