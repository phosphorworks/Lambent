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
// spelling as its `surfacePath`. The daemon that stores the tree keeps an
// override of any other `shell` path through its open `shell` family, and the
// parse here leaves it out.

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
    return {decorationShellPhosphorBarPath(), decorationShellPhosphorPopoutPath(), decorationShellPhosphorPickerPath(),
            decorationShellPhosphorLockPath(), decorationShellPhosphorCheatsheetPath()};
}

/// Register the leaves with the decoration surface table of this process.
/// Call at startup, before ShellChrome parses the tree of the host, or the parse
/// drops the overrides at these paths.
inline void registerShellDecorationSurfaces()
{
    QList<PhosphorSurfaceShaders::DecorationSurface> rows;
    for (const QString& path : shellDecorationLeafPaths())
        rows.append({path});
    PhosphorSurfaceShaders::registerDecorationSurfaces(rows);
}

} // namespace PhosphorShellApp
