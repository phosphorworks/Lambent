// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/PanelIpcTargets.h"

#include "NotificationController.h"
#include "PickerController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QJsonArray>

#include <algorithm>
#include <array>
#include <expected>
#include <limits>
#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

/// A panel, and the ID that its drawer has in the scene.
struct Panel
{
    QLatin1StringView id;
    QLatin1StringView drawer;
};

constexpr QLatin1StringView kAppearance("appearance");
constexpr QLatin1StringView kQuickSettings("quick-settings");
constexpr QLatin1StringView kStatus("status");

constexpr std::array kPanels{
    Panel{kQuickSettings, QLatin1StringView("controlcenter")},
    Panel{QLatin1StringView("power"), QLatin1StringView("power")},
    Panel{kStatus, QLatin1StringView("status-icons")},
    Panel{QLatin1StringView("whats-new"), QLatin1StringView("whats-new")},
    Panel{QLatin1StringView("notifications"), QLatin1StringView("notification")},
    // Not a drawer: PickerController has the window.
    Panel{kAppearance, QLatin1StringView()},
};

QString drawerOf(const QString& id)
{
    const auto* panel = std::ranges::find(kPanels, id, &Panel::id);
    return panel == kPanels.end() ? QString() : QString(panel->drawer);
}

QJsonArray panelIds()
{
    QJsonArray ids;
    for (const Panel& panel : kPanels) {
        ids.append(QString(panel.id));
    }
    return ids;
}

QList<IpcErrorInfo> surfaceErrors()
{
    return {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::DialogOpen),
             .description = QStringLiteral("A dialog is open.")},
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoOutput),
             .description = QStringLiteral("No monitor has the name.")},
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
             .description = QStringLiteral("The shell shows no surfaces now.")}};
}

IpcArgumentInfo outputArgument()
{
    return {.name = QStringLiteral("output"),
            .description = QStringLiteral("The name of the monitor. An empty text is the focused one."),
            .defaultValue = QString()};
}

IpcFunctionInfo opens(const QString& name, const QString& description, const QList<IpcArgumentInfo>& arguments = {})
{
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .description = description,
            .arguments = arguments + QList<IpcArgumentInfo>{outputArgument()},
            .errors = surfaceErrors()};
}

IpcFunctionInfo opensPanel(const QString& name, const QString& description)
{
    return opens(
        name, description,
        {{.name = QStringLiteral("id"), .description = QStringLiteral("The panel."), .allowedValues = panelIds()},
         {.name = QStringLiteral("page"),
          .description = QStringLiteral("The page of the panel. An empty text is the first one. quick-settings has the "
                                        "pages %1. status has settings, overflow and the ID of each status icon.")
                             .arg(PanelsIpcTarget::quickSettingsPages().join(QLatin1String(", "))),
          .defaultValue = QString()}});
}

/// What `options` of notifications.send can hold.
struct NotificationOptions
{
    QString icon;
    int urgency = 1;
    int timeout = -1;
    uint replacesId = 0;
};

const QStringList& urgencies()
{
    static const QStringList names{QStringLiteral("low"), QStringLiteral("normal"), QStringLiteral("critical")};
    return names;
}

std::expected<qint64, QString> wholeNumber(const QString& name, const QVariant& value, qint64 maximum)
{
    // JSON has one type for all numbers. A text or a boolean is no number.
    const int type = value.typeId();
    const bool isNumber = type == QMetaType::Double || type == QMetaType::LongLong || type == QMetaType::Int
        || type == QMetaType::ULongLong || type == QMetaType::UInt;
    const double number = isNumber ? value.toDouble() : -1;
    if (number < 0 || number > double(maximum) || number != double(qint64(number))) {
        return std::unexpected(QStringLiteral("%1 must be a whole number from 0 to %2.").arg(name).arg(maximum));
    }
    return qint64(number);
}

