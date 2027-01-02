// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileOpener.h>

#include <QHash>
#include <QObject>
#include <QUrl>

namespace PhosphorShellApp {

class AppStarter;

/// Opens the addresses of the bar, the dock and the panels, such as a web page, a folder or "trash:///". The app gets
/// the token of the click. The look-up and the start run in another thread, so they never hold the shell.
class AddressOpener : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(AddressOpener)

public:
    /// `starter` must live longer.
    explicit AddressOpener(AppStarter& starter, QObject* parent = nullptr);

    /// A `file` address is a folder.
    Q_INVOKABLE void open(const QUrl& address);

Q_SIGNALS:
    /// The address did not open. The log has the reason.
    void failed(const QUrl& address, const PhosphorServiceFiles::FileOpenFailure& failure);

private:
    void takeResult(const PhosphorServiceFiles::FileOpenResult& result);

    AppStarter& m_starter;
    PhosphorServiceFiles::FileOpener m_opener;
    /// The calls that are not over.
    QHash<quint64, QUrl> m_addresses;
};

} // namespace PhosphorShellApp
