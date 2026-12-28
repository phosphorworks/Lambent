// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/TrayIpcTargets.h"

#include "LauncherController.h"
#include "PhosphorLiveController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorServiceClipboard/ClipboardService.h>
#include <PhosphorServiceSni/StatusNotifierItem.h>
#include <PhosphorServiceSni/TrayItems.h>

#include <QPointer>

#include <algorithm>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorServiceSni::StatusNotifierItem;

namespace {

const QString kInstanceKey = QStringLiteral("instanceKey");

QList<IpcErrorInfo> openErrors()
{
    return {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::DialogOpen),
             .description = QStringLiteral("A dialog is open.")},
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
             .description = QStringLiteral("The shell shows no surfaces now.")}};
}

IpcArgumentInfo panelOutput()
{
    return {.name = QStringLiteral("output"),
            .description = QStringLiteral("The name of the monitor. An empty text is the focused one."),
            .defaultValue = QString()};
}

IpcErrorInfo noOutput()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoOutput),
            .description = QStringLiteral("No monitor has the name.")};
}

IpcArgumentInfo appKey()
{
    return {.name = QStringLiteral("key"), .description = QStringLiteral("The key of the app. list gives it.")};
}

IpcErrorInfo noTrayApp()
{
    return {.code = QString::fromLatin1(ShellErrorCode::NoTrayApp),
            .description = QStringLiteral("The tray has no app with the key.")};
}

StatusNotifierItem* trayItem(const PhosphorServiceSni::TrayItems* tray, const QString& key)
{
    const QVariantList items = tray ? tray->items() : QVariantList();
    const auto found = std::ranges::find_if(items, [&key](const QVariant& item) {
        return item.toMap().value(kInstanceKey).toString() == key;
    });
    return found == items.cend()
        ? nullptr
        : qobject_cast<StatusNotifierItem*>(found->toMap().value(QStringLiteral("item")).value<QObject*>());
}

/// While it lives, an app that the scene activates gets the token of a command and not that of a click. The item asks
/// for its token before the call of the scene returns.
class CommandTokens
{
    Q_DISABLE_COPY_MOVE(CommandTokens)
public:
    CommandTokens(StatusNotifierItem* item, PhosphorLiveController* compositor)
        : m_item(item)
    {
        if (m_item) {
            m_item->setActivationTokenSource([compositor](QWindow*, const QString& appId) {
                return compositor->requestCommandToken(appId);
            });
        }
    }
    ~CommandTokens()
    {
        if (m_item) {
            m_item->setActivationTokenSource({});
        }
    }

private:
    QPointer<StatusNotifierItem> m_item;
};

QString trayStatusName(int status)
{
    using Status = StatusNotifierItem::Status;
    switch (static_cast<Status>(status)) {
    case Status::Passive:
        return QStringLiteral("passive");
    case Status::NeedsAttention:
        return QStringLiteral("attention");
    case Status::Active:
        break;
    }
    return QStringLiteral("active");
}

} // namespace

