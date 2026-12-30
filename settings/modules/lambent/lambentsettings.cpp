// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lambentsettings.h"

#include "appearancefile.h"
#include "rulesfile.h"
#include "stagedfile.h"

#include "SettingsTables.h"

#include <QStringList>

namespace Lambent::ControlModule {

using PhosphorControl::ConfigKeyList;

namespace {

[[nodiscard]] QStringList keysIn(const ConfigKeyList& keys, const QString& group)
{
    QStringList names;
    for (const auto& [keyGroup, key] : keys) {
        if (keyGroup == group) {
            names.append(key);
        }
    }
    return names;
}

} // namespace

LambentSettings::LambentSettings(const QString& folder, QObject* parent)
    : ConfigValueSource(parent)
    , m_appearance(new AppearanceFile(folder + QStringLiteral("/appearance.json"), this))
{
    using namespace PhosphorShellApp;
    const auto rulesFile = [this, &folder](QLatin1StringView group, std::span<const ConfigRule> rules) {
        add(group, new RulesFile(folder + QLatin1Char('/') + group + QLatin1String(".json"), rules, this));
    };
    add(SettingsGroup::Appearance, m_appearance);
    rulesFile(SettingsGroup::Idle, IdleSettings::Rules);
    rulesFile(SettingsGroup::PowerPolicy, PowerPolicySettings::Rules);
    rulesFile(SettingsGroup::Bell, BellSettings::Rules);
    rulesFile(SettingsGroup::NightLight, NightLightSettings::Rules);
}

LambentSettings::~LambentSettings() = default;

void LambentSettings::add(QLatin1StringView group, StagedFile* file)
{
    const QString name = group;
    m_files.append({name, file});
    connect(file, &StagedFile::valueChanged, this, [this, name](const QString& key) {
        Q_EMIT valueChanged(name, key);
    });
    connect(file, &StagedFile::baselineChanged, this, &LambentSettings::baselineChanged);
}

StagedFile* LambentSettings::fileOf(const QString& group) const
{
    for (const auto& [name, file] : m_files) {
        if (name == group) {
            return file;
        }
    }
    return nullptr;
}

const AppearanceFile& LambentSettings::appearance() const
{
    return *m_appearance;
}

QList<PhosphorControl::Notice*> LambentSettings::notices() const
{
    QList<PhosphorControl::Notice*> notices;
    for (const auto& [group, file] : m_files) {
        notices.append(file->notice());
    }
    return notices;
}

ConfigKeyList LambentSettings::keys() const
{
    ConfigKeyList keys;
    for (const auto& [group, file] : m_files) {
        for (const QString& key : file->keys()) {
            keys.append({group, key});
        }
    }
    return keys;
}

const PhosphorConfig::KeyDef* LambentSettings::keyDef(const QString& group, const QString& key) const
{
    const StagedFile* const file = fileOf(group);
    return file ? file->keyDef(key) : nullptr;
}

QVariant LambentSettings::value(const QString& group, const QString& key) const
{
    const StagedFile* const file = fileOf(group);
    return file ? file->value(key) : QVariant();
}

void LambentSettings::setValue(const QString& group, const QString& key, const QVariant& value)
{
    if (StagedFile* const file = fileOf(group)) {
        file->setValue(key, value);
    }
}

bool LambentSettings::isModified(const QString& group, const QString& key) const
{
    const StagedFile* const file = fileOf(group);
    return file && file->isModified(key);
}

bool LambentSettings::commit()
{
    return save(keys()).has_value();
}

void LambentSettings::discard(const ConfigKeyList& keys)
{
    for (const auto& [group, file] : m_files) {
        if (const QStringList names = keysIn(keys, group); !names.isEmpty()) {
            file->discard(names);
        }
    }
}

void LambentSettings::reset(const ConfigKeyList& keys)
{
    for (const auto& [group, file] : m_files) {
        if (const QStringList names = keysIn(keys, group); !names.isEmpty()) {
            file->reset(names);
        }
    }
}

std::expected<void, QString> LambentSettings::save(const ConfigKeyList& keys)
{
    std::expected<void, QString> result;
    for (const auto& [group, file] : m_files) {
        if (keysIn(keys, group).isEmpty()) {
            continue;
        }
        if (auto saved = file->save(); !saved && result) {
            result = std::move(saved);
        }
    }
    return result;
}

} // namespace Lambent::ControlModule
