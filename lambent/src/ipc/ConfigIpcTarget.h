// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QVariant>

#include <optional>
#include <vector>

namespace PhosphorShellApp {

class ConfigFile;
struct ConfigRule;

/// `config`: the settings of the idle times, the battery, the bell and the desktop, and the mistakes in the settings
/// files.
///
/// The path of a setting starts with its section: "idle.battery.lockTimeoutSec". `appearance.set` has the settings of
/// the appearance, and `notifications.setRule` has the rules of the apps.
class ConfigIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit ConfigIpcTarget(const ShellIpcContext& context);
    [[nodiscard]] Q_INVOKABLE QJsonObject list() const;
    Q_INVOKABLE QJsonObject get(const QString& path);
    Q_INVOKABLE void set(const QString& path, const QVariant& value);
    Q_INVOKABLE void unset(const QString& path);
    /// Reads the files. It changes no setting.
    Q_INVOKABLE QJsonArray validate(const QString& section = {});
    /// What was wrong when the shell read its files.
    [[nodiscard]] Q_INVOKABLE QJsonArray diagnostics() const;

Q_SIGNALS:
    void changed(const QStringList& paths);
    void diagnosticsChanged(const QJsonObject& state);

private:
    struct Section
    {
        QString name;
        ConfigFile* file;
    };
    struct Setting
    {
        ConfigFile* file;
        const ConfigRule* rule;
        bool isIdle;
    };

    [[nodiscard]] static std::vector<Section> sectionsOf(const ShellIpcContext& context);
    [[nodiscard]] static QStringList pathsOf(const std::vector<Section>& sections);
    [[nodiscard]] static QList<PhosphorIpc::IpcFunctionInfo> functionTable(const std::vector<Section>& sections);
    /// No value: the error is sent.
    std::optional<Setting> settingAt(QLatin1StringView function, const QString& path);
    void scheduleEvent(const QStringList& paths);

    std::vector<Section> m_sections;
    /// The settings that changed since the last event.
    QStringList m_changed;
};

} // namespace PhosphorShellApp
