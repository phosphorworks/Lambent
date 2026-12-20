// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

class QCoreApplication;

namespace Lambent {

/// Quit @p app from its event loop when the process gets SIGTERM or SIGINT.
///
/// Without this the default action of the signal ends the process at once:
/// no destructor runs, the popouts and the QML engine are not torn down, and
/// a leak checker never reports. A session manager and `systemctl stop` both
/// send SIGTERM.
///
/// The handler only writes one byte to a pipe, and a notifier of @p app reads
/// it and calls quit(). No signal is blocked, so a program that the shell
/// starts inherits nothing from this. The handler serves each signal once:
/// a second SIGTERM or SIGINT takes the default action and ends a shell that
/// hangs during its exit.
///
/// Call it once, after @p app exists. Returns false when the pipe or a
/// handler cannot be set up; the process then keeps the default actions.
bool installQuitSignals(QCoreApplication* app);

} // namespace Lambent
