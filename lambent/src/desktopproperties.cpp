// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopProperties.h"

#include "DesktopDialogs.h"
#include "DesktopItems.h"
#include "DesktopOpener.h"
#include "DesktopTrash.h"

#include <PhosphorServiceFiles/FileName.h>
#include <PhosphorShellDesktop/IconKind.h>

#include <QLoggingCategory>

#include <algorithm>
#include <chrono>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcDesktopProperties, "phosphorshell.desktop.properties")
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::AppLinkResult;
using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::displayText;
using PhosphorServiceFiles::EntryKind;
using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileEntry;
using PhosphorServiceFiles::FileProperties;
using PhosphorServiceFiles::FilePropertiesResult;
using PhosphorServiceFiles::toText;
using PhosphorShellDesktop::PictureSize;
namespace IconKind = PhosphorShellDesktop::IconKind;

namespace {

using namespace std::chrono_literals;

/// Before a new count of a folder that does not change.
constexpr std::chrono::milliseconds kLongestPause = 5min;

/// A link to an app or to a location. Its dialog tells what it starts, and not the facts of the small file itself.
bool isDesktopFile(const FileEntry& entry)
{
    return entry.kind == EntryKind::AppLink || entry.kind == EntryKind::LocationLink;
}

bool isPlainPicture(const FileEntry& entry)
{
    return entry.kind == EntryKind::Picture && !entry.isSymlink && !entry.path.isEmpty();
}

} // namespace

DesktopProperties::DesktopProperties(const DesktopItems& items, DesktopOpener& opener, DesktopDialogs& dialogs,
                                     const DesktopTrash& trash, QObject* parent)
    : QObject(parent)
    , m_items(items)
    , m_opener(opener)
    , m_dialogs(dialogs)
    , m_trash(trash)
{
    const DesktopFolderModel& files = items.files();
    m_files.setFolder(files.folder());
    m_again.setSingleShot(true);
    m_again.setInterval(100ms);
    m_recount.setSingleShot(true);
    connect(&m_recount, &QTimer::timeout, this, &DesktopProperties::read);

    connect(&files, &DesktopFolderModel::folderChanged, this, [this, &files] {
        m_files.setFolder(files.folder());
    });
    connect(&files, &DesktopFolderModel::dataChanged, this,
            [this, &files](const QModelIndex& first, const QModelIndex& last) {
                const bool isShown = std::ranges::any_of(m_names, [&](const QByteArray& name) {
                    const int row = files.rowOf(name);
                    return row >= first.row() && row <= last.row();
                });
                if (isShown && !m_again.isActive()) {
                    m_again.start();
                }
            });
    connect(&files, &DesktopFolderModel::rowsRemoved, this, [this] {
        if (m_number != 0 && !m_again.isActive()) {
            m_again.start();
        }
    });
    connect(&m_again, &QTimer::timeout, this, &DesktopProperties::readAgain);
    connect(&trash, &DesktopTrash::countChanged, this, [this] {
        if (m_names == QByteArrayList{DesktopItems::kTrashName}) {
            set(QStringLiteral("items"), m_trash.count());
        }
    });
    connect(&dialogs, &DesktopDialogs::closed, this, [this](quint64 number) {
        if (number == m_number) {
            stop();
        }
    });

    connect(&m_files, &FileProperties::found, this, [this](const FilePropertiesResult& result) {
        if (result.id == m_fileRead) {
            takeProperties(result);
        }
    });
    connect(&m_files, &FileProperties::sized, this, [this](quint64 id, quint64 size) {
        if (id == m_fileRead) {
            endCount(size);
        }
    });
    connect(&m_files, &FileProperties::unsized, this, [this](quint64 id) {
        if (id == m_fileRead) {
            endCount({});
        }
    });
    connect(&m_picture, &PictureSize::sized, this, [this](quint64 id, int width, int height) {
        if (id == m_pictureRead) {
            set(QStringLiteral("pictureWidth"), width);
            set(QStringLiteral("pictureHeight"), height);
        }
    });
    connect(&opener, &DesktopOpener::linkRead, this, [this](const AppLinkResult& result) {
        if (m_linkRead != 0 && result.id == m_linkRead) {
            set(QStringLiteral("commandText"), result.info.commandText);
        }
    });
}

