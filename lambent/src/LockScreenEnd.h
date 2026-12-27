// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

namespace PhosphorShellApp {

class SessionEnd;

/// The side of SessionEnd that the power menus of the lock screen use. QML has it as `LockScreenEndRegistry`, and
/// `ending` of LockPowerMenu.qml in Phosphor.Lock describes it. It gives no name and no reason of a program, because
/// anybody can read the lock screen.
///
/// Each monitor has a menu. The last one that asked owns the request, and only this one can cancel it or go on.
class LockScreenEnd final : public QObject
{
    Q_OBJECT
    /// The menu whose restart or shutdown something holds, or null.
    Q_PROPERTY(QObject* asker READ asker NOTIFY changed)
    /// No program blocks it, so the user can go on.
    Q_PROPERTY(bool onlyApps READ isOnlyApps NOTIFY changed)
    /// The number of the apps and programs.
    Q_PROPERTY(int count READ count NOTIFY changed)

public:
    explicit LockScreenEnd(SessionEnd* end);

    /// @p action is "reboot", "poweroff", "suspend" or "hibernate".
    Q_INVOKABLE void request(const QString& action, QObject* menu);
    /// The user goes on without the apps.
    Q_INVOKABLE void goOn(QObject* menu);
    /// The user canceled, also while the apps save.
    Q_INVOKABLE void cancel(QObject* menu);

    [[nodiscard]] QObject* asker() const;
    [[nodiscard]] bool isOnlyApps() const;
    [[nodiscard]] int count() const;

Q_SIGNALS:
    void changed();
    /// The action of @p menu did not start.
    void failed(QObject* menu, const QString& id, const QString& reason);
    /// The restart or the shutdown of @p menu waits no more, and nothing failed.
    void ended(QObject* menu);

private:
    void onMessageChanged();
    void onFailed(const QString& action, const QString& reason);
    /// Drops the request and tells its menu.
    void drop();
    void onMenuDestroyed(const QObject* menu);

    QPointer<SessionEnd> m_end;
    /// The menu that asked last for a restart or a shutdown.
    QObject* m_owner = nullptr;
    bool m_wasAsking = false;
    /// The user answers now, so the message does not go by itself.
    bool m_isAnswering = false;
};

} // namespace PhosphorShellApp
