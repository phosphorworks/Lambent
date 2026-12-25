// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QJsonObject>

namespace PhosphorShellApp {

/// `appearance` of the shell socket: the commands that change the appearance.
///
/// `get` and the event `changed` give the appearance that other programs
/// follow, which AppearanceIpcTarget publishes. The appearance socket has
/// those two and nothing else.
///
/// While Appearance is open (show), each command that sets something is a step
/// of its preview, which other programs do not see. apply() saves the preview
/// and closes Appearance, and discard() closes it with what was saved.
class AppearanceControlTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit AppearanceControlTarget(const ShellIpcContext& context);
    Q_INVOKABLE QJsonObject get() const;
    Q_INVOKABLE void show();
    Q_INVOKABLE void edge(const QString& name);
    Q_INVOKABLE void drawerFused(bool enabled);
    Q_INVOKABLE void preset(const QString& name);
    Q_INVOKABLE void colorMode(const QString& mode);
    Q_INVOKABLE void palette(const QString& name);
    Q_INVOKABLE void wallpaper(const QString& path);
    Q_INVOKABLE void apply();
    Q_INVOKABLE void discard();
    Q_INVOKABLE void font(const QString& kind, const QString& family);
    Q_INVOKABLE void widget(const QString& id, const QString& region, int index);
    Q_INVOKABLE void visualizer(const QString& name);
    Q_INVOKABLE void motion(bool enabled);

Q_SIGNALS:
    /// On the wire, the event of the same name carries `appearance`.
    void changed(const QJsonObject& appearance);
};

} // namespace PhosphorShellApp
