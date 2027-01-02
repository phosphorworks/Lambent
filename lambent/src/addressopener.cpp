// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AddressOpener.h"

#include "AppStarter.h"

#include <QLoggingCategory>

namespace {
Q_LOGGING_CATEGORY(lcAddress, "phosphorshell.address")
}

namespace PhosphorShellApp {

using PhosphorServiceFiles::FileOpener;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FileOpenResult;

AddressOpener::AddressOpener(AppStarter& starter, QObject* parent)
    : QObject(parent)
    , m_starter(starter)
{
    m_opener.setTerminalCommand(starter.options().terminalCommand);
    m_opener.setRemovedVariables(starter.options().removedVariables);
    connect(&m_opener, &FileOpener::finished, this, &AddressOpener::takeResult);
}

void AddressOpener::open(const QUrl& address)
{
    m_starter.requestToken({}).then(this, [this, address](const QString& token) {
        if (address.isLocalFile()) {
            // The call takes the folder of this moment.
            m_opener.setFolder(address.toLocalFile());
            m_addresses.insert(m_opener.openFolder(token), address);
            return;
        }
        // The file manager opens the trash when no app has its scheme.
        const QString fallback =
            address.scheme() == QLatin1String("trash") ? QStringLiteral("inode/directory") : QString();
        m_addresses.insert(m_opener.openAddress(address.toString(QUrl::FullyEncoded), fallback, token), address);
    });
}

void AddressOpener::takeResult(const FileOpenResult& result)
{
    const QUrl address = m_addresses.take(result.id);
    if (result.error == FileOpener::Error::NoError) {
        return;
    }
    FileOpenFailure failure = result.failures.value(0);
    failure.error = result.error;
    qCWarning(lcAddress) << "An address did not open:" << (failure.reason.isEmpty() ? result.reason : failure.reason);
    Q_EMIT failed(address, failure);
}

} // namespace PhosphorShellApp
