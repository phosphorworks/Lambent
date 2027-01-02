// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileActions.h>
#include <PhosphorServiceFiles/TrashState.h>

#include <QHash>
#include <QObject>
#include <QString>

namespace PhosphorShellApp {

class DesktopDialogs;
class DesktopTasks;

/// "Empty the trash": it lists what is in the trash, asks the user, and deletes only what the question counted.
class DesktopTrash : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopTrash)
    /// Also true until the first look has ended.
    Q_PROPERTY(bool isEmpty READ isEmpty NOTIFY isEmptyChanged)

public:
    /// All must live longer.
    DesktopTrash(PhosphorServiceFiles::FileActions& actions, DesktopDialogs& dialogs, DesktopTasks& tasks,
                 QObject* parent = nullptr);

    [[nodiscard]] bool isEmpty() const;
    [[nodiscard]] qint64 count() const;

    /// Shows the question on this monitor. One that waits already goes away, because its count is old.
    Q_INVOKABLE void askToEmpty(const QString& monitor);
    /// The user said yes to this dialog. `listId` is the one of its list.
    Q_INVOKABLE void empty(quint64 number, quint64 listId);

Q_SIGNALS:
    void isEmptyChanged();
    void countChanged();

private:
    struct Question
    {
        /// The dialog. 0 is none.
        quint64 number = 0;
        quint64 count = 0;
        QString monitor;
    };

    void takeResult(const PhosphorServiceFiles::FileActionResult& result);
    void takeList(const PhosphorServiceFiles::FileActionResult& list);
    void takeEnd(const Question& question, const PhosphorServiceFiles::FileActionResult& result);

    PhosphorServiceFiles::FileActions& m_actions;
    DesktopDialogs& m_dialogs;
    DesktopTasks& m_tasks;
    PhosphorServiceFiles::TrashState m_state;
    /// The newest list that did not come yet, and the monitor for its question. 0 is none.
    quint64 m_listing = 0;
    QString m_monitor;
    Question m_question;
    /// By the id of the action that deletes.
    QHash<quint64, Question> m_running;
};

} // namespace PhosphorShellApp
