// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "LockScreenEnd.h"

#include "PhosphorShellI18n.h"
#include "SessionEnd.h"

#include <QScopedValueRollback>

#include <utility>

namespace PhosphorShellApp {

LockScreenEnd::LockScreenEnd(SessionEnd* end)
    : m_end(end)
{
    connect(end, &SessionEnd::messageChanged, this, &LockScreenEnd::onMessageChanged);
    connect(end, &SessionEnd::failedOnLockScreen, this, &LockScreenEnd::onFailed);
    connect(end, &SessionEnd::lockScreenLeft, this, &LockScreenEnd::drop);
}

void LockScreenEnd::request(const QString& action, QObject* menu)
{
    if (!m_end || !menu) {
        return;
    }
    if (action == QLatin1StringView("suspend") || action == QLatin1StringView("hibernate")) {
        // It ends nothing, so it has no owner. Each one answers its own menu.
        m_end->sleepOnLockScreen(action, [self = QPointer(this), menu = QPointer(menu), action](const QString& reason) {
            if (self && menu) {
                Q_EMIT self->failed(menu, action, reason);
            }
        });
        return;
    }
    connect(menu, &QObject::destroyed, this, &LockScreenEnd::onMenuDestroyed, Qt::UniqueConnection);
    if (m_end->isRunning()) {
        // The request that runs keeps its menu.
        Q_EMIT failed(menu, action, PhosphorI18n::tr("Something went wrong. Try again."));
        return;
    }
    drop();
    m_owner = menu;
    m_end->askOnLockScreen(action);
}

void LockScreenEnd::goOn(QObject* menu)
{
    if (menu && menu == asker() && isOnlyApps()) {
        const QScopedValueRollback answering(m_isAnswering, true);
        m_end->goOn();
    }
}

void LockScreenEnd::cancel(QObject* menu)
{
    if (menu && menu == m_owner) {
        m_owner = nullptr;
        if (m_end) {
            m_end->cancelOnLockScreen();
        }
    }
}

void LockScreenEnd::drop()
{
    if (QObject* const menu = std::exchange(m_owner, nullptr)) {
        if (m_end) {
            m_end->cancelOnLockScreen();
        }
        Q_EMIT ended(menu);
    }
}

void LockScreenEnd::onMenuDestroyed(const QObject* menu)
{
    if (m_owner == menu) {
        m_owner = nullptr;
        if (m_end) {
            m_end->cancelOnLockScreen();
        }
    }
}

void LockScreenEnd::onMessageChanged()
{
    const bool isAsking = m_end && m_end->isAskingOnLockScreen();
    const bool isOver = std::exchange(m_wasAsking, isAsking) && !isAsking && !m_isAnswering;
    Q_EMIT changed();
    // The last holder let go, or another end of the session goes first.
    if (isOver) {
        drop();
    }
}

void LockScreenEnd::onFailed(const QString& action, const QString& reason)
{
    if (QObject* const menu = std::exchange(m_owner, nullptr)) {
        Q_EMIT failed(menu, action, reason);
    }
}

QObject* LockScreenEnd::asker() const
{
    return m_end && m_end->isAskingOnLockScreen() ? m_owner : nullptr;
}

bool LockScreenEnd::isOnlyApps() const
{
    return m_end && m_end->isHeldByAppsOnly();
}

int LockScreenEnd::count() const
{
    return m_end ? static_cast<int>(m_end->holders().size()) : 0;
}

} // namespace PhosphorShellApp
