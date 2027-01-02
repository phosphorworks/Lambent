// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileActions.h>
#include <PhosphorServiceFiles/TemplateList.h>

#include <QHash>
#include <QObject>
#include <QPoint>
#include <QStringList>

namespace PhosphorShellDesktop {
class DesktopPlaces;
}

namespace PhosphorShellApp {

class DesktopTasks;

/// The new folders and files of the menu. Each one gets its place where the user opened the menu, and the card tells
/// when it is not made.
class DesktopNewFiles : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopNewFiles)
    /// The names in the Templates folder, safe to show.
    Q_PROPERTY(QStringList templates READ templates NOTIFY templatesChanged)

public:
    /// All of them must live longer.
    DesktopNewFiles(PhosphorServiceFiles::FileActions& actions, PhosphorShellDesktop::DesktopPlaces& places,
                    DesktopTasks& tasks, QObject* parent = nullptr);

    [[nodiscard]] QStringList templates() const;

    /// The cell is on this monitor. The nearest free one counts.
    Q_INVOKABLE void makeFolder(const QString& monitor, QPoint cell);
    Q_INVOKABLE void makeTextFile(const QString& monitor, QPoint cell);
    /// `index` is the one in `templates`. Another one does nothing.
    Q_INVOKABLE void makeFromTemplate(int index, const QString& monitor, QPoint cell);

    /// The user types a name somewhere. An entry that is not made yet must not take that field away, so made() does
    /// not come for it. nameWishesDropped() tells it to the layer that still waits for an icon.
    Q_INVOKABLE void dropNameWishes();
    /// The desktop has another folder now, so an entry that is not made yet gets no place and no name field on it.
    void forget();

Q_SIGNALS:
    void templatesChanged();
    /// The new entry is there, and the user can give it a name. Its icon can come later.
    void made(const QByteArray& name, const QString& monitor);
    void nameWishesDropped();

private:
    struct NewEntry
    {
        /// The value `make` of the card.
        QString make;
        /// Only for a template: the name for the new file.
        QByteArray fileName;
        QString monitor;
        QPoint cell;
        bool wantsName = true;
    };

    void takeResult(const PhosphorServiceFiles::FileActionResult& result);

    PhosphorServiceFiles::FileActions& m_actions;
    PhosphorShellDesktop::DesktopPlaces& m_places;
    DesktopTasks& m_tasks;
    PhosphorServiceFiles::TemplateList m_templates;
    /// Those that are not made yet, by the id of their action.
    QHash<quint64, NewEntry> m_entries;
};

} // namespace PhosphorShellApp
