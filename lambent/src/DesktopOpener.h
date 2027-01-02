// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/AppLinks.h>
#include <PhosphorServiceFiles/FileOpener.h>

#include <QByteArrayList>
#include <QHash>
#include <QObject>
#include <QString>

namespace PhosphorShellApp {

class AppStarter;
class DesktopItems;

/// Opens the icons of the desktop. Each start gets the values and the activation token of AppStarter. An app link that
/// the user did not allow starts nothing.
class DesktopOpener : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopOpener)

public:
    /// The entries are those of `items`, which must live longer, as `starter` too.
    DesktopOpener(AppStarter& starter, const DesktopItems& items, QObject* parent = nullptr);

    /// Opens each entry with the default app of its type. The names are the exact bytes. The trash opens in the file
    /// manager, and only the log tells when it does not.
    Q_INVOKABLE void open(const QByteArrayList& fileNames);

Q_SIGNALS:
    /// The user has not allowed this app. `result.info` has what the question shows.
    void approvalNeeded(const PhosphorServiceFiles::AppLinkResult& result);
    /// Some of the entries did not open. The apps that need a question are not in it.
    /// `count` is how many entries the user opened.
    void failed(const QList<PhosphorServiceFiles::FileOpenFailure>& failures, qsizetype count);

private:
    void takeOpened(const PhosphorServiceFiles::FileOpenResult& result);
    void takeInspected(const PhosphorServiceFiles::AppLinkResult& result);

    AppStarter& m_starter;
    PhosphorServiceFiles::AppLinks m_links;
    PhosphorServiceFiles::FileOpener m_opener;
    /// The entries of each open that did not end.
    QHash<quint64, QByteArrayList> m_opens;
};

} // namespace PhosphorShellApp
