// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/NotificationsIpcTarget.h"

#include "NotificationController.h"
#include "PhosphorLiveController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorShellNotifications/NotificationRulesModel.h>

#include <QDateTime>
#include <QFileInfo>
#include <QTimer>

#include <algorithm>
#include <expected>
#include <limits>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcResultField;
using PhosphorShellNotifications::NotificationRulesModel;

namespace {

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
                return std::unexpected(QStringLiteral("icon must be text."));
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

IpcErrorInfo unknownNotification()
{
    return {.code = QString::fromLatin1(ShellErrorCode::NoNotification),
            .description = QStringLiteral("The list has no notification with the ID, or it is empty.")};
}

IpcErrorInfo writeFailed()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
            .description = QStringLiteral("The change was not saved, and nothing changed.")};
}

IpcArgumentInfo idArgument()
{
    return {.name = QStringLiteral("id"),
            .description = QStringLiteral("The ID of the notification."),
            .minimum = 1,
            .maximum = std::numeric_limits<int>::max()};
}

QList<IpcResultField> statusFields()
{
    const QString integer = QStringLiteral("integer");
    const QString boolean = QStringLiteral("boolean");
    return {{.name = QStringLiteral("count"), .type = integer},
            {.name = QStringLiteral("unread"), .type = integer},
            {.name = QStringLiteral("doNotDisturb"), .type = boolean},
            {.name = QStringLiteral("doNotDisturbUntil"),
             .description = QStringLiteral("The end in UTC, as ISO 8601. null when it is off or has no end."),
             .type = QStringLiteral("string")},
            {.name = QStringLiteral("canUndo"),
             .description = QStringLiteral("undoClear can bring notifications back."),
             .type = boolean}};
}

QList<IpcResultField> ruleFields()
{
    return {{.name = QStringLiteral("app"),
             .description = QStringLiteral("The ID of the app."),
             .type = QStringLiteral("string")},
            {.name = QStringLiteral("name"), .type = QStringLiteral("string")},
            {.name = QStringLiteral("suppress"),
             .description = QStringLiteral("The app shows no popup."),
             .type = QStringLiteral("boolean")},
            {.name = QStringLiteral("timeout"),
             .description = QStringLiteral("The time of the popup. -1 is the time of the app, and 0 is no limit."),
             .type = QStringLiteral("integer"),
             .unit = QStringLiteral("ms")}};
}

