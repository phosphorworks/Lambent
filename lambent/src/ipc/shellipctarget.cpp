// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/ShellIpcTarget.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorPopout/PopoutController.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QScreen>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

ShellIpcTarget::ShellIpcTarget(const ShellIpcContext& context, const QString& name,
                               QList<PhosphorIpc::IpcFunctionInfo> functions, QList<PhosphorIpc::IpcEventInfo> events)
    : m_context(context)
    , m_name(name)
    , m_functions(std::move(functions))
    , m_events(std::move(events))
{
}

QJsonValue utcOrNull(const QDateTime& time)
{
    return time.isValid() ? QJsonValue(time.toUTC().toString(Qt::ISODate)) : QJsonValue(QJsonValue::Null);
}

ShellIpcTarget::~ShellIpcTarget()
{
    if (m_router) {
        m_router->unregisterTarget(m_name, this);
    }
}

bool ShellIpcTarget::attach(PhosphorIpc::IpcRouter* router)
{
    if (!router || m_router || !router->registerTarget(m_name, this)) {
        return false;
    }
    m_router = router;
    router->setFunctionInfo(m_name, m_functions);
    router->setEventInfo(m_name, m_events);
    return true;
}

PhosphorIpc::IpcRouter* ShellIpcTarget::router() const
{
    return m_router;
}

void ShellIpcTarget::fail(const char* code, const QString& message, const QJsonObject& detail)
{
    sendErrorReply(QString::fromLatin1(code), message, detail);
}

void ShellIpcTarget::refuseArgument(const QString& argument, const QString& message)
{
    fail(PhosphorIpc::ErrorCode::InvalidArg, message,
         {{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), argument}});
}

bool ShellIpcTarget::acceptArgument(QLatin1StringView function, QLatin1StringView argument, const QJsonValue& value)
{
    const auto info = std::ranges::find(m_functions, function, &PhosphorIpc::IpcFunctionInfo::name);
    Q_ASSERT(info != m_functions.cend());
    const auto rule = std::ranges::find(info->arguments, argument, &PhosphorIpc::IpcArgumentInfo::name);
    Q_ASSERT(rule != info->arguments.cend());
    if (!rule->allowedValues.isEmpty() && !rule->allowedValues.contains(value)) {
        QStringList names;
        for (const auto& allowed : rule->allowedValues) {
            names.append(allowed.toString());
        }
        refuseArgument(rule->name,
                       QStringLiteral("\"%1\" is not a value of %2. Use one of: %3.")
                           .arg(value.toString(), rule->name, names.join(QLatin1String(", "))));
        return false;
    }
    if (rule->minimum && rule->maximum && (value.toDouble() < *rule->minimum || value.toDouble() > *rule->maximum)) {
        refuseArgument(rule->name,
                       QStringLiteral("%1 is out of range for %2. Use a number from %3 to %4.")
                           .arg(value.toDouble())
                           .arg(rule->name)
                           .arg(*rule->minimum)
                           .arg(*rule->maximum));
        return false;
    }
    return true;
}

bool ShellIpcTarget::sceneMissing()
{
    if (m_context.scene->hasScene()) {
        return false;
    }
    expectDone(std::nullopt);
    return true;
}

bool ShellIpcTarget::dialogBlocks(const QString& own)
{
    if (!m_context.popouts->isModalActive() || (!own.isEmpty() && m_context.popouts->isOpen(own))) {
        return false;
    }
    fail(PhosphorIpc::ErrorCode::DialogOpen, QStringLiteral("A dialog is open. Close it first."));
    return true;
}

void ShellIpcTarget::expectDone(std::optional<bool> done)
{
    if (!done) {
        fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("The shell shows no surfaces now."));
        return;
    }
    if (*done || dialogBlocks()) {
        return;
    }
    fail(PhosphorIpc::ErrorCode::CallFailed, QStringLiteral("The shell did not do this."));
}

bool ShellIpcTarget::acceptOutput(const QString& output)
{
    if (output.isEmpty()) {
        return true;
    }
    QStringList names;
    const QList<QScreen*> screens = m_context.screens->screens();
    for (const QScreen* screen : screens) {
        names.append(screen->name());
    }
    if (names.contains(output)) {
        return true;
    }
    fail(PhosphorIpc::ErrorCode::NoOutput,
         QStringLiteral("There is no monitor \"%1\". Use one of: %2.").arg(output, names.join(QLatin1String(", "))),
         {{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), QStringLiteral("output")}});
    return false;
}

bool ShellIpcTarget::appearanceBlocks()
{
    if (!m_context.appearance->editing()) {
        return false;
    }
    fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("Appearance is open. Save or discard its changes first."));
    return true;
}

void ShellIpcTarget::expectSaved(bool saved)
{
    if (saved) {
        return;
    }
    const QString error = m_context.appearance->error();
    fail(PhosphorIpc::ErrorCode::WriteFailed,
         error.isEmpty() ? QStringLiteral("The appearance settings were not saved.") : error);
}

} // namespace PhosphorShellApp