std::expected<NotificationOptions, QString> readOptions(const QVariantMap& options)
{
    NotificationOptions read;
    for (const auto& [name, value] : options.asKeyValueRange()) {
        if (name == QLatin1StringView("icon")) {
            if (value.typeId() != QMetaType::QString) {
                return std::unexpected(QStringLiteral("icon must be a text."));
            }
            read.icon = value.toString();
        } else if (name == QLatin1StringView("urgency")) {
            read.urgency = int(urgencies().indexOf(value.toString()));
            if (read.urgency < 0) {
                return std::unexpected(
                    QStringLiteral("urgency must be one of: %1.").arg(urgencies().join(QLatin1String(", "))));
            }
        } else if (name == QLatin1StringView("timeout")) {
            const auto timeout = wholeNumber(name, value, std::numeric_limits<int>::max());
            if (!timeout) {
                return std::unexpected(timeout.error());
            }
            read.timeout = int(*timeout);
        } else if (name == QLatin1StringView("replacesId")) {
            const auto id = wholeNumber(name, value, std::numeric_limits<uint>::max());
            if (!id) {
                return std::unexpected(id.error());
            }
            read.replacesId = uint(*id);
        } else {
            return std::unexpected(
                QStringLiteral("There is no option \"%1\". Use icon, urgency, timeout or replacesId.").arg(name));
        }
    }
    return read;
}

} // namespace

LauncherIpcTarget::LauncherIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("launcher"),
          {opens(QStringLiteral("show"), QStringLiteral("Opens the launcher.")),
           opens(QStringLiteral("open"), QStringLiteral("Opens the launcher with a search."),
                 {{.name = QStringLiteral("query"),
                   .description = QStringLiteral("The text of the search."),
                   .defaultValue = QString()},
                  {.name = QStringLiteral("filter"),
                   .description = QStringLiteral(
                       "The kind of result that the launcher shows, such as emoji. An empty text is every kind."),
                   .defaultValue = QString()},
                  {.name = QStringLiteral("category"),
                   .description = QStringLiteral("The group of emoji to start with. An empty text is the recent ones."),
                   .defaultValue = QString()}}),
           opens(QStringLiteral("toggle"), QStringLiteral("Opens the launcher, or closes it when it is open.")),
           {.name = QStringLiteral("hide"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("Closes the launcher.")}})
{
}

void LauncherIpcTarget::show(const QString& output)
{
    if (acceptOutput(output)) {
        expectDone(context().scene->ask("showPanel", QStringLiteral("launcher"), QString(), output));
    }
}

void LauncherIpcTarget::open(const QString& query, const QString& filter, const QString& category,
                             const QString& output)
{
    if (acceptOutput(output)) {
        expectDone(context().scene->ask("openLauncher", query, filter, category, output));
    }
}

void LauncherIpcTarget::toggle(const QString& output)
{
    if (acceptOutput(output)) {
        expectDone(context().scene->ask("togglePanel", QStringLiteral("launcher"), QString(), output));
    }
}

void LauncherIpcTarget::hide()
{
    context().scene->ask("hidePanel", QStringLiteral("launcher"));
}

PanelsIpcTarget::PanelsIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("panels"),
          {opensPanel(QStringLiteral("show"), QStringLiteral("Opens a panel. A panel that is open stays open.")),
           opensPanel(QStringLiteral("toggle"),
                      QStringLiteral("Opens a panel, or closes it when it is open. An open panel on another monitor or "
                                     "with another page changes to the one that the call names.")),
           {.name = QStringLiteral("hide"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("Closes a panel. notifications also closes each popup. With changes that "
                                          "are not saved, Appearance asks the user first."),
            .arguments = {
                {.name = QStringLiteral("id"),
                 .description = QStringLiteral("The panel. An empty text is the open panel of the bar and Appearance."),
                 .defaultValue = QString(),
                 .allowedValues = [] {
                     QJsonArray ids = panelIds();
                     ids.append(QString());
                     return ids;
                 }()}}}})
{
}

const QStringList& PanelsIpcTarget::quickSettingsPages()
{
    static const QStringList pages{
        QStringLiteral("network"),    QStringLiteral("bluetooth"),  QStringLiteral("audio"),
        QStringLiteral("microphone"), QStringLiteral("nightlight"), QStringLiteral("power"),
        QStringLiteral("airplane"),   QStringLiteral("darkmode"),   QStringLiteral("wallpaper"),
        QStringLiteral("battery"),
    };
    return pages;
}