QList<IpcFunctionInfo> functions()
{
    const auto refused = IpcLockClass::Refused;
    const auto allowed = IpcLockClass::Allowed;
    const QString state = QStringLiteral("The new state.");
    return {
        {.name = QStringLiteral("send"),
         .lockClass = allowed,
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
         .result = {.description = QStringLiteral("id is the ID of the notification.")}},
        {.name = QStringLiteral("status"),
         .lockClass = allowed,
         .description = QStringLiteral("The number of notifications in the list, and do not disturb."),
         .result = {.fields = statusFields()}},
        {.name = QStringLiteral("list"),
         .lockClass = refused,
         .description = QStringLiteral("The notifications in the list. The newest one is first."),
         .arguments = {{.name = QStringLiteral("limit"),
                        .description = QStringLiteral("The maximum number of notifications."),
                        .defaultValue = 20,
                        .minimum = 1,
                        .maximum = 50}},
         .result = {.fields = {{.name = QStringLiteral("id"), .type = QStringLiteral("integer")},
                               {.name = QStringLiteral("app"),
                                .description = QStringLiteral("The ID of the app for setRule."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("name"),
                                .description = QStringLiteral("The name of the app."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("summary"), .type = QStringLiteral("string")},
                               {.name = QStringLiteral("body"), .type = QStringLiteral("string")},
                               {.name = QStringLiteral("time"),
                                .description = QStringLiteral("In UTC, as ISO 8601."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("urgency"),
                                .description = QStringLiteral("low, normal or critical."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("unread"), .type = QStringLiteral("boolean")},
                               {.name = QStringLiteral("actions"),
                                .description = QStringLiteral("key and label of each action. Empty when the app "
                                                              "waits for no answer anymore."),
                                .type = QStringLiteral("array")}}}},
        {.name = QStringLiteral("setDoNotDisturb"),
         .lockClass = refused,
         .description = QStringLiteral("Turns do not disturb on or off. A critical notification always shows."),
         .arguments = {{.name = QStringLiteral("enabled"), .description = QStringLiteral("true turns it on.")},
                       {.name = QStringLiteral("minutes"),
                        .description = QStringLiteral("It ends by itself after this time. 0 is no end."),
                        .defaultValue = 0,
                        .minimum = 0,
                        .maximum = NotificationController::kMaxDoNotDisturbMinutes,
                        .unit = QStringLiteral("min")}},
         .result = {.description = state, .fields = statusFields()},
         .errors = {writeFailed()},
         .effect = IpcEffect::Saved},
        {.name = QStringLiteral("toggleDoNotDisturb"),
         .lockClass = refused,
         .description = QStringLiteral("Turns do not disturb off, or on with no end."),
         .result = {.description = state, .fields = statusFields()},
         .errors = {writeFailed()},
         .effect = IpcEffect::Saved},
        {.name = QStringLiteral("dismiss"),
         .lockClass = refused,
         .description = QStringLiteral("Removes a notification from the list. undoClear brings it back."),
         .arguments = {idArgument()},
         .errors = {unknownNotification()}},
        {.name = QStringLiteral("dismissLatest"),
         .lockClass = refused,
         .description = QStringLiteral("Removes the newest notification from the list. undoClear brings it back."),
         .result = {.fields = {{.name = QStringLiteral("id"), .type = QStringLiteral("integer")}}},
         .errors = {unknownNotification()}},
        {.name = QStringLiteral("markAllRead"),
         .lockClass = refused,
         .description = QStringLiteral("Marks each notification as read.")},
        {.name = QStringLiteral("clear"),
         .lockClass = refused,
         .description = QStringLiteral("Removes each notification from the list. undoClear brings them back.")},
        {.name = QStringLiteral("undoClear"),
         .lockClass = refused,
         .description = QStringLiteral("Brings back what the last clear or dismiss removed."),
         .errors = {{.code = QString::fromLatin1(ShellErrorCode::NoNotification),
                     .description = QStringLiteral("There is nothing to bring back.")}}},
        {.name = QStringLiteral("invoke"),
         .lockClass = refused,
         .description = QStringLiteral("Runs an action of a notification."),
         .arguments = {idArgument(),
                       {.name = QStringLiteral("action"),
                        .description = QStringLiteral("The key of the action, from list. Most apps use default to "
                                                      "open the notification."),
                        .defaultValue = QStringLiteral("default")}},
         .errors = {unknownNotification(),
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                     .description = QStringLiteral("The app waits for no answer anymore, or the action needs a text.")},
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                     .description = QStringLiteral("An action of the notification still starts.")}}},
        {.name = QStringLiteral("rules"),
         .lockClass = refused,
         .description = QStringLiteral("The rule of each app that has one."),
         .result = {.fields = ruleFields()}},
        {.name = QStringLiteral("setRule"),
         .lockClass = refused,
         .description = QStringLiteral("Sets the rule of an app. It replaces the rule that the app has."),
         .arguments = {{.name = QStringLiteral("app"),
                        .description = QStringLiteral("The ID of the app, from list, or the name in its rule.")},
                       {.name = QStringLiteral("suppress"),
                        .description = QStringLiteral("true shows no popup of the app.")},
                       {.name = QStringLiteral("timeout"),
                        .description =
                            QStringLiteral("The time of the popup. -1 is the time of the app, and 0 is no limit."),
                        .defaultValue = -1,
                        .minimum = -1,
                        .maximum = NotificationRulesModel::kMaxTimeoutMs,
                        .unit = QStringLiteral("ms")}},
         .result = {.description = QStringLiteral("The rule from before, or an empty object."), .fields = ruleFields()},
         .errors = {writeFailed(),
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                     .description = QStringLiteral("There are too many rules.")}},
         .effect = IpcEffect::Saved},
        {.name = QStringLiteral("removeRule"),
         .lockClass = refused,
         .description = QStringLiteral("Removes the rule of an app."),
         .arguments = {{.name = QStringLiteral("app"),
                        .description = QStringLiteral("The ID of the app, or the name in its rule.")}},
         .errors = {writeFailed(),
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoApp),
                     .description = QStringLiteral("The app has no rule.")}},
         .effect = IpcEffect::Saved},
    };
}

/// The action of a reply. It runs only with the text, in the panel.
constexpr QLatin1StringView kReplyAction("inline-reply");

QJsonObject ruleObject(const QVariantMap& rule)
{
    if (rule.isEmpty()) {
        return {};
    }
    return {{QStringLiteral("app"), rule.value(QStringLiteral("appId")).toString()},
            {QStringLiteral("name"), rule.value(QStringLiteral("appName")).toString()},
            {QStringLiteral("suppress"), rule.value(QStringLiteral("suppress")).toBool()},
            {QStringLiteral("timeout"), rule.value(QStringLiteral("timeout")).toInt()}};
}

} // namespace

