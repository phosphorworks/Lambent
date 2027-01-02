// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileProperties.h>
#include <PhosphorShellDesktop/PictureSize.h>

#include <QByteArrayList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

namespace PhosphorServiceFiles {
struct AppLinkResult;
struct FileEntry;
} // namespace PhosphorServiceFiles

namespace PhosphorShellApp {

class DesktopDialogs;
class DesktopItems;
class DesktopOpener;
class DesktopTrash;

/// The dialog with the properties of icons: it collects the facts and follows the changes while the dialog is open.
/// What needs a disk comes later, and the dialog shows a row when its fact is there.
class DesktopProperties : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopProperties)

public:
    /// All must live longer.
    DesktopProperties(const DesktopItems& items, DesktopOpener& opener, DesktopDialogs& dialogs,
                      const DesktopTrash& trash, QObject* parent = nullptr);

    /// Shows the properties of these icons. A dialog of other ones goes away.
    Q_INVOKABLE void show(const QByteArrayList& names, const QString& monitor);

private:
    [[nodiscard]] const PhosphorServiceFiles::FileEntry* entryOf(const QByteArray& name) const;
    [[nodiscard]] QByteArrayList presentOf(const QByteArrayList& names) const;
    /// What the icons themselves tell, without a look at the disk.
    [[nodiscard]] QVariantMap factsOf(const QByteArrayList& names) const;
    [[nodiscard]] QVariantMap values() const;
    void set(const QString& fact, const QVariant& value);
    /// Starts to read what the icons do not tell.
    void read();
    void readAgain();
    void stop();

    const DesktopItems& m_items;
    DesktopOpener& m_opener;
    DesktopDialogs& m_dialogs;
    const DesktopTrash& m_trash;
    PhosphorServiceFiles::FileProperties m_files;
    PhosphorShellDesktop::PictureSize m_picture;
    /// Joins the changes of one moment.
    QTimer m_again;

    /// The dialog. 0 is none.
    quint64 m_number = 0;
    QByteArrayList m_names;
    /// As PropertiesDialog documents them.
    QVariantMap m_facts;
    /// The newest calls.
    quint64 m_fileRead = 0;
    quint64 m_pictureRead = 0;
    quint64 m_linkRead = 0;
};

} // namespace PhosphorShellApp