void PanelsIpcTarget::show(const QString& id, const QString& page, const QString& output)
{
    open(Action::Show, id, page, output);
}

void PanelsIpcTarget::toggle(const QString& id, const QString& page, const QString& output)
{
    open(Action::Toggle, id, page, output);
}

void PanelsIpcTarget::hide(const QString& id)
{
    if (!acceptArgument(QLatin1StringView("hide"), QLatin1StringView("id"), id)) {
        return;
    }
    if (id != kAppearance) {
        // An empty ID is every drawer that the user opened.
        context().scene->ask("hidePanel", drawerOf(id));
    }
    if (id.isEmpty() || id == kAppearance) {
        context().picker->requestClose();
    }
}

void PanelsIpcTarget::open(Action action, const QString& id, const QString& page, const QString& output)
{
    const QLatin1StringView function(action == Action::Show ? "show" : "toggle");
    if (!acceptArgument(function, QLatin1StringView("id"), id)) {
        return;
    }
    const QString pageArgument = QStringLiteral("page");
    if (!page.isEmpty() && id != kStatus) {
        if (id != kQuickSettings) {
            refuseArgument(pageArgument, QStringLiteral("The panel %1 has no pages.").arg(id));
            return;
        }
        if (!quickSettingsPages().contains(page)) {
            refuseArgument(pageArgument,
                           QStringLiteral("quick-settings has no page \"%1\". Use one of: %2.")
                               .arg(page, quickSettingsPages().join(QLatin1String(", "))));
            return;
        }
    }
    if (!acceptOutput(output)) {
        return;
    }
    if (id == kAppearance) {
        openAppearance(action, output);
        return;
    }
    const std::optional<bool> done =
        context().scene->ask(action == Action::Show ? "showPanel" : "togglePanel", drawerOf(id), page, output);
    // The scene knows the status icons, so it is the one that refuses a page.
    if (done == false && id == kStatus && !page.isEmpty()) {
        if (!dialogBlocks()) {
            refuseArgument(pageArgument, QStringLiteral("No status icon has the ID \"%1\".").arg(page));
        }
        return;
    }
    expectDone(done);
}

void PanelsIpcTarget::openAppearance(Action action, const QString& output)
{
    if (sceneMissing()) {
        return;
    }
    context().scene->ask("closeDrawer");
    auto* picker = context().picker;
    if (action == Action::Show ? picker->show(output) : picker->toggle(output)) {
        return;
    }
    const QString error = context().appearance->error();
    fail(PhosphorIpc::ErrorCode::Unavailable,
         picker->screens().isEmpty() || error.isEmpty() ? QStringLiteral("No display is available for Appearance.")
                                                        : error);
}

NotificationsIpcTarget::NotificationsIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("notifications"),
          {{.name = QStringLiteral("send"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("Sends a notification."),
            .arguments = {{.name = QStringLiteral("summary"), .description = QStringLiteral("The title.")},
                          {.name = QStringLiteral("body"),
                           .description = QStringLiteral("The text below the title, or an empty text.")},
                          {.name = QStringLiteral("options"),
                           .description = QStringLiteral(
                               "icon is the name or the path of an icon. urgency is low, normal or critical. timeout "
                               "is the time of the popup in milliseconds, and 0 is no limit. replacesId is the ID of "
                               "the notification that this one replaces."),
                           .defaultValue = QJsonObject()}},
            .result = {.description = QStringLiteral("id is the ID of the notification.")}}})
{
}

QJsonObject NotificationsIpcTarget::send(const QString& summary, const QString& body, const QVariantMap& options)
{
    const auto read = readOptions(options);
    if (!read) {
        refuseArgument(QStringLiteral("options"), read.error());
        return {};
    }
    const uint id = context().notifications->sendWithOptions(summary, body, read->icon, read->urgency, read->replacesId,
                                                             read->timeout);
    return {{QStringLiteral("id"), qint64(id)}};
}

} // namespace PhosphorShellApp