void DesktopProperties::show(const QByteArrayList& names, const QString& monitor)
{
    const QByteArrayList present = presentOf(names);
    if (present.isEmpty()) {
        return;
    }
    stop();
    m_names = present;
    m_ids = idsOf(present);
    m_facts = factsOf(present);
    m_number = m_dialogs.show(DesktopDialogs::Kind::Properties, monitor, values());
    read();
}

const FileEntry* DesktopProperties::entryOf(const QByteArray& name) const
{
    const int row = m_items.files().rowOf(name);
    return row < 0 ? nullptr : &m_items.files().entries()[size_t(row)];
}

QByteArrayList DesktopProperties::presentOf(const QByteArrayList& names) const
{
    QByteArrayList present = names;
    present.removeIf([this](const QByteArray& name) {
        return name != DesktopItems::kTrashName && !entryOf(name);
    });
    return present;
}

QVariantMap DesktopProperties::factsOf(const QByteArrayList& names) const
{
    const QString folder = displayText(m_items.files().folder());
    if (names.size() > 1) {
        qsizetype folders = 0;
        qsizetype files = 0;
        for (const QByteArray& name : names) {
            if (const FileEntry* const entry = entryOf(name)) {
                ++(entry->kind == EntryKind::Folder ? folders : files);
            }
        }
        return {{QStringLiteral("count"), names.size()},
                {QStringLiteral("folders"), folders},
                {QStringLiteral("files"), files},
                {QStringLiteral("folder"), folder}};
    }
    const QByteArray& name = names.constFirst();
    QVariantMap facts{{QStringLiteral("label"), m_items.labelOf(name)}};
    const FileEntry* const entry = entryOf(name);
    if (!entry) {
        facts.insert(QStringLiteral("kind"), int(IconKind::Trash));
        facts.insert(QStringLiteral("items"), m_trash.count());
        return facts;
    }
    facts.insert(QStringLiteral("kind"), int(entry->kind));
    if (isDesktopFile(*entry)) {
        facts.insert(QStringLiteral("path"), displayText(entry->path));
        if (entry->kind == EntryKind::AppLink) {
            // An app of the system needs no approval, so there is nothing to switch.
            if (!entry->isSystemApp) {
                facts.insert(QStringLiteral("mayLaunch"), entry->mayLaunch);
            }
        } else {
            facts.insert(QStringLiteral("url"), displayText(entry->url));
        }
        return facts;
    }
    facts.insert(QStringLiteral("folder"), folder);
    if (entry->isSymlink) {
        // The time of the row is that of the original.
        facts.insert(QStringLiteral("linkTarget"), displayText(entry->linkTarget));
    } else {
        facts.insert(QStringLiteral("modified"), entry->modified);
    }
    return facts;
}

QStringList DesktopProperties::idsOf(const QByteArrayList& names) const
{
    QStringList ids;
    for (const QByteArray& name : names) {
        const FileEntry* const entry = entryOf(name);
        ids.append(entry ? toText(entry->id) : QString());
    }
    return ids;
}

QVariantMap DesktopProperties::values() const
{
    const FileEntry* const entry = m_names.size() == 1 ? entryOf(m_names.constFirst()) : nullptr;
    return {{QStringLiteral("fileName"), m_names.value(0)},
            {QStringLiteral("facts"), m_facts},
            {QStringLiteral("previewPath"), entry && isPlainPicture(*entry) ? entry->path : QString()}};
}

void DesktopProperties::set(const QString& fact, const QVariant& value)
{
    m_facts.insert(fact, value);
    m_dialogs.setValues(m_number, values());
}

void DesktopProperties::read()
{
    m_fileRead = 0;
    m_pictureRead = 0;
    m_linkRead = 0;
    m_isCounting = false;
    m_hasChange = false;
    m_recount.stop();
    m_files.stop();
    m_picture.stop();
    const FileEntry* const only = m_names.size() == 1 ? entryOf(m_names.constFirst()) : nullptr;
    m_changed = only ? only->changed : 0;
    if (only && only->kind == EntryKind::AppLink) {
        m_linkRead = m_opener.readLink(only->fileName);
    }
    if (only && isPlainPicture(*only)) {
        m_pictureRead = m_picture.read(only->path);
    }
    // Nobody counts the bytes of the trash, so a size would be that of a part.
    if (m_names.contains(DesktopItems::kTrashName) || (only && (isDesktopFile(*only) || only->isSymlink))) {
        return;
    }
    m_fileRead = m_files.read(m_names, m_ids);
    m_isCounting = true;
    m_countTime.start();
}

