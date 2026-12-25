// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

namespace PhosphorShellApp {

/// `bar`: the widgets of the bar.
class BarIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit BarIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void activate(const QString& id);
};

/// `cheatsheet`: the sheet of the shortcuts.
class CheatsheetIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit CheatsheetIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void hide();
    /// Released versions of PlasmaZones call this one, and open a sheet of
    /// their own when the answer is not true. So it answers true, and shows
    /// nothing, while the session is locked or a dialog is open.
    Q_INVOKABLE bool toggleForScreen(const QString& screenName);
};

/// `dashboard`: the overview of the workspaces.
class DashboardIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit DashboardIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void hide();
};

/// `osd`: the small displays of a value.
class OsdIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit OsdIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show(const QString& kind, int value);
};

/// `picker`: the Appearance window.
class PickerIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit PickerIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void hide();
};

/// Why PickerController did not open Appearance.
[[nodiscard]] QString pickerError(const ShellIpcContext& context);

} // namespace PhosphorShellApp
