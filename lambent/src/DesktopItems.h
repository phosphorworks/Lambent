// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/DesktopFolderModel.h>

#include <QByteArray>
#include <QConcatenateTablesProxyModel>

#include <memory>

namespace PhosphorShellApp {

class DesktopSettings;

/// What the desktop shows: the files of its folder, and then the trash. It is the one owner of the folder model, and
/// it follows the settings for the order and for the trash.
class DesktopItems : public QConcatenateTablesProxyModel
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopItems)
    /// False while the folder loads, and while it cannot be read.
    Q_PROPERTY(bool complete READ isComplete NOTIFY stateChanged)
    Q_PROPERTY(PhosphorServiceFiles::FolderState state READ state NOTIFY stateChanged)

public:
    /// The `fileName` of the trash. No file can have this name, and each file action refuses it.
    static const QByteArray kTrashName;
    [[nodiscard]] static QString trashLabel();

    /// `approvalStore` is the file with the apps that the user allowed. `settings` must live longer.
    DesktopItems(DesktopSettings& settings, const QString& approvalStore, QObject* parent = nullptr);
    ~DesktopItems() override;

    [[nodiscard]] const PhosphorServiceFiles::DesktopFolderModel& files() const;
    [[nodiscard]] bool isComplete() const;
    [[nodiscard]] PhosphorServiceFiles::FolderState state() const;
    /// The text of this icon. When it is gone, it is the name, safe to show.
    [[nodiscard]] QString labelOf(const QByteArray& fileName) const;

    /// Reads the folder again. It is for a change that the folder does not tell, such as a new app.
    void refresh();
    /// Makes the desktop folder when it does not exist. The files follow by themselves.
    Q_INVOKABLE void makeFolder();

Q_SIGNALS:
    void stateChanged();

private:
    class TrashRow;

    void applySettings();

    DesktopSettings& m_settings;
    PhosphorServiceFiles::DesktopFolderModel m_files;
    std::unique_ptr<TrashRow> m_trash;
};

} // namespace PhosphorShellApp
