// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorSurface/DecorationSurfaceRegistry.h>

#include <QList>
#include <QString>
#include <QStringList>

namespace PhosphorShellApp {

// The decoration surfaces that the shell draws: a family under the `shell`
// root of phosphor-surface, which isolates it from the baseline, so a global
// window chain never reaches the shell's chrome. ShellChrome resolves these
// paths, and the QML of a surface (in phosphor-shell-libs) binds the same
// spelling as its `surfacePath`. No surface of the shell binds the `osd` and
// `notification` paths, because the drawer of the bar draws both. They stay so
// that the parse keeps the overrides that a user stored there. The daemon that stores the tree keeps them
// through its open `shell` family, so only this process names them.

inline QString decorationShellPhosphorRootPath()
{
    return QStringLiteral("shell.phosphor");
}
inline QString decorationShellPhosphorBarPath()
{
    return QStringLiteral("shell.phosphor.bar");
}
inline QString decorationShellPhosphorPopoutPath()
{
    return QStringLiteral("shell.phosphor.popout");
}
inline QString decorationShellPhosphorOsdPath()
{
    return QStringLiteral("shell.phosphor.osd");
}
inline QString decorationShellPhosphorNotificationPath()
{
    return QStringLiteral("shell.phosphor.notification");
}
inline QString decorationShellPhosphorPickerPath()
{
    return QStringLiteral("shell.phosphor.picker");
}
inline QString decorationShellPhosphorLockPath()
{
    return QStringLiteral("shell.phosphor.lock");
}
inline QString decorationShellPhosphorCheatsheetPath()
{
    return QStringLiteral("shell.phosphor.cheatsheet");
}

/// The leaves above.
inline QStringList shellDecorationLeafPaths()
{
    return {decorationShellPhosphorBarPath(),       decorationShellPhosphorPopoutPath(),
            decorationShellPhosphorOsdPath(),       decorationShellPhosphorNotificationPath(),
            decorationShellPhosphorPickerPath(),    decorationShellPhosphorLockPath(),
            decorationShellPhosphorCheatsheetPath()};
}

/// Register the leaves with the decoration surface table of this process.
/// Call at startup, before ShellChrome parses the daemon's tree, or the parse
/// drops the overrides at these paths.
inline void registerShellDecorationSurfaces()
{
    QList<PhosphorSurfaceShaders::DecorationSurface> rows;
    for (const QString& path : shellDecorationLeafPaths())
        rows.append({path});
    PhosphorSurfaceShaders::registerDecorationSurfaces(rows);
}

} // namespace PhosphorShellApp
