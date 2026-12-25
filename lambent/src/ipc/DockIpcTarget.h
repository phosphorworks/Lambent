// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

namespace PhosphorShellApp {

/// `dock`: the dock and the app strip of the bar.
class DockIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit DockIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void enable(bool enabled);
    Q_INVOKABLE void edge(const QString& name);
    Q_INVOKABLE void autoHide(const QString& mode);
    Q_INVOKABLE void iconSize(int size);
    Q_INVOKABLE void magnify(int percent);
    Q_INVOKABLE void scope(const QString& mode);
    Q_INVOKABLE void grouping(const QString& mode);
    Q_INVOKABLE void pin(const QString& appId);
    Q_INVOKABLE void unpin(const QString& appId);
    Q_INVOKABLE void openApp(const QString& appId);

private:
    void failUnknownApp(const QString& appId);
};

} // namespace PhosphorShellApp
