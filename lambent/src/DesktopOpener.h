// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/AppLinks.h>
#include <PhosphorServiceFiles/FileOpener.h>

#include <QByteArrayList>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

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
    using LocationOpener = std::function<bool(const QUrl& location)>;

    /// The entries are those of `items`, which must live longer, as `starter` too. `openLocation` opens the trash.
    DesktopOpener(AppStarter& starter, const DesktopItems& items, LocationOpener openLocation,
                  QObject* parent = nullptr);

    /// Opens each entry with the default app of its type. The names are the exact bytes.
    Q_INVOKABLE void open(const QByteArrayList& fileNames);

Q_SIGNALS:
    /// The user has not allowed this app. `result.info` has what the question shows.
    void approvalNeeded(const PhosphorServiceFiles::AppLinkResult& result);
    /// Some of the entries did not open. The apps that need a question are not in it.
    void failed(const QList<PhosphorServiceFiles::FileOpenFailure>& failures);

private:
    void takeOpened(const PhosphorServiceFiles::FileOpenResult& result);
    void takeInspected(const PhosphorServiceFiles::AppLinkResult& result);

    AppStarter& m_starter;
    PhosphorServiceFiles::AppLinks m_links;
    PhosphorServiceFiles::FileOpener m_opener;
    LocationOpener m_openLocation;
};

} // namespace PhosphorShellApp