NotificationsIpcTarget::NotificationsIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("notifications"), functions(),
          {{.name = QStringLiteral("changed"),
            .description = QStringLiteral("The list or do not disturb changed."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("The same fields as status.")}},
            .query = QStringLiteral("status")},
           {.name = QStringLiteral("rulesChanged"),
            .description = QStringLiteral("The rules of the apps changed. The event does not tell the apps."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("count, the number of the rules.")}},
            .query = QStringLiteral("rules")},
           {.name = QStringLiteral("listChanged"),
            .description = QStringLiteral(
                "A notification comes, goes, changes or is read. The event does not tell its text or its app."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral(
                               "count, the number of the notifications, and unread, how many are not read.")}},
            .query = QStringLiteral("list")}})
    , m_sent(status())
    , m_sentRules(knownRules())
{
    const NotificationController* notifications = context.notifications;
    connect(notifications, &NotificationController::entriesChanged, this, &NotificationsIpcTarget::scheduleEvent);
    connect(notifications, &NotificationController::doNotDisturbChanged, this, &NotificationsIpcTarget::scheduleEvent);
    connect(context.notificationRules, &NotificationRulesModel::rulesChanged, this,
            &NotificationsIpcTarget::scheduleEvent);
    const auto* event = makeEvent(
        &NotificationsIpcTarget::listChanged,
        [this] {
            return QJsonValue(entries(this->context().notifications->rowCount()));
        },
        std::function([this] {
            const NotificationController* all = this->context().notifications;
            return QJsonObject{{QStringLiteral("count"), all->rowCount()},
                               {QStringLiteral("unread"), all->unreadCount()}};
        }));
    connect(notifications, &NotificationController::entriesChanged, event, &QueryEvent::schedule);
}

QJsonObject NotificationsIpcTarget::send(const QString& summary, const QString& body, const QVariantMap& options)
{
    const auto read = readOptions(options);
    if (!read) {
        refuseArgument(QStringLiteral("options"), read.error());
        return {};
    }
    const uint id = context().notifications->sendWithOptions(summary, body, read->icon, read->urgency, read->replacesId,
                                                             read->timeout, NotificationController::Author::Client);
    return {{QStringLiteral("id"), qint64(id)}};
}

QJsonObject NotificationsIpcTarget::status() const
{
    const NotificationController* notifications = context().notifications;
    return {{QStringLiteral("count"), notifications->rowCount()},
            {QStringLiteral("unread"), notifications->unreadCount()},
            {QStringLiteral("doNotDisturb"), notifications->doNotDisturb()},
            {QStringLiteral("doNotDisturbUntil"), utcOrNull(notifications->doNotDisturbUntil())},
            {QStringLiteral("canUndo"), notifications->canUndo()}};
}

QJsonArray NotificationsIpcTarget::list(int limit)
{
    return acceptArgument(QLatin1StringView("list"), QLatin1StringView("limit"), limit) ? entries(limit) : QJsonArray();
}

QJsonArray NotificationsIpcTarget::entries(int limit) const
{
    QJsonArray entries;
    const NotificationController* notifications = context().notifications;
    for (int row = 0; row < std::min(limit, notifications->rowCount()); ++row) {
        const QVariantMap entry =
            notifications->data(notifications->index(row), NotificationController::PayloadRole).toMap();
        const auto text = [&entry](QLatin1StringView key) {
            return entry.value(key).toString();
        };
        entries.append(QJsonObject{
            {QStringLiteral("id"), entry.value(QStringLiteral("id")).toLongLong()},
            {QStringLiteral("app"), text(QLatin1StringView("appKey"))},
            {QStringLiteral("name"), text(QLatin1StringView("appName"))},
            {QStringLiteral("summary"), text(QLatin1StringView("summary"))},
            {QStringLiteral("body"), text(QLatin1StringView("body"))},
            {QStringLiteral("time"), utcOrNull(entry.value(QStringLiteral("timestamp")).toDateTime())},
            {QStringLiteral("urgency"), urgencies().value(entry.value(QStringLiteral("urgency")).toInt())},
            {QStringLiteral("unread"), entry.value(QStringLiteral("unread")).toBool()},
            {QStringLiteral("actions"), QJsonArray::fromVariantList(entry.value(QStringLiteral("actions")).toList())}});
    }
    return entries;
}