void DesktopProperties::takeProperties(const FilePropertiesResult& result)
{
    // Each fact that does not come now can be about an older state.
    for (const QString& fact : {QStringLiteral("typeText"), QStringLiteral("canRead"), QStringLiteral("canChange")}) {
        m_facts.remove(fact);
    }
    if (result.error != FileActionError::NoError) {
        if (!std::exchange(m_hasFailed, true)) {
            qCWarning(lcDesktopProperties) << "no properties:" << result.reason;
        }
        m_isCounting = false;
        // The error can go away with no change of the row.
        countLater(m_facts.remove(QStringLiteral("size")) == 0);
    } else {
        m_hasFailed = false;
        m_facts.insert(QStringLiteral("typeText"), result.typeText);
        if (result.isAccessKnown) {
            m_facts.insert(QStringLiteral("canRead"), result.canRead);
            m_facts.insert(QStringLiteral("canChange"), result.canChange);
        }
    }
    m_dialogs.setValues(m_number, values());
}

void DesktopProperties::endCount(std::optional<quint64> size)
{
    const QString fact = QStringLiteral("size");
    const QVariant now = size ? QVariant(*size) : QVariant();
    const bool isSame = m_facts.value(fact) == now;
    m_isCounting = false;
    if (size) {
        m_facts.insert(fact, now);
    } else {
        m_facts.remove(fact);
    }
    countLater(isSame);
    m_dialogs.setValues(m_number, values());
}

void DesktopProperties::setPauses(std::chrono::milliseconds afterChange, std::chrono::milliseconds shortest)
{
    m_pauseAfterChange = afterChange;
    m_shortestPause = shortest;
}

void DesktopProperties::countLater(bool isSame)
{
    if (m_hasChange) {
        // The pause keeps the disk free while a file grows.
        m_recount.start(m_pauseAfterChange);
        return;
    }
    const bool hasFolder = std::ranges::any_of(m_names, [this](const QByteArray& name) {
        const FileEntry* const entry = entryOf(name);
        return entry && entry->kind == EntryKind::Folder;
    });
    if (hasFolder) {
        // The dialog can be open for hours, also behind the lock. So a large folder does not keep the disk busy.
        const auto longer = isSame ? std::min(2 * m_pause, kLongestPause) : 0ms;
        m_pause = std::max({m_shortestPause, longer, 10 * std::chrono::milliseconds(m_countTime.elapsed())});
        m_recount.start(m_pause);
    }
}

void DesktopProperties::readAgain()
{
    const QByteArrayList present = presentOf(m_names);
    if (present.isEmpty()) {
        m_dialogs.close(m_number);
        return;
    }
    const QStringList ids = idsOf(present);
    const QVariantMap facts = factsOf(present);
    // A write into the file can make another kind of it, which has other facts.
    const QString kind = QStringLiteral("kind");
    const bool isOther = present != m_names || ids != m_ids || facts.value(kind) != m_facts.value(kind);
    const FileEntry* const only = present.size() == 1 ? entryOf(present.constFirst()) : nullptr;
    if (isOther) {
        m_facts.clear();
    } else if (only && only->changed != m_changed) {
        // No signal comes for a picture that is broken now.
        m_facts.remove(QStringLiteral("pictureWidth"));
        m_facts.remove(QStringLiteral("pictureHeight"));
    }
    m_names = present;
    m_ids = ids;
    // The old size of the same file stays until the new one comes, so its row does not go away for a moment.
    // A link can lead to an app of the system now, which has no switch.
    m_facts.remove(QStringLiteral("mayLaunch"));
    m_facts.insert(facts);
    m_dialogs.setValues(m_number, values());
    if (!isOther && (m_isCounting || m_hasChange)) {
        // A new read would start the count at zero, and a file that grows would never get a size. After the count, its
        // pause runs.
        m_hasChange = true;
        return;
    }
    read();
}

void DesktopProperties::stop()
{
    m_number = 0;
    m_names.clear();
    m_ids.clear();
    m_facts.clear();
    m_isCounting = false;
    m_hasChange = false;
    m_pause = {};
    m_hasFailed = false;
    m_fileRead = 0;
    m_pictureRead = 0;
    m_linkRead = 0;
    m_again.stop();
    m_recount.stop();
    m_files.stop();
    m_picture.stop();
}

} // namespace PhosphorShellApp
