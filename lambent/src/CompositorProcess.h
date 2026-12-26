// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDBusConnection>
#include <QString>
#include <QtTypes>

#include <functional>

class QObject;

namespace PhosphorShellApp {

/// The process at the other end of the Unix socket @p socket, from the kernel. For a connection to a server, it is the
/// process that opened the server's socket. It is 0 when the kernel does not tell it.
[[nodiscard]] qint64 peerProcessId(int socket);

/// The process of the compositor of this session, from the Wayland connection of the application. No other program can
/// take its place. It is 0 without a Wayland connection.
[[nodiscard]] qint64 compositorProcessId();

/// Asks @p bus for the process of @p sender, a unique bus name. Calls @p isIt when that is @p processId, and calls
/// nothing for another process, for a failure and after the end of @p context.
void askForProcess(const QDBusConnection& bus, const QString& sender, qint64 processId, QObject* context,
                   std::function<void()> isIt);

} // namespace PhosphorShellApp
