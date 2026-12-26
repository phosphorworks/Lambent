// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace PhosphorShell {
class ShellEngine;
}
namespace PhosphorTheme {
class AppearanceStore;
}

namespace PhosphorShellApp {

class NotificationController;
class ShellScene;

/// Makes @p store follow the edits of the user in its file, and sends a notification for each save with a mistake.
///
/// While the session is locked, or while @p scene still uses its lock, the store does not take the file. The change and
/// the message come after that. A save can also make @p engine load the scene again, and the message then comes after
/// the reload. Call it one time, when the scene can show a notification and tells whether the session is locked. The
/// other objects must live until the event loop ends.
void followAppearanceFile(PhosphorTheme::AppearanceStore& store, const ShellScene& scene,
                          PhosphorShell::ShellEngine& engine, NotificationController& notifications);

} // namespace PhosphorShellApp