TrayIpcTarget::TrayIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(
          context, QStringLiteral("tray"),
          {{.name = QStringLiteral("status"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("The number of background apps in the tray."),
            .result = {.fields = {{.name = QStringLiteral("count"),
                                   .description = QStringLiteral("The number of apps. It is 0 when the bar has no tray "
                                                                 "and its panel is closed."),
                                   .type = QStringLiteral("integer")}}}},
           {.name = QStringLiteral("list"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("The background apps in the order of the tray, also the ones that the user "
                                          "hides."),
            .result = {.type = QStringLiteral("array"),
                       .fields = {{.name = QStringLiteral("key"),
                                   .description = QStringLiteral("Names the app for activate and menu, until the app "
                                                                 "ends."),
                                   .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("title"), .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("status"),
                                   .description = QStringLiteral("active, passive or attention."),
                                   .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("hasMenu"),
                                   .description = QStringLiteral("The app sends a menu that the shell shows. Without "
                                                                 "it, menu asks the app to show its own."),
                                   .type = QStringLiteral("boolean")}}}},
           {.name = QStringLiteral("activate"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Activates an app, as a click on its icon does. An app that has only a menu "
                                          "opens it."),
            .arguments = {appKey()},
            .errors = QList<IpcErrorInfo>{noTrayApp()} + openErrors()},
           {.name = QStringLiteral("menu"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the menu of an app."),
            .arguments = {appKey(), panelOutput()},
            .errors = QList<IpcErrorInfo>{noTrayApp(), noOutput()} + openErrors()}},
          QStringLiteral("An app comes into the tray or leaves it."),
          QStringLiteral("The new state, as status gives it."),
          {{.name = QStringLiteral("listChanged"),
            .description = QStringLiteral("An app comes into the tray, leaves it, or has another place, title, status "
                                          "or menu. The event does not tell the app."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("count, the number of the apps.")}},
            .query = QStringLiteral("list")}})
{
    m_listEvent = makeEvent(
        &TrayIpcTarget::listChanged,
        [this] {
            return QJsonValue(list());
        },
        std::function([this] {
            return status();
        }));
    connect(context.scene, &ShellScene::trayChanged, this, [this] {
        follow();
        scheduleEvent();
        m_listEvent->schedule();
    });
    follow();
    rememberStatus();
}

void TrayIpcTarget::follow()
{
    disconnect(m_itemsChanged);
    if (const auto* tray = context().scene->tray()) {
        m_itemsChanged = connect(tray, &PhosphorServiceSni::TrayItems::itemsChanged, this, [this] {
            scheduleEvent();
            m_listEvent->schedule();
        });
    }
}

QJsonObject TrayIpcTarget::status() const
{
    const auto* tray = context().scene->tray();
    return {{QStringLiteral("count"), tray ? tray->items().size() : 0}};
}

QJsonArray TrayIpcTarget::list() const
{
    QJsonArray apps;
    const auto* tray = context().scene->tray();
    const QVariantList items = tray ? tray->items() : QVariantList();
    for (const QVariant& item : items) {
        const QVariantMap app = item.toMap();
        QString title;
        for (const char* name : {"title", "toolTipTitle", "itemId"}) {
            title = app.value(QLatin1StringView(name)).toString();
            if (!title.isEmpty()) {
                break;
            }
        }
        const QString menu = app.value(QStringLiteral("menuPath")).toString();
        apps.append(QJsonObject{{QStringLiteral("key"), app.value(kInstanceKey).toString()},
                                {QStringLiteral("title"), title},
                                {QStringLiteral("status"), trayStatusName(app.value(QStringLiteral("status")).toInt())},
                                {QStringLiteral("hasMenu"), !menu.isEmpty() && menu != QLatin1StringView("/")}});
    }
    return apps;
}

bool TrayIpcTarget::appMissing(const QString& key)
{
    const auto* tray = context().scene->tray();
    const QVariantList items = tray ? tray->items() : QVariantList();
    const bool isFound = std::ranges::any_of(items, [&key](const QVariant& item) {
        return item.toMap().value(kInstanceKey).toString() == key;
    });
    if (!isFound || key.isEmpty()) {
        fail(ShellErrorCode::NoTrayApp, QStringLiteral("The tray has no app \"%1\".").arg(key));
        return true;
    }
    return false;
}

void TrayIpcTarget::activate(const QString& key)
{
    if (!sceneMissing() && !appMissing(key)) {
        const CommandTokens tokens(trayItem(context().scene->tray(), key), context().compositor);
        expectDone(context().scene->ask("activateTrayApp", key));
    }
}

void TrayIpcTarget::menu(const QString& key, const QString& output)
{
    if (!sceneMissing() && acceptOutput(output) && !appMissing(key)) {
        const CommandTokens tokens(trayItem(context().scene->tray(), key), context().compositor);
        expectDone(context().scene->ask("showTrayMenu", key, output));
    }
}

ClipboardIpcTarget::ClipboardIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(
          context, QStringLiteral("clipboard"),
          {{.name = QStringLiteral("status"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("The size of the clipboard history. No function gives a text of it."),
            .result = {.fields = {{.name = QStringLiteral("count"),
                                   .description =
                                       QStringLiteral("The number of entries. A text that a password manager "
                                                      "marks is never one of them."),
                                   .type = QStringLiteral("integer")}}}},
           {.name = QStringLiteral("show"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the clipboard history in the launcher."),
            .arguments = {panelOutput()},
            .errors = QList<IpcErrorInfo>{noOutput()} + openErrors()},
           {.name = QStringLiteral("clear"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Removes each entry of the clipboard history. This cannot be undone. The "
                                          "text that was copied last can still be pasted."),
            .arguments = {{.name = QStringLiteral("confirm"),
                           .description = QStringLiteral("Must be true."),
                           .defaultValue = false}},
            .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotConfirmed),
                        .description = QStringLiteral("confirm is not true.")},
                       {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                        .description = QStringLiteral("The files of the history were not cleared.")}},
            .effect = IpcEffect::Saved}},
          QStringLiteral("The clipboard history has another number of entries. No text of it is in the event."))
{
    connect(context.launcher->clipboard(), &PhosphorServiceClipboard::ClipboardService::countChanged, this,
            &ClipboardIpcTarget::scheduleEvent);
    rememberStatus();
}

QJsonObject ClipboardIpcTarget::status() const
{
    return {{QStringLiteral("count"), context().launcher->clipboard()->count()}};
}

void ClipboardIpcTarget::show(const QString& output)
{
    if (acceptOutput(output)) {
        expectDone(context().scene->ask("openLauncher", QString(), QStringLiteral("clipboard"), QString(), output));
    }
}

void ClipboardIpcTarget::clear(bool confirm)
{
    if (!confirm) {
        fail(PhosphorIpc::ErrorCode::NotConfirmed,
             QStringLiteral("This removes the clipboard history. Set confirm to true to do it."));
    } else if (!context().launcher->clipboard()->clear()) {
        fail(PhosphorIpc::ErrorCode::WriteFailed,
             QStringLiteral("The files of the clipboard history were not cleared."));
    }
}

} // namespace PhosphorShellApp
