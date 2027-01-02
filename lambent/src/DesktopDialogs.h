// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantMap>

namespace PhosphorShellApp {

/// The dialogs of the desktop that wait for the user, and which one shows. It knows only plain values: the owner of a
/// dialog fills them, and gets the answer with the number.
class DesktopDialogs : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopDialogs)
    /// The dialog that shows. 0 is none.
    Q_PROPERTY(quint64 number READ number NOTIFY numberChanged)
    /// The name of its kind, such as "AllowLaunch".
    Q_PROPERTY(QString kind READ kind NOTIFY numberChanged)
    /// The monitor on which the user started the action. Empty when nobody knows it.
    Q_PROPERTY(QString monitor READ monitor NOTIFY numberChanged)
    Q_PROPERTY(QVariantMap values READ values NOTIFY valuesChanged)

public:
    enum class Kind : quint8 {
        /// `info`, `storeUsable`.
        AllowLaunch,
        /// `label`, `count`, `mimeType`, `typeText`, `apps`.
        OpenWith,
        /// `label`, `isFolder`, `count`.
        NoTrash,
        /// `list`, as EmptyTrashDialog needs it.
        EmptyTrash,
        /// `apps`.
        LinkToApp,
        /// `name` and `address`, as the user typed them.
        LinkToLocation,
        /// `fileName`, `facts`, `previewPath`. It asks nothing, so each question comes before it.
        Properties,
    };
    Q_ENUM(Kind)

    using QObject::QObject;

    [[nodiscard]] quint64 number() const;
    [[nodiscard]] QString kind() const;
    [[nodiscard]] QString monitor() const;
    [[nodiscard]] QVariantMap values() const;

    /// Shows this dialog after those that wait already. The result is its number. When its question waits or shows
    /// already, it takes the place of the old one: that is one of the same kind with the same `fileName` in `values`,
    /// and each one of a kind that the user opens only one time: `EmptyTrash`, `LinkToApp`, `LinkToLocation` and
    /// `Properties`.
    quint64 show(Kind kind, const QString& monitor, const QVariantMap& values);
    /// New values for a dialog that shows or waits. Another number does nothing.
    void setValues(quint64 number, const QVariantMap& values);
    /// The user is done with it, or its question is not true any more. Another number does nothing.
    Q_INVOKABLE void close(quint64 number);
    void closeAll();

Q_SIGNALS:
    /// At the end of each show(), also when the new dialog waits.
    void asked();
    void numberChanged();
    void valuesChanged();
    void closed(quint64 number);

private:
    struct Dialog
    {
        quint64 number = 0;
        Kind kind = Kind::AllowLaunch;
        QString monitor;
        QVariantMap values;
    };

    void tell(quint64 before);

    /// The first one shows.
    QList<Dialog> m_dialogs;
    quint64 m_lastNumber = 0;
};

} // namespace PhosphorShellApp
