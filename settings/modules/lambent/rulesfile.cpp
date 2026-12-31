// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "rulesfile.h"

#include "filenotice.h"

#include <QJsonValue>

namespace Lambent::ControlModule {

using PhosphorConfig::KeyDef;
using PhosphorShellApp::ConfigFile;
using PhosphorShellApp::ConfigRule;

namespace {

/// In the type of the rule. A number without a value is invalid.
[[nodiscard]] QVariant toVariant(const ConfigRule& rule, const QJsonValue& value)
{
    if (value.isNull()) {
        return {};
    }
    return rule.kind == ConfigRule::Kind::Integer ? QVariant(value.toInt()) : value.toVariant();
}

[[nodiscard]] KeyDef keyDefOf(const ConfigRule& rule)
{
    KeyDef def{.key = rule.path, .defaultValue = toVariant(rule, rule.defaultValue())};
    switch (rule.kind) {
    case ConfigRule::Kind::Boolean:
        def.expectedType = QMetaType::Bool;
        break;
    case ConfigRule::Kind::Integer:
        def.expectedType = QMetaType::Int;
        def.validator = PhosphorConfig::clampIntOrDefault(rule.minimum, rule.maximum, rule.fallback);
        break;
    case ConfigRule::Kind::Number:
        def.expectedType = QMetaType::Double;
        def.validator = PhosphorConfig::clampDouble(rule.minimum, rule.maximum);
        break;
    case ConfigRule::Kind::Choice:
        def.expectedType = QMetaType::QString;
        for (const QLatin1StringView choice : rule.choices) {
            def.choices.append({.value = QString(choice), .token = choice});
        }
        break;
    case ConfigRule::Kind::Text:
    case ConfigRule::Kind::Time:
        def.expectedType = QMetaType::QString;
        break;
    }
    return def;
}

[[nodiscard]] QVariantMap valuesOf(const ConfigFile& file)
{
    QVariantMap values;
    for (const ConfigRule& rule : file.rules()) {
        values.insert(rule.path, toVariant(rule, file.value(rule.path)));
    }
    return values;
}

} // namespace

RulesFile::RulesFile(const QString& path, std::span<const ConfigRule> rules, QObject* parent)
    : StagedFile(parent)
    , m_file(path, rules)
    , m_draft(QString(), rules)
    , m_notice(new FileNotice(
          path,
          [this] {
              return m_file.check().isEmpty();
          },
          this))
{
    QList<KeyDef> keys;
    for (const ConfigRule& rule : rules) {
        keys.append(keyDefOf(rule));
    }
    init(std::move(keys));
    connect(&m_file, &ConfigFile::changed, this, &RulesFile::takeSaved);
    connect(&m_file, &ConfigFile::fileMistake, m_notice, &FileNotice::tell);
    m_file.followFile();
}

RulesFile::~RulesFile() = default;

PhosphorControl::Notice* RulesFile::notice() const
{
    return m_notice;
}

QVariantMap RulesFile::saved() const
{
    return valuesOf(m_file);
}

QVariantMap RulesFile::draft() const
{
    return valuesOf(m_draft);
}

QList<ConfigFile::Change> RulesFile::changesOf(const QVariantMap& values) const
{
    QList<ConfigFile::Change> changes;
    // In the order of the table: a number comes before the one that must be less.
    for (const ConfigRule& rule : m_file.rules()) {
        if (const auto it = values.constFind(rule.path); it != values.cend()) {
            const bool isDefault = !it->isValid() || *it == toVariant(rule, rule.defaultValue());
            changes.append({rule.path, isDefault ? QJsonValue(QJsonValue::Undefined) : QJsonValue::fromVariant(*it)});
        }
    }
    return changes;
}

bool RulesFile::edit(const Edit& values)
{
    QVariantMap entries;
    for (const auto& [key, value] : values) {
        entries.insert(key, value);
    }
    return m_draft.save(changesOf(entries)).has_value();
}

void RulesFile::resetDraft()
{
    // A setting that is not in the file has no entry in the draft either, because its value can depend on another one.
    QVariantMap entries = valuesOf(m_file);
    for (const ConfigRule& rule : m_file.rules()) {
        if (!m_file.isSaved(rule.path)) {
            entries.insert(rule.path, QVariant());
        }
    }
    (void)m_draft.save(changesOf(entries));
    // A wrong value in the file keeps the one from before, which the draft cannot know.
    QVariantMap kept;
    for (const ConfigRule& rule : m_file.rules()) {
        if (m_draft.value(rule.path) != m_file.value(rule.path)) {
            kept.insert(rule.path, toVariant(rule, m_file.value(rule.path)));
        }
    }
    if (!kept.isEmpty()) {
        (void)m_draft.save(changesOf(kept));
    }
}

std::expected<void, QString> RulesFile::write(const QStringList& edited)
{
    QList<ConfigFile::Change> changes;
    for (const ConfigRule& rule : m_file.rules()) {
        const QJsonValue value = m_draft.value(rule.path);
        if (value == m_file.value(rule.path) && !edited.contains(rule.path)) {
            continue;
        }
        // A value with no entry in the draft is a default, and the file gives the same one without an entry.
        if (m_draft.isSaved(rule.path)) {
            changes.append({rule.path, value});
        } else if (m_file.isSaved(rule.path) || edited.contains(rule.path)) {
            // An entry with a wrong value does not count as saved, and a reset takes it out too.
            changes.append({rule.path, QJsonValue(QJsonValue::Undefined)});
        }
    }
    return m_file.save(changes).transform_error([](const ConfigFile::SaveError& error) {
        return error.reason;
    });
}

} // namespace Lambent::ControlModule
