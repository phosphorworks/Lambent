// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopNewFiles.h"

#include "DesktopTasks.h"

#include <PhosphorShellDesktop/DesktopPlaces.h>

namespace PhosphorShellApp {

using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileActionResult;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::TemplateList;
using PhosphorShellDesktop::DesktopPlaces;

DesktopNewFiles::DesktopNewFiles(FileActions& actions, DesktopPlaces& places, DesktopTasks& tasks, QObject* parent)
    : QObject(parent)
    , m_actions(actions)
    , m_places(places)
    , m_tasks(tasks)
{
    connect(&m_templates, &TemplateList::changed, this, &DesktopNewFiles::templatesChanged);
    connect(&actions, &FileActions::finished, this, &DesktopNewFiles::takeResult);
}

QStringList DesktopNewFiles::templates() const
{
    return m_templates.labels();
}

void DesktopNewFiles::makeFolder(const QString& monitor, QPoint cell)
{
    m_entries.insert(m_actions.makeFolder(tr("New folder")), {QStringLiteral("folder"), {}, monitor, cell});
}

void DesktopNewFiles::makeTextFile(const QString& monitor, QPoint cell)
{
    m_entries.insert(m_actions.makeTextFile(tr("New text file.txt")), {QStringLiteral("textFile"), {}, monitor, cell});
}

void DesktopNewFiles::makeFromTemplate(int index, const QString& monitor, QPoint cell)
{
    const QByteArrayList paths = m_templates.paths();
    if (index < 0 || index >= paths.size()) {
        return;
    }
    const QByteArray& path = paths[index];
    m_entries.insert(m_actions.makeFromTemplate(path, m_templates.fileIds().value(index)),
                     {QStringLiteral("template"), path.sliced(path.lastIndexOf('/') + 1), monitor, cell});
}

void DesktopNewFiles::dropNameWishes()
{
    for (NewEntry& entry : m_entries) {
        entry.wantsName = false;
    }
    Q_EMIT nameWishesDropped();
}

void DesktopNewFiles::forget()
{
    for (NewEntry& entry : m_entries) {
        entry.monitor.clear();
    }
    dropNameWishes();
}

void DesktopNewFiles::takeResult(const FileActionResult& result)
{
    const auto found = m_entries.constFind(result.id);
    if (found == m_entries.cend()) {
        return;
    }
    const NewEntry entry = *found;
    m_entries.erase(found);
    // After a failure, a file with this name can still be there.
    if (!result.fileName.isEmpty() && !entry.monitor.isEmpty()) {
        m_places.expect(result.fileName, entry.monitor, entry.cell.x(), entry.cell.y());
    }
    if (result.error != FileActionError::NoError) {
        m_tasks.showNew(entry.make, entry.fileName, result);
        return;
    }
    if (entry.wantsName) {
        Q_EMIT made(result.fileName, entry.monitor);
    }
}

} // namespace PhosphorShellApp
