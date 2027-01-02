// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/AppLinks.h>

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantMap>

namespace PhosphorShellApp {

class DesktopDialogs;
class DesktopItems;
class DesktopOpener;

/// Asks the user before an app link starts for the first time, and starts it after a yes. The user sees all that the
/// link starts, and allows exactly that content.
class DesktopApprovals : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopApprovals)
    /// Where an app starts when its link names no folder.
    Q_PROPERTY(QString homeFolder READ homeFolder CONSTANT)

public:
    /// All of them must live longer.
    DesktopApprovals(DesktopOpener& opener, const DesktopItems& items, DesktopDialogs& dialogs,
                     QObject* parent = nullptr);

    [[nodiscard]] static QString homeFolder();

    /// Reads the link and asks. `action` is the one that the user started, or empty for the app itself. When
    /// `isStoreUsable` is false, the dialog tells that nothing can be allowed.
    Q_INVOKABLE void ask(const QByteArray& fileName, const QString& action, const QString& monitor,
                         bool isStoreUsable = true);
    /// The answer of the dialog with this number. `token` is that of the content that it showed.
    Q_INVOKABLE void allow(quint64 number, const QByteArray& token);
    /// Takes the approval of the present content back. An app of the system has none, so nothing changes for it.
    Q_INVOKABLE void disallow(const QByteArray& fileName);
    /// Drops what still runs, because the desktop has another folder now. Nothing of it asks or starts after that.
    void forget();

Q_SIGNALS:
    /// disallow() could not change the list of the allowed apps, so the approval stays.
    /// `appName` is the name that the user saw, safe to show.
    void approvalStays(const QString& appName, PhosphorServiceFiles::AppLinks::Error cause);

private:
    struct Question
    {
        QByteArray fileName;
        QString action;
        QString monitor;
        bool isStoreUsable = true;
        /// What the dialog shows.
        QVariantMap values = {};
    };

    void takeResult(const PhosphorServiceFiles::AppLinkResult& result);
    void takeDisallowed(const PhosphorServiceFiles::AppLinkResult& result);
    void takeInspected(Question question, const PhosphorServiceFiles::AppLinkResult& result);
    void takeAllowed(Question question, const PhosphorServiceFiles::AppLinkResult& result);
    void show(const Question& question);

    DesktopOpener& m_opener;
    const DesktopItems& m_items;
    DesktopDialogs& m_dialogs;
    /// The looks at a link and the approvals that run, by the id of their call.
    QHash<quint64, Question> m_looks;
    QHash<quint64, Question> m_allowed;
    /// The names of the apps whose approval is taken back now. Another folder does not change what the user asked for.
    QHash<quint64, QString> m_disallowed;
    /// The dialogs that wait, by their number.
    QHash<quint64, Question> m_asked;
};

} // namespace PhosphorShellApp
