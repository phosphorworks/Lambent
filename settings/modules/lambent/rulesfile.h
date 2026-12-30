// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "stagedfile.h"

#include "ConfigFile.h"

#include <span>

namespace Lambent::ControlModule {

class FileNotice;

/// A settings file with a table of rules: idle.json, power-policy.json, bell.json or nightlight.json.
class RulesFile final : public StagedFile
{
    Q_OBJECT

public:
    /// @p rules must outlive this object.
    RulesFile(const QString& path, std::span<const PhosphorShellApp::ConfigRule> rules, QObject* parent = nullptr);
    ~RulesFile() override;

    [[nodiscard]] PhosphorControl::Notice* notice() const override;

protected:
    [[nodiscard]] QVariantMap saved() const override;
    [[nodiscard]] QVariantMap draft() const override;
    bool edit(const QString& key, const QVariant& value) override;
    void resetDraft() override;
    [[nodiscard]] std::expected<void, QString> write(const QStringList& edited) override;

private:
    /// A value that is the default leaves the file.
    [[nodiscard]] QList<PhosphorShellApp::ConfigFile::Change> changesOf(const QVariantMap& values) const;

    PhosphorShellApp::ConfigFile m_file;
    PhosphorShellApp::ConfigFile m_draft;
    FileNotice* m_notice;
};

} // namespace Lambent::ControlModule
