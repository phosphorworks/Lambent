// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopItems.h"

#include "DesktopSettings.h"

#include <PhosphorServiceFiles/FileName.h>
#include <PhosphorShellDesktop/IconKind.h>

#include <QAbstractListModel>

namespace PhosphorShellApp {

using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::FolderState;
using PhosphorServiceFiles::SortKey;

const QByteArray DesktopItems::kTrashName = QByteArrayLiteral(".");

QString DesktopItems::trashLabel()
{
    return tr("Trash");
}

/// One row for the trash, or none. It has the roles of the folder model that an icon reads.
class DesktopItems::TrashRow : public QAbstractListModel
{
public:
    void setShown(bool shown)
    {
        if (m_isShown == shown) {
            return;
        }
        if (shown) {
            beginInsertRows({}, 0, 0);
            m_isShown = true;
            endInsertRows();
        } else {
            beginRemoveRows({}, 0, 0);
            m_isShown = false;
            endRemoveRows();
        }
    }

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override
    {
        return !parent.isValid() && m_isShown ? 1 : 0;
    }

    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override
    {
        if (!checkIndex(index, CheckIndexOption::IndexIsValid)) {
            return {};
        }
        switch (role) {
        case DesktopFolderModel::FileNameRole:
            return kTrashName;
        case DesktopFolderModel::NameRole:
        case DesktopFolderModel::LabelRole:
            return trashLabel();
        case DesktopFolderModel::KindRole:
            return int(PhosphorShellDesktop::IconKind::Trash);
        case DesktopFolderModel::PathRole:
        case DesktopFolderModel::IconRole:
        case DesktopFolderModel::FileIdRole:
            return QString();
        case DesktopFolderModel::ModifiedRole:
        case DesktopFolderModel::ChangedRole:
            return 0.0;
        case DesktopFolderModel::IsSymlinkRole:
        case DesktopFolderModel::MayLaunchRole:
            return false;
        default:
            return {};
        }
    }

private:
    bool m_isShown = false;
};

DesktopItems::DesktopItems(DesktopSettings& settings, const QString& approvalStore, QObject* parent)
    : QConcatenateTablesProxyModel(parent)
    , m_settings(settings)
    , m_trash(std::make_unique<TrashRow>())
{
    m_files.setApprovalStore(approvalStore);
    applySettings();
    connect(&settings, &DesktopSettings::changed, this, &DesktopItems::applySettings);
    connect(&m_files, &DesktopFolderModel::stateChanged, this, &DesktopItems::stateChanged);
    addSourceModel(&m_files);
    addSourceModel(m_trash.get());
}

DesktopItems::~DesktopItems()
{
    // The base class outlives both models.
    removeSourceModel(m_trash.get());
    removeSourceModel(&m_files);
}

const DesktopFolderModel& DesktopItems::files() const
{
    return m_files;
}

bool DesktopItems::isComplete() const
{
    return m_files.state() == FolderState::Ready;
}

FolderState DesktopItems::state() const
{
    return m_files.state();
}

QString DesktopItems::labelOf(const QByteArray& fileName) const
{
    if (fileName == kTrashName) {
        return trashLabel();
    }
    const QModelIndex index = m_files.index(m_files.rowOf(fileName));
    return index.isValid() ? index.data(DesktopFolderModel::LabelRole).toString()
                           : PhosphorServiceFiles::displayText(QString::fromUtf8(fileName));
}

void DesktopItems::refresh()
{
    m_files.refresh();
}

void DesktopItems::makeFolder()
{
    m_files.makeFolder();
}

void DesktopItems::applySettings()
{
    const auto key = [this] {
        switch (m_settings.sortKey()) {
        case DesktopSettings::SortKey::Type:
            return SortKey::Type;
        case DesktopSettings::SortKey::Size:
            return SortKey::Size;
        case DesktopSettings::SortKey::Date:
            return SortKey::Modified;
        case DesktopSettings::SortKey::Name:
            break;
        }
        return SortKey::Name;
    };
    m_files.setSortKey(key());
    m_files.setSortReversed(m_settings.reverseOrder());
    m_files.setFoldersFirst(m_settings.foldersFirst());
    m_trash->setShown(m_settings.trashShown());
}

} // namespace PhosphorShellApp