QJsonObject NotificationsIpcTarget::setDoNotDisturb(bool enabled, int minutes)
{
    const QLatin1StringView argument("minutes");
    if (!acceptArgument(QLatin1StringView("setDoNotDisturb"), argument, minutes)) {
        return {};
    }
    if (!enabled && minutes > 0) {
        refuseArgument(argument, QStringLiteral("minutes is only for enabled=true."));
        return {};
    }
    return changeDoNotDisturb(enabled, minutes);
}

QJsonObject NotificationsIpcTarget::toggleDoNotDisturb()
{
    return changeDoNotDisturb(!context().notifications->doNotDisturb(), 0);
}

QJsonObject NotificationsIpcTarget::changeDoNotDisturb(bool enabled, int minutes)
{
    if (!context().notifications->saveDoNotDisturb(enabled, minutes)) {
        fail(PhosphorIpc::ErrorCode::WriteFailed, QStringLiteral("The state of do not disturb was not saved."));
        return {};
    }
    return status();
}

QVariantMap NotificationsIpcTarget::find(int id)
{
    const NotificationController* notifications = context().notifications;
    for (int row = 0; row < notifications->rowCount(); ++row) {
        const QModelIndex index = notifications->index(row);
        if (id > 0 && notifications->data(index, NotificationController::IdRole).toUInt() == uint(id)) {
            return notifications->data(index, NotificationController::PayloadRole).toMap();
        }
    }
    fail(ShellErrorCode::NoNotification, QStringLiteral("There is no notification %1.").arg(id));
    return {};
}

void NotificationsIpcTarget::dismiss(int id)
{
    if (!find(id).isEmpty()) {
        context().notifications->dismiss(uint(id));
    }
}

QJsonObject NotificationsIpcTarget::dismissLatest()
{
    NotificationController* notifications = context().notifications;
    if (notifications->rowCount() == 0) {
        fail(ShellErrorCode::NoNotification, QStringLiteral("There is no notification."));
        return {};
    }
    const uint id = notifications->data(notifications->index(0), NotificationController::IdRole).toUInt();
    notifications->dismiss(id);
    return {{QStringLiteral("id"), qint64(id)}};
}

void NotificationsIpcTarget::markAllRead()
{
    context().notifications->markAllRead();
}

void NotificationsIpcTarget::clear()
{
    context().notifications->clear();
}

void NotificationsIpcTarget::undoClear()
{
    if (!context().notifications->canUndo()) {
        fail(ShellErrorCode::NoNotification, QStringLiteral("There is nothing to bring back."));
        return;
    }
    context().notifications->undoClear();
}

void NotificationsIpcTarget::invoke(int id, const QString& action)
{
    const QVariantMap entry = find(id);
    if (entry.isEmpty()) {
        return;
    }
    if (!entry.value(QStringLiteral("live")).toBool()) {
        fail(PhosphorIpc::ErrorCode::NotSupported,
             QStringLiteral("The app waits for no answer to notification %1 anymore.").arg(id));
        return;
    }
    QStringList keys;
    const QVariantList actions = entry.value(QStringLiteral("actions")).toList();
    for (const QVariant& offered : actions) {
        const QString key = offered.toMap().value(QStringLiteral("key")).toString();
        if (key != kReplyAction) {
            keys.append(key);
        }
    }
    if (action == kReplyAction && keys.size() < actions.size()) {
        fail(PhosphorIpc::ErrorCode::NotSupported,
             QStringLiteral("The action \"%1\" needs the text of the reply.").arg(action));
        return;
    }
    if (!keys.contains(action)) {
        refuseArgument(QStringLiteral("action"),
                       keys.isEmpty() ? QStringLiteral("The notification has no action.")
                                      : QStringLiteral("The notification has no action \"%1\". Use one of: %2.")
                                            .arg(action, keys.join(QLatin1String(", "))));
        return;
    }
    const auto commandToken = [compositor = context().compositor](QWindow*, const QString& appId) {
        return compositor->requestCommandToken(appId);
    };
    if (!context().notifications->activateForCommand(uint(id), action, commandToken)) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("An action of notification %1 still starts.").arg(id));
    }
}

QJsonArray NotificationsIpcTarget::rules() const
{
    context().notificationRules->loadIfChanged();
    return knownRules();
}

QJsonArray NotificationsIpcTarget::knownRules() const
{
    QJsonArray rules;
    const QVariantList all = context().notificationRules->rules();
    for (const QVariant& rule : all) {
        rules.append(ruleObject(rule.toMap()));
    }
    return rules;
}

