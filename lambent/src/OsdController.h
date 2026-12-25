// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

namespace PhosphorShellApp {

// The broker for the on-screen displays, installed as the `OsdRegistry`
// context property by src/main.cpp. The `osd` IPC target calls show(), which
// checks the kind and forwards the request to every attached host. The host
// draws: shell.qml attaches a bridge that opens OsdDrawerPanel in the drawer
// of the bar. Hosts are held through QPointer so a hot reload that destroys
// them leaves no dangling entry.
class OsdController : public QObject
{
    Q_OBJECT

public:
    explicit OsdController(QObject* parent = nullptr);
    ~OsdController() override;

    // The kinds that show() accepts. OsdDrawerPanel draws each of them. It
    // also draws a power profile and a track, which need more than a value,
    // so only shell.qml opens those.
    [[nodiscard]] static const QStringList& kinds();

    // Host fan-out. A host is any object with
    // show(kind, value, active, targetScreen) -> bool. Attaching twice is
    // a no-op, and a dead host is dropped on the next show().
    Q_INVOKABLE void attachHost(QObject* host);
    Q_INVOKABLE void detachHost(QObject* host);
    [[nodiscard]] int hostCount() const;

    // Trigger an OSD on every attached host. `targetScreen` "" means every
    // screen, and the host applies it. For the stateful kinds (mic, caps) a
    // value of 0 reads as off and non-zero as on. `muted` is for the volume and
    // the microphone, which then show as off. Returns true when at least
    // one host accepted the trigger, and false for an unknown kind, so the
    // caller on the wire sees the failure.
    Q_INVOKABLE bool show(const QString& kind, int value, bool muted = false, const QString& targetScreen = QString());

private:
    QList<QPointer<QObject>> m_hosts;
};

} // namespace PhosphorShellApp
