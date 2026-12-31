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

/// The part of each rule that updateRule() does not change.
[[nodiscard]] QList<QStringList> names(const QVariantList& rules)
{
    QList<QStringList> names;
    for (const QVariant& entry : rules) {
        const QVariantMap rule = entry.toMap();
        names.append(
            {rule.value(kRuleApp).toString(), rule.value(kRuleName).toString(), rule.value(kRuleIcon).toString()});
    }
    return names;
}

/// Adds @p rules above the ones that are there.
void addAll(NotificationRulesModel& model, const QVariantList& rules)
{
    // A new rule goes to the top.
    for (const QVariant& entry : rules | std::views::reverse) {
        const QVariantMap rule = entry.toMap();
        model.addRule(rule.value(kRuleApp).toString(), rule.value(kRuleName).toString(),
                      rule.value(kRuleSuppress).toBool(), rule.value(kRuleTimeout).toInt(),
                      rule.value(kRuleIcon).toString());
    }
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
    const QVariantList draft = m_draft.rules();
    const auto after = rulesByApp(draft);
    for (const auto& [app, rule] : before.asKeyValueRange()) {
        if (!after.contains(app)) {
            changes.append({.appId = rule.value(kRuleApp).toString(), .removes = true});
        }
    }
    // A new rule goes to the top, so the last one comes first.
    for (const QVariant& entry : draft | std::views::reverse) {
        const QVariantMap rule = entry.toMap();
        const QVariantMap old = before.value(NotificationRulesModel::normalizeKey(rule.value(kRuleApp).toString()));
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
    NotificationRulesModel target;
    addAll(target, m_base);
    applyTo(target, changes);
    const QVariantList next = target.rules();
    const QList<QStringList> nextNames = names(next);

    m_isBusy = true;
    // The rows of the page stay for the rules that stay, with the focus and an open list in them.
    for (const QStringList& rule : names(m_draft.rules())) {
        if (!nextNames.contains(rule)) {
            m_draft.removeRule(rule.constFirst());
        }
    }
    const QList<QStringList> kept = names(m_draft.rules());
    qsizetype added = nextNames.size() - kept.size();
    if (nextNames.mid(added) != kept) {
        m_draft.clear();
        added = nextNames.size();
    }
    for (const QVariant& entry : next.mid(added)) {
        const QVariantMap rule = entry.toMap();
        m_draft.updateRule(rule.value(kRuleApp).toString(), rule.value(kRuleSuppress).toBool(),
                           rule.value(kRuleTimeout).toInt());
    }
    addAll(m_draft, next.first(added));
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