QJsonObject NotificationsIpcTarget::setRule(const QString& app, bool suppress, int timeout)
{
    if (!acceptArgument(QLatin1StringView("setRule"), QLatin1StringView("timeout"), timeout)) {
        return {};
    }
    const QString id = ruleId(app);
    if (id.isEmpty()) {
        return {};
    }
    NotificationRulesModel* rules = context().notificationRules;
    const QJsonObject before = ruleObject(rules->ruleFor(id));
    if (const auto saved = rules->saveRule(id, suppress, timeout); !saved) {
        refuseRule(app, saved.error());
        return {};
    }
    return before;
}

void NotificationsIpcTarget::removeRule(const QString& app)
{
    const QString id = ruleId(app);
    if (id.isEmpty()) {
        return;
    }
    if (const auto saved = context().notificationRules->saveRemoval(id); !saved) {
        refuseRule(app, saved.error());
    }
}

QString NotificationsIpcTarget::ruleId(const QString& app)
{
    const QString argument = QStringLiteral("app");
    const QString id = app.trimmed();
    if (id.isEmpty() || id.size() > NotificationRulesModel::kMaxNameLength) {
        refuseArgument(argument,
                       QStringLiteral("app must have 1 to %1 characters.").arg(NotificationRulesModel::kMaxNameLength));
        return {};
    }
    NotificationRulesModel* rules = context().notificationRules;
    rules->loadIfChanged();
    if (rules->hasRule(id)) {
        return id;
    }
    // The panel makes a rule with the ID and the name. A second rule with that
    // name as its ID would have no effect.
    QStringList named;
    const QVariantList all = rules->rules();
    for (const QVariant& item : all) {
        const QVariantMap rule = item.toMap();
        if (NotificationRulesModel::normalizeKey(rule.value(QStringLiteral("appName")).toString())
            == NotificationRulesModel::normalizeKey(id)) {
            named.append(rule.value(QStringLiteral("appId")).toString());
        }
    }
    if (named.size() > 1) {
        refuseArgument(argument,
                       QStringLiteral("Several apps with a rule have the name \"%1\". Use one of the IDs: %2.")
                           .arg(id, named.join(QLatin1String(", "))));
        return {};
    }
    return named.value(0, id);
}

void NotificationsIpcTarget::refuseRule(const QString& app, NotificationRulesModel::SaveError error)
{
    switch (error) {
    case NotificationRulesModel::SaveError::NoRule:
        fail(PhosphorIpc::ErrorCode::NoApp, QStringLiteral("The app \"%1\" has no rule.").arg(app));
        return;
    case NotificationRulesModel::SaveError::TooManyRules:
        fail(PhosphorIpc::ErrorCode::CallFailed,
             QStringLiteral("There can be at most %1 rules.").arg(NotificationRulesModel::kMaxRules));
        return;
    case NotificationRulesModel::SaveError::FaultyFile: {
        const QString name = QFileInfo(context().notificationRules->stateFilePath()).fileName();
        const auto mistakes = context().notificationRules->checkFile();
        QString reason = QStringLiteral("%1 has a value that this version does not know").arg(name);
        if (!mistakes.isEmpty()) {
            const auto& [line, text] = mistakes.constFirst();
            reason = line > 0 ? QStringLiteral("%1, line %2: %3").arg(name).arg(line).arg(text)
                              : QStringLiteral("%1: %2").arg(name, text);
        }
        fail(PhosphorIpc::ErrorCode::WriteFailed,
             QStringLiteral("The rules of the apps were not saved. %1. Correct the file first.").arg(reason));
        return;
    }
    case NotificationRulesModel::SaveError::NotSaved:
        fail(PhosphorIpc::ErrorCode::WriteFailed,
             QStringLiteral("The rules of the apps were not saved. The log of the shell has the reason."));
        return;
    }
}

void NotificationsIpcTarget::scheduleEvent()
{
    if (m_eventScheduled) {
        return;
    }
    m_eventScheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_eventScheduled = false;
        const QJsonObject state = status();
        if (m_sent != state) {
            m_sent = state;
            Q_EMIT changed(state);
            if (router()) {
                router()->broadcastEvent(name(), QStringLiteral("changed"), {state});
            }
        }
        const QJsonArray rules = knownRules();
        if (m_sentRules != rules) {
            m_sentRules = rules;
            const QJsonObject number{{QStringLiteral("count"), rules.size()}};
            Q_EMIT rulesChanged(number);
            if (router()) {
                router()->broadcastEvent(name(), QStringLiteral("rulesChanged"), {number});
            }
        }
    });
}

} // namespace PhosphorShellApp
