// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CompositorProcess.h"

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QGuiApplication>

#include <sys/socket.h>
#include <wayland-client-core.h>

#include <utility>

namespace PhosphorShellApp {

qint64 peerProcessId(int socket)
{
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (::getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0 || size != sizeof(peer)) {
        return 0;
    }
    return peer.pid;
}

qint64 compositorProcessId()
{
#if QT_CONFIG(wayland)
    if (const auto* const app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        if (const auto* const native = app->nativeInterface<QNativeInterface::QWaylandApplication>();
            native && native->display()) {
            return peerProcessId(wl_display_get_fd(native->display()));
        }
    }
#endif
    return 0;
}

void askForProcess(const QDBusConnection& bus, const QString& sender, qint64 processId, QObject* context,
                   std::function<void()> isIt)
{
    if (processId <= 0 || !sender.startsWith(QLatin1Char(':'))) {
        return;
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("GetConnectionUnixProcessID"));
    call << sender;
    auto* const watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), context);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context,
                     [processId, isIt = std::move(isIt)](QDBusPendingCallWatcher* done) {
                         done->deleteLater();
                         const QDBusPendingReply<uint> reply = *done;
                         if (!reply.isError() && qint64(reply.value()) == processId) {
                             isIt();
                         }
                     });
}

} // namespace PhosphorShellApp
