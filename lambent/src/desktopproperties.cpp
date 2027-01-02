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
    using namespace std::chrono_literals;
    const DesktopFolderModel& files = items.files();
    m_files.setFolder(files.folder());
    m_again.setSingleShot(true);
    m_again.setInterval(100ms);

    connect(&files, &DesktopFolderModel::folderChanged, this, [this, &files] {
        m_files.setFolder(files.folder());
    });
    connect(&files, &DesktopFolderModel::dataChanged, this,
            [this, &files](const QModelIndex& first, const QModelIndex& last) {
                const bool isShown = std::ranges::any_of(m_names, [&](const QByteArray& name) {
                    const int row = files.rowOf(name);
                    return row >= first.row() && row <= last.row();
                });
                if (isShown) {
                    m_again.start();
                }
            });
    connect(&files, &DesktopFolderModel::rowsRemoved, this, [this] {
        if (m_number != 0) {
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
        if (result.id != m_fileRead) {
            return;
        }
        if (result.error != FileActionError::NoError) {
            // A file that changed or went away gives a change of its row too, and then a new read.
            qCDebug(lcDesktopProperties) << "no properties:" << result.reason;
            return;
        }
        // When a part of it cannot be read now, no new size comes, and the old one is not true any more.
        m_facts.remove(QStringLiteral("size"));
        set(QStringLiteral("typeText"), result.typeText);
        if (result.isAccessKnown) {
            set(QStringLiteral("canRead"), result.canRead);
            set(QStringLiteral("canChange"), result.canChange);
        }
    });
    connect(&m_files, &FileProperties::sized, this, [this](quint64 id, quint64 size) {
        if (id == m_fileRead) {
            set(QStringLiteral("size"), size);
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
            facts.insert(QStringLiteral("mayLaunch"), entry->mayLaunch);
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
    const FileEntry* const only = m_names.size() == 1 ? entryOf(m_names.constFirst()) : nullptr;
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
    QStringList ids;
    for (const QByteArray& name : std::as_const(m_names)) {
        const FileEntry* const entry = entryOf(name);
        ids.append(entry ? toText(entry->id) : QString());
    }
    m_fileRead = m_files.read(m_names, ids);
}

void DesktopProperties::readAgain()
{
    const QByteArrayList present = presentOf(m_names);
    if (present.isEmpty()) {
        m_dialogs.close(m_number);
        return;
    }
    const QVariantMap facts = factsOf(present);
    const auto isNew = [&](const QString& fact) {
        return facts.value(fact) != m_facts.value(fact);
    };
    if (present != m_names || isNew(QStringLiteral("kind")) || isNew(QStringLiteral("linkTarget"))) {
        m_facts.clear();
    } else if (isNew(QStringLiteral("modified"))) {
        m_facts.remove(QStringLiteral("pictureWidth"));
        m_facts.remove(QStringLiteral("pictureHeight"));
    }
    m_names = present;
    // The old rights and the old size stay until the new ones come, so their rows do not go away for a moment.
    m_facts.insert(facts);
    m_dialogs.setValues(m_number, values());
    read();
}

void DesktopProperties::stop()
{
    m_number = 0;
    m_names.clear();
    m_facts.clear();
    m_fileRead = 0;
    m_pictureRead = 0;
    m_linkRead = 0;
    m_again.stop();
    m_files.stop();
    m_picture.stop();
}

} // namespace PhosphorShellApp
