// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/StatusIpcTarget.h"

#include <QJsonArray>
#include <QJsonObject>

namespace PhosphorShellApp {

// The targets that open and close the drawer panels of the bar. The scene owns
// the drawer, so each function asks it (ShellScene::ask).

/// `launcher`: the launcher of the bar.
class LauncherIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit LauncherIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show(const QString& output = {});
    Q_INVOKABLE void open(const QString& query = {}, const QString& filter = {}, const QString& category = {},
                          const QString& output = {});
    Q_INVOKABLE void toggle(const QString& output = {});
    Q_INVOKABLE void hide();
    [[nodiscard]] Q_INVOKABLE QJsonObject filters() const;
};

/// `panels`: every other panel that the user opens, by its ID. Appearance is a
/// window of its own, and PickerController opens it.
class PanelsIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit PanelsIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show(const QString& id, const QString& page = {}, const QString& output = {});
    Q_INVOKABLE void toggle(const QString& id, const QString& page = {}, const QString& output = {});
    Q_INVOKABLE void hide(const QString& id = {});
    [[nodiscard]] Q_INVOKABLE QJsonArray list() const;
    [[nodiscard]] QJsonObject status() const override;

    /// The pages of quick settings, as QuickSettingsSurface.qml has them.
    [[nodiscard]] static const QStringList& quickSettingsPages();

private:
    enum class Action {
        Show,
        Toggle,
    };
    void open(Action action, const QString& id, const QString& page, const QString& output);
    void openAppearance(Action action, const QString& output);
};

} // namespace PhosphorShellApp
