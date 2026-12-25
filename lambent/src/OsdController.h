// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QDeadlineTimer>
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
    // also draws a text, which has showText(), and a power profile and a
    // track, which only shell.qml opens.
    [[nodiscard]] static const QStringList& kinds();

    // Host fan-out. A host is any object with
    // show(kind, value, active, targetScreen) -> bool and
    // showText(icon, text, targetScreen) -> bool. Attaching twice is a no-op,
    // and a dead host is dropped on the next display.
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

    // A service answers a command in this time, or it did not do it.
    static constexpr int kAnswerMs = 2000;

    // A service tells each change of its value, also one that a command has
    // shown already. The host calls takeExpected() before it shows a change
    // that a service tells. True: the command showed it. The answer to one
    // command also ends the wait for those before it.
    void expect(const QString& kind, int value);
    Q_INVOKABLE bool takeExpected(const QString& kind, int value);
    // The service refused what it was asked for.
    void forgetExpected(const QString& kind);
    // A command that reads a service can find a change that nobody told. While
    // this is on, takeExpected() is true for each change.
    void setReading(bool reading);

    // Shows a line of text with an icon, as show() does with a value.
    Q_INVOKABLE bool showText(const QString& icon, const QString& text, const QString& targetScreen = QString());

private:
    // Calls `function` of each host. Returns true when one of them shows it.
    template<typename... Arguments>
    bool ask(const char* function, const Arguments&... arguments);

    struct Expected
    {
        QString kind;
        int value = 0;
        QDeadlineTimer until;
    };
    QList<Expected> m_expected;
    bool m_reading = false;
    QList<QPointer<QObject>> m_hosts;
};

} // namespace PhosphorShellApp
