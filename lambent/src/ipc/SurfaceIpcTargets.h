// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QJsonArray>

namespace PhosphorShellApp {

/// `bar`: the widgets of the bar.
class BarIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit BarIpcTarget(const ShellIpcContext& context);
    [[nodiscard]] Q_INVOKABLE QJsonArray list() const;
    Q_INVOKABLE void activate(const QString& id, const QString& output = {});

Q_SIGNALS:
    void changed(const QJsonArray& widgets);

private:
    /// The changes that come together are one event.
    void scheduleEvent();

    QJsonArray m_sent;
    bool m_eventScheduled = false;
};

/// `cheatsheet`: the sheet of the shortcuts.
class CheatsheetIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit CheatsheetIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show(const QString& output = {});
    /// The placement hosts call this one, and open a sheet of their own after
    /// an error. SESSION_LOCKED and DIALOG_OPEN tell them to open none.
    Q_INVOKABLE void toggle(const QString& output = {});
    Q_INVOKABLE void hide();
};

/// `dashboard`: the overview of Phosphor. On another compositor each function fails.
class DashboardIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit DashboardIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show(const QString& output = {});
    Q_INVOKABLE void toggle(const QString& output = {});
    Q_INVOKABLE void hide();

private:
    /// True when no Phosphor answers. The error is sent.
    bool overviewMissing();
};

/// `osd`: the small displays of a value.
class OsdIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit OsdIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void show(const QString& kind, int value, bool muted = false, const QString& output = QString());
    Q_INVOKABLE void showText(const QString& icon, const QString& text, const QString& output = QString());

private:
    /// True when nothing can show on @p output. The error is sent.
    bool cannotShow(const QString& output);
    void expectShown(bool shown);
};

} // namespace PhosphorShellApp
