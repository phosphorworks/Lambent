// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileProperties.h>
#include <PhosphorShellDesktop/PictureSize.h>

#include <QByteArrayList>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <chrono>
#include <optional>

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

    /// How long a new count waits at least: after a change during the last one, and for a folder. For tests.
    void setPauses(std::chrono::milliseconds afterChange, std::chrono::milliseconds shortest);

private:
    [[nodiscard]] const PhosphorServiceFiles::FileEntry* entryOf(const QByteArray& name) const;
    [[nodiscard]] QByteArrayList presentOf(const QByteArrayList& names) const;
    /// What the icons themselves tell, without a look at the disk.
    [[nodiscard]] QVariantMap factsOf(const QByteArrayList& names) const;
    [[nodiscard]] QVariantMap values() const;
    [[nodiscard]] QStringList idsOf(const QByteArrayList& names) const;
    void set(const QString& fact, const QVariant& value);
    /// Starts to read what the icons do not tell.
    void read();
    void readAgain();
    void takeProperties(const PhosphorServiceFiles::FilePropertiesResult& result);
    /// The count ended. Nothing when a part has no size, also because it went away during the count.
    void endCount(std::optional<quint64> size);
    /// Starts the next count after a pause, when a file changed or a folder is there.
    void countLater(bool isSame);
    void stop();

    const DesktopItems& m_items;
    DesktopOpener& m_opener;
    DesktopDialogs& m_dialogs;
    const DesktopTrash& m_trash;
    PhosphorServiceFiles::FileProperties m_files;
    PhosphorShellDesktop::PictureSize m_picture;
    /// Joins the changes of one moment.
    QTimer m_again;
    /// The next count of the size: after a change that came during a count, and for a folder, whose content gives no
    /// change of its row.
    QTimer m_recount;

    /// The dialog. 0 is none.
    quint64 m_number = 0;
    QByteArrayList m_names;
    /// Which files the facts are about, in the order of `m_names`.
    QStringList m_ids;
    /// Of the only icon.
    qint64 m_changed = 0;
    /// As PropertiesDialog documents them.
    QVariantMap m_facts;
    /// The newest calls.
    quint64 m_fileRead = 0;
    quint64 m_pictureRead = 0;
    quint64 m_linkRead = 0;
    bool m_isCounting = false;
    /// A file changed during the count, so the size is old at its end.
    bool m_hasChange = false;
    QElapsedTimer m_countTime;
    /// The last pause before a new count of a folder that did not change. It gets longer with each such count.
    std::chrono::milliseconds m_pause{};
    std::chrono::milliseconds m_pauseAfterChange{1000};
    std::chrono::milliseconds m_shortestPause{5000};
    /// The last read failed, so the log has its reason.
    bool m_hasFailed = false;
};

} // namespace PhosphorShellApp
