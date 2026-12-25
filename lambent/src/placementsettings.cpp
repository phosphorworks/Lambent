// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PlacementSettings.h"

#include <PhosphorIpc/IpcClient.h>
#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>

#include <QJsonArray>
#include <QLoggingCategory>
#include <QPointer>

#include <utility>

Q_LOGGING_CATEGORY(lcPlacementSettings, "lambent.placementsettings", QtWarningMsg)

namespace PhosphorShellApp {
namespace {
const QString Target = QStringLiteral("settings");
const QString Changed = QStringLiteral("changed");
const QString StatusTarget = QStringLiteral("placement");
const QString StatusChanged = QStringLiteral("statusChanged");
}
PlacementSettings::PlacementSettings(const QString& socketPath, QObject* parent)
    : QObject(parent)
    , m_client(socketPath)
{
    using PhosphorIpc::IpcReconnectingClient;
    m_client.subscribe(Target, Changed);
    m_client.subscribe(StatusTarget, StatusChanged);
    connect(&m_client, &IpcReconnectingClient::ready, this, &PlacementSettings::ready);
    connect(&m_client, &IpcReconnectingClient::disconnected, this, &PlacementSettings::lost);
    connect(&m_client, &IpcReconnectingClient::eventReceived, this,
            [this](const QString& target, const QString&, const QJsonArray& args) {
                const QJsonObject event = args.at(0).toObject();
                if (target == Target) {
                    Q_EMIT changed(event.value(QLatin1StringView("keys")).toVariant().toStringList());
                    return;
                }
                const bool isLocked = event.value(QLatin1StringView("locked")).toBool();
                if (std::exchange(m_isLocked, isLocked) && !isLocked)
                    Q_EMIT unlocked();
            });
}
bool PlacementSettings::isTimeout(const PhosphorIpc::IpcReply& reply)
{
    return reply.fromClient && reply.errorCode == QLatin1StringView(PhosphorIpc::ClientErrorCode::Timeout);
}
bool PlacementSettings::isBusy(const PhosphorIpc::IpcReply& reply)
{
    return !reply.fromClient && reply.errorCode == QLatin1StringView(PhosphorIpc::ErrorCode::Busy);
}
bool PlacementSettings::isForLater(const PhosphorIpc::IpcReply& reply)
{
    using namespace PhosphorIpc;
    return reply.fromClient || reply.errorCode == QLatin1StringView(ErrorCode::SessionLocked)
        || reply.errorCode == QLatin1StringView(ErrorCode::Unavailable)
        || reply.errorCode == QLatin1StringView(ErrorCode::NoSuchTarget);
}
QString PlacementSettings::defaultSocketPath()
{
    return PhosphorIpc::IpcRouter::displaySocketPathForApp(QStringLiteral("phosphor-placement"));
}
void PlacementSettings::start()
{
    m_client.start();
}
void PlacementSettings::get(const QObject* context, const QStringList& keys, Callback callback)
{
    // The outer array has the arguments. Braces alone would give the keys as the arguments.
    call(context, QStringLiteral("get"), QJsonArray{QJsonArray::fromStringList(keys)}, std::move(callback));
}
void PlacementSettings::set(const QObject* context, const QJsonObject& values, Callback callback)
{
    call(context, QStringLiteral("set"), {values}, std::move(callback));
}
void PlacementSettings::preview(const QObject* context, const QJsonObject& values, Callback callback)
{
    call(context, QStringLiteral("preview"), {values}, std::move(callback));
}
void PlacementSettings::endPreview(const QObject* context, Callback callback)
{
    call(context, QStringLiteral("endPreview"), {}, std::move(callback));
}
void PlacementSettings::call(const QObject* context, const QString& function, const QJsonArray& args, Callback callback)
{
    m_client.call(Target, function, args,
                  [this, context = QPointer<const QObject>(context), function,
                   callback = std::move(callback)](const PhosphorIpc::IpcReply& reply) {
                      if (reply.isError())
                          qCDebug(lcPlacementSettings) << function << reply.errorCode << reply.errorMessage;
                      // A shell that connects while the session is locked gets no event of the lock.
                      if (reply.errorCode == QLatin1StringView(PhosphorIpc::ErrorCode::SessionLocked))
                          m_isLocked = true;
                      if (context)
                          callback(reply);
                  });
}
}
