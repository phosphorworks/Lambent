// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopDialogs.h"

#include <QMetaEnum>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

quint64 DesktopDialogs::number() const
{
    return m_dialogs.isEmpty() ? 0 : m_dialogs.constFirst().number;
}

QString DesktopDialogs::kind() const
{
    return m_dialogs.isEmpty()
        ? QString()
        : QString::fromLatin1(QMetaEnum::fromType<Kind>().valueToKey(int(m_dialogs.constFirst().kind)));
}

QString DesktopDialogs::monitor() const
{
    return m_dialogs.isEmpty() ? QString() : m_dialogs.constFirst().monitor;
}

QVariantMap DesktopDialogs::values() const
{
    return m_dialogs.isEmpty() ? QVariantMap() : m_dialogs.constFirst().values;
}

quint64 DesktopDialogs::show(Kind kind, const QString& monitor, const QVariantMap& values)
{
    const QString key = QStringLiteral("fileName");
    const auto old = std::ranges::find_if(m_dialogs, [&](const Dialog& dialog) {
        return dialog.kind == kind && values.contains(key) && dialog.values.value(key) == values.value(key);
    });
    const quint64 replaced = old == m_dialogs.end() ? 0 : old->number;
    const quint64 number = ++m_lastNumber;
    const quint64 before = this->number();
    m_dialogs.append({number, kind, monitor, values});
    if (replaced == 0) {
        tell(before);
    } else {
        close(replaced);
    }
    return number;
}

void DesktopDialogs::close(quint64 number)
{
    const quint64 before = this->number();
    if (m_dialogs.removeIf([number](const Dialog& dialog) {
            return dialog.number == number;
        })
        == 0) {
        return;
    }
    tell(before);
    Q_EMIT closed(number);
}

void DesktopDialogs::closeAll()
{
    const quint64 before = number();
    const QList<Dialog> dialogs = std::exchange(m_dialogs, {});
    tell(before);
    for (const Dialog& dialog : dialogs) {
        Q_EMIT closed(dialog.number);
    }
}

void DesktopDialogs::tell(quint64 before)
{
    if (number() != before) {
        Q_EMIT numberChanged();
        Q_EMIT valuesChanged();
    }
}

} // namespace PhosphorShellApp
