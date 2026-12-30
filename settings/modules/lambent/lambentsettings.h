// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorControl/ConfigValueSource.h>

#include <QLatin1StringView>
#include <QList>
#include <QString>

#include <expected>
#include <utility>

namespace PhosphorControl {
class Notice;
}

namespace Lambent::ControlModule {

class AppearanceFile;
class StagedFile;

/// The groups of LambentSettings. Each one is a file.
namespace SettingsGroup {
inline constexpr QLatin1StringView Appearance("appearance");
inline constexpr QLatin1StringView Idle("idle");
inline constexpr QLatin1StringView PowerPolicy("power-policy");
inline constexpr QLatin1StringView Bell("bell");
inline constexpr QLatin1StringView NightLight("nightlight");
} // namespace SettingsGroup

/// The settings of Lambent that have a value for each key, for the pages. The group of a key is its file.
class LambentSettings final : public PhosphorControl::ConfigValueSource
{
    Q_OBJECT

public:
    /// @p folder holds the settings files of Lambent.
    explicit LambentSettings(const QString& folder, QObject* parent = nullptr);
    ~LambentSettings() override;

    [[nodiscard]] const AppearanceFile& appearance() const;
    /// One for each file.
    [[nodiscard]] QList<PhosphorControl::Notice*> notices() const;
    /// Each key that has a definition.
    [[nodiscard]] PhosphorControl::ConfigKeyList keys() const;

    [[nodiscard]] const PhosphorConfig::KeyDef* keyDef(const QString& group, const QString& key) const override;
    [[nodiscard]] QVariant value(const QString& group, const QString& key) const override;
    void setValue(const QString& group, const QString& key, const QVariant& value) override;
    [[nodiscard]] bool isModified(const QString& group, const QString& key) const override;
    bool commit() override;
    void discard(const PhosphorControl::ConfigKeyList& keys) override;
    void reset(const PhosphorControl::ConfigKeyList& keys) override;

    /// Writes the changes in the files of @p keys. The error is a text for the user. The other files are still written.
    [[nodiscard]] std::expected<void, QString> save(const PhosphorControl::ConfigKeyList& keys);

private:
    void add(QLatin1StringView group, StagedFile* file);
    [[nodiscard]] StagedFile* fileOf(const QString& group) const;

    AppearanceFile* m_appearance;
    QList<std::pair<QString, StagedFile*>> m_files;
};

} // namespace Lambent::ControlModule
