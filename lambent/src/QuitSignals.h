// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

class QCoreApplication;

namespace Lambent {

/// Quit @p app from its event loop when the process gets SIGTERM, SIGINT or SIGHUP.
///
/// Without this the default action of the signal ends the process at once:
/// no destructor runs, the popouts and the QML engine are not torn down, and
/// a leak checker never reports. A session manager and `systemctl stop` both
/// send SIGTERM. A terminal that closes sends SIGHUP to the programs in it.
/// A SIGHUP that the process ignores at its start, as under `nohup`, stays ignored.
///
/// The handler writes one byte to a pipe, and a notifier of @p app reads it
/// and calls quit(). No signal is blocked, so a program that the shell starts
/// inherits nothing from this. After the first signal of any kind, SIGTERM and
/// SIGINT take the default action. So one of them ends a shell that hangs
/// during its exit. A terminal that closes can send SIGHUP two times, so
/// another SIGHUP does not stop the exit.
///
/// Call it once, after @p app exists. Returns false when the pipe or a
/// handler cannot be set up; the process then keeps the present actions.
bool installQuitSignals(QCoreApplication* app);

} // namespace Lambent
