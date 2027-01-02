// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

/// A value for XDG_DATA_DIRS that has the file types of this computer and none of its apps. The links to them go to
/// `folder`. Qt reads the folders of the types again after some seconds. With no types there, a file has another type
/// from then on, and the result of the test depends on the time. Call it before XDG_DATA_DIRS changes.
inline QByteArray fileTypesOnly(const QString& folder)
{
    QStringList folders{folder};
    const QStringList types = QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, QStringLiteral("mime"),
                                                        QStandardPaths::LocateDirectory);
    for (const QString& path : types) {
        const QString data = folder + QLatin1Char('/') + QString::number(folders.size());
        if (QDir().mkpath(data) && QFile::link(path, data + QStringLiteral("/mime"))) {
            folders.append(data);
        }
    }
    return QFile::encodeName(folders.join(QLatin1Char(':')));
}
