// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <PhosphorShellNotifications/NotificationRulesModel.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QVariantMap>

namespace PhosphorShellApp {

/// `notifications`: sends, lists and removes notifications, do not disturb,
/// and the rules of the apps. The events have only the numbers and the state of
/// do not disturb, and never a text.
class NotificationsIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit NotificationsIpcTarget(const ShellIpcContext& context);

    Q_INVOKABLE QJsonObject send(const QString& summary, const QString& body, const QVariantMap& options = {});
    [[nodiscard]] Q_INVOKABLE QJsonObject status() const;
    [[nodiscard]] Q_INVOKABLE QJsonArray list(int limit = 20);
    Q_INVOKABLE QJsonObject setDoNotDisturb(bool enabled, int minutes = 0);
    Q_INVOKABLE QJsonObject toggleDoNotDisturb();
    Q_INVOKABLE void dismiss(int id);
    Q_INVOKABLE QJsonObject dismissLatest();
    Q_INVOKABLE void markAllRead();
    Q_INVOKABLE void clear();
    Q_INVOKABLE void undoClear();
    Q_INVOKABLE void invoke(int id, const QString& action = QStringLiteral("default"));
    [[nodiscard]] Q_INVOKABLE QJsonArray rules() const;
    Q_INVOKABLE QJsonObject setRule(const QString& app, bool suppress, int timeout = -1);
    Q_INVOKABLE void removeRule(const QString& app);

Q_SIGNALS:
    void changed(const QJsonObject& state);
    void rulesChanged(const QJsonObject& state);
    void listChanged(const QJsonObject& state);

private:
    /// The payload of the notification @p id. Empty: the error is sent.
    QVariantMap find(int id);
    QJsonObject changeDoNotDisturb(bool enabled, int minutes);
    /// The ID that the rule of @p app has or gets. @p app is an ID, or the name
    /// in one rule. Empty: the error is sent.
    QString ruleId(const QString& app);
    /// Sends the error of a change of the rules.
    void refuseRule(const QString& app, PhosphorShellNotifications::NotificationRulesModel::SaveError error);
    /// The rules in memory. rules() reads the file first.
    [[nodiscard]] QJsonArray knownRules() const;
    /// The newest notifications, as list() gives them.
    [[nodiscard]] QJsonArray entries(int limit) const;
    /// Sends one event of a kind for the changes that come together.
    void scheduleEvent();

    QJsonObject m_sent;
    /// The rules at the last rulesChanged().
    QJsonArray m_sentRules;
    bool m_eventScheduled = false;
};

} // namespace PhosphorShellApp
