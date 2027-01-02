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
        const bool isSame = values.contains(key) && dialog.values.value(key) == values.value(key);
        return dialog.kind == kind && (isSame || kind == Kind::EmptyTrash);
    });
    const Dialog dialog{++m_lastNumber, kind, monitor, values};
    const quint64 before = number();
    if (old == m_dialogs.end()) {
        m_dialogs.append(dialog);
        tell(before);
    } else {
        const quint64 replaced = std::exchange(*old, dialog).number;
        tell(before);
        Q_EMIT closed(replaced);
    }
    return dialog.number;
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
