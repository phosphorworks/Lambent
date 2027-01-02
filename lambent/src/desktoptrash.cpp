// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopTrash.h"

#include "DesktopDialogs.h"
#include "DesktopTasks.h"

#include <utility>

namespace PhosphorShellApp {

using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileActionResult;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::TrashState;

DesktopTrash::DesktopTrash(FileActions& actions, DesktopDialogs& dialogs, DesktopTasks& tasks, QObject* parent)
    : QObject(parent)
    , m_actions(actions)
    , m_dialogs(dialogs)
    , m_tasks(tasks)
{
    connect(&m_state, &TrashState::isEmptyChanged, this, &DesktopTrash::isEmptyChanged);
    connect(&m_state, &TrashState::countChanged, this, &DesktopTrash::countChanged);
    connect(&actions, &FileActions::finished, this, &DesktopTrash::takeResult);
    connect(&dialogs, &DesktopDialogs::closed, this, [this](quint64 number) {
        if (number == m_question.number) {
            m_question = {};
        }
    });
}

bool DesktopTrash::isEmpty() const
{
    return m_state.isEmpty();
}

qint64 DesktopTrash::count() const
{
    return m_state.count();
}

void DesktopTrash::askToEmpty(const QString& monitor)
{
    m_monitor = monitor;
    m_listing = m_actions.listTrash();
}

void DesktopTrash::empty(quint64 number, quint64 listId)
{
    if (number == 0 || number != m_question.number) {
        return;
    }
    const Question question = m_question;
    m_dialogs.close(number);
    m_running.insert(m_actions.emptyTrash(listId), question);
}

void DesktopTrash::takeResult(const FileActionResult& result)
{
    if (m_listing != 0 && result.id == m_listing) {
        m_listing = 0;
        takeList(result);
    } else if (m_running.contains(result.id)) {
        takeEnd(m_running.take(result.id), result);
    }
}

void DesktopTrash::takeList(const FileActionResult& list)
{
    // Another program can have emptied it since the menu opened. A trash that cannot be read is not in the count, and
    // the log tells it.
    if (list.count == 0) {
        m_dialogs.close(m_question.number);
        return;
    }
    const QVariantMap values{{QStringLiteral("id"), list.id},
                             {QStringLiteral("count"), list.count},
                             {QStringLiteral("size"), list.size},
                             {QStringLiteral("isSizeKnown"), list.isSizeKnown}};
    const quint64 number =
        m_dialogs.show(DesktopDialogs::Kind::EmptyTrash, m_monitor, {{QStringLiteral("list"), values}});
    m_question = {.number = number, .count = list.count, .monitor = m_monitor};
}

void DesktopTrash::takeEnd(const Question& question, const FileActionResult& result)
{
    if (result.error == FileActionError::UnknownList) {
        // Something else made a newer list, and nothing is deleted. The user said yes to the old count only.
        askToEmpty(question.monitor);
        return;
    }
    m_tasks.showEmptyTrash(question.count, result);
}

} // namespace PhosphorShellApp
