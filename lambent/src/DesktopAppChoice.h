// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileOpener.h>

#include <QByteArray>
#include <QByteArrayList>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QString>

namespace PhosphorShellApp {

class DesktopDialogs;
class DesktopItems;
class DesktopOpener;

/// Asks the user which app opens a file: for "Other app" of the menu, and when no installed app opens the type. Files
/// of one type have one question.
class DesktopAppChoice : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopAppChoice)

public:
    /// All of them must live longer.
    DesktopAppChoice(DesktopOpener& opener, const DesktopItems& items, DesktopDialogs& dialogs,
                     QObject* parent = nullptr);

    /// Lists the apps and asks. The dialog comes a moment later.
    Q_INVOKABLE void ask(const QByteArray& fileName, const QString& monitor);
    /// The same for the files of DesktopOpener::appNeeded(), with one dialog for each type. The answer of one dialog is
    /// only for its type.
    void askForEach(const QList<PhosphorServiceFiles::FileOpenFailure>& entries, const QString& monitor);
    /// The answer of the dialog with this number. With `always`, the app becomes the default one of the type. The files
    /// of this type that still wait for an answer then open too.
    Q_INVOKABLE void pick(quint64 number, const QString& appId, bool always);
    /// Drops the lists that still run, because the desktop has another folder now.
    void forget();

Q_SIGNALS:
    /// The app with this name, safe to show, did not become the default app.
    void defaultAppNotSaved(const QString& appName, PhosphorServiceFiles::FileOpener::Error error);

private:
    struct Question
    {
        QByteArrayList fileNames;
        QString monitor;
        QString mimeType = {};
        /// The name of each app by its id.
        QHash<QString, QString> appNames = {};
    };

    void takeApps(const PhosphorServiceFiles::FileOpenResult& result);

    DesktopOpener& m_opener;
    const DesktopItems& m_items;
    DesktopDialogs& m_dialogs;
    /// By the id of the call that lists the apps.
    QHash<quint64, Question> m_lists;
    /// By the number of the dialog, so in the order of the questions.
    QMap<quint64, Question> m_asked;
    /// The names of the apps that become a default one now, by the id of the call.
    QHash<quint64, QString> m_defaults;
};

} // namespace PhosphorShellApp
