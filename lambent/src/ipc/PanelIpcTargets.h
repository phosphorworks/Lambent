// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

namespace PhosphorShellApp {

// The targets that open and close the drawer panels of the bar. The scene owns
// the drawer, so each function asks it (ShellScene::ask).

/// `launcher`: the launcher of the bar.
class LauncherIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit LauncherIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show();
    Q_INVOKABLE void showEmoji();
    Q_INVOKABLE void open(const QString& query, const QString& filter, const QString& category);
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void toggleEmoji();
    Q_INVOKABLE void hide();
};

/// `power`: the power menu.
class PowerIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit PowerIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void hide();
};

/// `control-center`: quick settings.
class ControlCenterIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit ControlCenterIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void hide();
};

/// `whats-new`: the release notes.
class WhatsNewIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit WhatsNewIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show();
    Q_INVOKABLE void open();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void hide();
    Q_INVOKABLE void close();
};

/// `status-icons`: the panel of the status icons.
class StatusIconsIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit StatusIconsIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show(const QString& page);
    Q_INVOKABLE void hide();
};

/// `notify`: sends a notification, and opens the notification center.
class NotifyIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit NotifyIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE uint send(const QString& summary, const QString& body);
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void hide();
};

} // namespace PhosphorShellApp
