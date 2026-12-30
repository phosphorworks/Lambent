// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "notificationrules.h"

#include "filenotice.h"

#include <PhosphorFsLoader/SettingsFile.h>

#include <QFileInfo>
#include <QMap>

#include <algorithm>
#include <ranges>

namespace Lambent::ControlModule {

using PhosphorShellNotifications::NotificationRulesModel;

namespace {

const QString kRuleApp = QStringLiteral("appId");
const QString kRuleName = QStringLiteral("appName");
const QString kRuleIcon = QStringLiteral("icon");
const QString kRuleSuppress = QStringLiteral("suppress");
const QString kRuleTimeout = QStringLiteral("timeout");

[[nodiscard]] QMap<QString, QVariantMap> rulesByApp(const QVariantList& rules)
{
    QMap<QString, QVariantMap> byApp;
    for (const QVariant& entry : rules) {
        const QVariantMap rule = entry.toMap();
        byApp.insert(NotificationRulesModel::normalizeKey(rule.value(kRuleApp).toString()), rule);
    }
    return byApp;
}

} // namespace

NotificationRules::NotificationRules(const QString& path, QObject* parent)
    : StagingDomain(parent)
    , m_notice(new FileNotice(
          path,
          [this] {
              return m_saved.checkFile().isEmpty();
          },
          this))
{
    m_saved.setStateFilePath(path);
    m_base = m_saved.rules();
    rebuildDraft({});
    connect(&m_saved, &NotificationRulesModel::rulesChanged, this, &NotificationRules::onSavedChanged);
    connect(&m_draft, &NotificationRulesModel::rulesChanged, this, &NotificationRules::refreshDirty);
    connect(&m_saved, &NotificationRulesModel::fileMistake, m_notice, &FileNotice::tell);
    m_saved.followFile();
}

NotificationRules::~NotificationRules() = default;

NotificationRulesModel* NotificationRules::model()
{
    return &m_draft;
}

PhosphorControl::Notice* NotificationRules::notice() const
{
    return m_notice;
}

QList<NotificationRules::Change> NotificationRules::changes() const
{
    QList<Change> changes;
    const auto before = rulesByApp(m_base);
    const auto after = rulesByApp(m_draft.rules());
    for (const auto& [app, rule] : before.asKeyValueRange()) {
        if (!after.contains(app)) {
            changes.append({.appId = rule.value(kRuleApp).toString(), .removes = true});
        }
    }
    for (const auto& [app, rule] : after.asKeyValueRange()) {
        const QVariantMap old = before.value(app);
        if (old.isEmpty() || old.value(kRuleSuppress) != rule.value(kRuleSuppress)
            || old.value(kRuleTimeout) != rule.value(kRuleTimeout)) {
            changes.append({.appId = rule.value(kRuleApp).toString(),
                            .appName = rule.value(kRuleName).toString(),
                            .icon = rule.value(kRuleIcon).toString(),
                            .suppress = rule.value(kRuleSuppress).toBool(),
                            .timeout = rule.value(kRuleTimeout).toInt()});
        }
    }
    return changes;
}

void NotificationRules::applyTo(NotificationRulesModel& rules, const QList<Change>& changes)
{
    // The removals come first, because the number of rules has a limit.
    for (const Change& change : changes) {
        if (change.removes) {
            rules.removeRule(change.appId);
        } else if (rules.hasRule(change.appId)) {
            rules.updateRule(change.appId, change.suppress, change.timeout);
        } else {
            rules.addRule(change.appId, change.appName, change.suppress, change.timeout, change.icon);
        }
    }
}

bool NotificationRules::holds(const NotificationRulesModel& rules, const QList<Change>& changes)
{
    return std::ranges::all_of(changes, [&rules](const Change& change) {
        const QVariantMap rule = rules.ruleFor(change.appId);
        return change.removes
            ? rule.isEmpty()
            : rule.value(kRuleSuppress) == change.suppress && rule.value(kRuleTimeout) == change.timeout;
    });
}

void NotificationRules::rebuildDraft(const QList<Change>& changes)
{
    m_isBusy = true;
    m_draft.clear();
    // A new rule goes to the top.
    for (const QVariant& entry : m_base | std::views::reverse) {
        const QVariantMap rule = entry.toMap();
        m_draft.addRule(rule.value(kRuleApp).toString(), rule.value(kRuleName).toString(),
                        rule.value(kRuleSuppress).toBool(), rule.value(kRuleTimeout).toInt(),
                        rule.value(kRuleIcon).toString());
    }
    applyTo(m_draft, changes);
    m_isBusy = false;
}

void NotificationRules::onSavedChanged()
{
    if (m_isBusy) {
        return;
    }
    const QList<Change> staged = changes();
    m_base = m_saved.rules();
    rebuildDraft(staged);
    refreshDirty();
}

void NotificationRules::refreshDirty()
{
    if (!m_isBusy && isDirty() != m_wasDirty) {
        m_wasDirty = !m_wasDirty;
        Q_EMIT dirtyChanged();
    }
}

bool NotificationRules::isDirty() const
{
    return !changes().isEmpty();
}

bool NotificationRules::supportsReset() const
{
    return true;
}

void NotificationRules::apply()
{
    const QList<Change> staged = changes();
    if (staged.isEmpty()) {
        Q_EMIT applyResult(true, QString());
        return;
    }
    if (const auto mistakes = m_saved.checkFile(); !mistakes.isEmpty()) {
        Q_EMIT applyResult(false,
                           PhosphorFsLoader::settingsFileMessage(m_saved.stateFilePath(), mistakes.constFirst(),
                                                                 PhosphorFsLoader::SettingsFallback::Current));
        return;
    }
    // Each step writes the file, and the last save tells if all of them are in it.
    m_isBusy = true;
    applyTo(m_saved, staged);
    const bool hasRoom = holds(m_saved, staged);
    const bool isWritten = m_saved.save();
    if (!isWritten) {
        // The rules of the file count, and the changes stay in the draft.
        m_saved.load();
    }
    m_isBusy = false;
    m_base = m_saved.rules();
    const bool isSaved = isWritten && hasRoom;
    rebuildDraft(isSaved ? QList<Change>() : staged);
    refreshDirty();
    QString reason;
    if (!isWritten) {
        reason = tr("%1 was not saved. The file is not writable, or it has an entry that this version does not know.")
                     .arg(QFileInfo(m_saved.stateFilePath()).fileName());
    } else if (!hasRoom) {
        reason = tr("Not all rules were saved, because there are too many.");
    }
    Q_EMIT applyResult(isSaved, reason);
}

void NotificationRules::discard()
{
    rebuildDraft({});
    refreshDirty();
    Q_EMIT discardResult(true, QString());
}

void NotificationRules::resetToDefaults()
{
    m_draft.clear();
}

} // namespace Lambent::ControlModule
