// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QStringList>
#include <QVariant>

#include <QJsonObject>

namespace PhosphorShellApp {

/// `appearance` of the shell socket: the commands that change the appearance.
///
/// `get` and the event `changed` give the appearance that other programs
/// follow, which AppearanceIpcTarget publishes. The appearance socket has
/// those two and nothing else.
///
/// While Appearance is open (`panels.show appearance`), each function that sets
/// something fails. apply() saves the preview of the user and closes
/// Appearance, and discard() closes it with what was saved.
class AppearanceControlTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit AppearanceControlTarget(const ShellIpcContext& context);
    Q_INVOKABLE QJsonObject get() const;
    /// Writes one plain setting of the appearance store. A setting that has
    /// more steps has a function of its own.
    Q_INVOKABLE void set(const QString& key, const QVariant& value);
    Q_INVOKABLE void setPalette(const QString& name);
    Q_INVOKABLE void setColorMode(const QString& mode);
    Q_INVOKABLE QJsonObject toggleColorMode();
    Q_INVOKABLE void setWallpaper(const QString& path);
    Q_INVOKABLE void applyPreset(const QString& id);
    Q_INVOKABLE void moveWidget(const QString& id, const QString& region, int index);
    Q_INVOKABLE void apply();
    Q_INVOKABLE void discard();

    /// The keys that set() writes, sorted.
    [[nodiscard]] static QStringList plainKeys();

Q_SIGNALS:
    /// On the wire, the event of the same name carries `appearance`.
    void changed(const QJsonObject& appearance);
};

} // namespace PhosphorShellApp
