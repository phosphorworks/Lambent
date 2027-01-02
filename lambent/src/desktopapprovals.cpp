// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopApprovals.h"

#include "DesktopDialogs.h"
#include "DesktopItems.h"
#include "DesktopOpener.h"

#include <QDir>
#include <QLoggingCategory>

#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcDesktopApprovals, "phosphorshell.desktop.approvals")
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::AppLinkResult;
using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::DesktopFolderModel;

DesktopApprovals::DesktopApprovals(DesktopOpener& opener, const DesktopItems& items, DesktopDialogs& dialogs,
                                   QObject* parent)
    : QObject(parent)
    , m_opener(opener)
    , m_items(items)
    , m_dialogs(dialogs)
{
    connect(&opener, &DesktopOpener::approvalNeeded, this, &DesktopApprovals::ask);
    connect(&opener.links(), &AppLinks::finished, this, &DesktopApprovals::takeResult);
    connect(&dialogs, &DesktopDialogs::closed, this, [this](quint64 number) {
        m_asked.remove(number);
    });
}

QString DesktopApprovals::homeFolder()
{
    return QDir::homePath();
}

void DesktopApprovals::ask(const QByteArray& fileName, const QString& action, const QString& monitor,
                           bool isStoreUsable)
{
    m_looks.insert(m_opener.links().inspect(fileName), {fileName, action, monitor, isStoreUsable});
}

void DesktopApprovals::allow(quint64 number, const QByteArray& token)
{
    const auto found = m_asked.constFind(number);
    if (found == m_asked.cend()) {
        return;
    }
    const Question question = *found;
    m_dialogs.close(number);
    m_allowed.insert(m_opener.links().allow(question.fileName, token), question);
}

void DesktopApprovals::disallow(const QByteArray& fileName)
{
    const DesktopFolderModel& files = m_items.files();
    // With a list that cannot be read, no app starts, and then there is nothing to tell.
    const bool mayLaunch = files.index(files.rowOf(fileName)).data(DesktopFolderModel::MayLaunchRole).toBool();
    const quint64 call = m_opener.links().disallow(fileName);
    if (mayLaunch) {
        m_disallowed.insert(call, m_items.labelOf(fileName));
    }
}

void DesktopApprovals::forget()
{
    m_looks.clear();
    m_allowed.clear();
}

void DesktopApprovals::takeResult(const AppLinkResult& result)
{
    if (result.operation == AppLinks::Operation::Disallow) {
        takeDisallowed(result);
        return;
    }
    if (m_looks.contains(result.id)) {
        takeInspected(m_looks.take(result.id), result);
    } else if (m_allowed.contains(result.id)) {
        takeAllowed(m_allowed.take(result.id), result);
    }
}

void DesktopApprovals::takeDisallowed(const AppLinkResult& result)
{
    const QString app = m_disallowed.take(result.id);
    switch (result.error) {
    case AppLinks::Error::NoError:
    case AppLinks::Error::SystemApp:
        return;
    case AppLinks::Error::StoreUnusable:
        qCWarning(lcDesktopApprovals) << "cannot take back the approval of" << result.fileName << ":" << result.reason;
        if (!app.isEmpty()) {
            Q_EMIT approvalStays(app, result.storeError);
        }
        return;
    default:
        // The link is gone, or it is no app that can start.
        qCWarning(lcDesktopApprovals) << "cannot read the app link" << result.fileName << ":" << result.reason;
    }
}

void DesktopApprovals::takeInspected(Question question, const AppLinkResult& result)
{
    if (result.error != AppLinks::Error::NoError) {
        // The file changed between the two looks, or it cannot be read any more.
        m_opener.tellLinkFailure(result);
        return;
    }
    question.values = {{QStringLiteral("fileName"), question.fileName},
                       {QStringLiteral("info"), QVariant::fromValue(result.info)}};
    show(question);
}

void DesktopApprovals::takeAllowed(Question question, const AppLinkResult& result)
{
    switch (result.error) {
    case AppLinks::Error::NoError:
        // Only an app link can start here, also when the file is another one by now.
        m_opener.startAction(question.fileName, question.action, question.monitor);
        return;
    case AppLinks::Error::ChangedSince:
        // The user allowed another content, so the question comes again with the new one.
        ask(question.fileName, question.action, question.monitor);
        return;
    case AppLinks::Error::StoreUnusable:
        question.isStoreUsable = false;
        show(question);
        return;
    default:
        m_opener.tellLinkFailure(result);
    }
}

void DesktopApprovals::show(const Question& question)
{
    QVariantMap values = question.values;
    values.insert(QStringLiteral("storeUsable"), question.isStoreUsable);
    m_asked.insert(m_dialogs.show(DesktopDialogs::Kind::AllowLaunch, question.monitor, values), question);
}

} // namespace PhosphorShellApp
