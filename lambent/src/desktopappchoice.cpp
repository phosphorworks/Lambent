// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopAppChoice.h"

#include "DesktopDialogs.h"
#include "DesktopItems.h"
#include "DesktopOpener.h"

#include <PhosphorServiceFiles/FileOpener.h>

#include <QVariantList>

namespace PhosphorShellApp {

using PhosphorServiceFiles::FileOpenApp;
using PhosphorServiceFiles::FileOpener;
using PhosphorServiceFiles::FileOpenResult;

DesktopAppChoice::DesktopAppChoice(DesktopOpener& opener, const DesktopItems& items, DesktopDialogs& dialogs,
                                   QObject* parent)
    : QObject(parent)
    , m_opener(opener)
    , m_items(items)
    , m_dialogs(dialogs)
{
    connect(&opener, &DesktopOpener::appNeeded, this, &DesktopAppChoice::ask);
    connect(&opener, &DesktopOpener::appsListed, this, &DesktopAppChoice::takeApps);
    connect(&dialogs, &DesktopDialogs::closed, this, [this](quint64 number) {
        m_asked.remove(number);
    });
}

void DesktopAppChoice::ask(const QByteArray& fileName, const QString& monitor)
{
    m_lists.insert(m_opener.listApps(fileName), {fileName, monitor});
}

void DesktopAppChoice::takeApps(const FileOpenResult& result)
{
    const auto found = m_lists.constFind(result.id);
    if (found == m_lists.cend()) {
        return;
    }
    Question question = *found;
    m_lists.erase(found);
    if (result.error != FileOpener::Error::NoError) {
        m_opener.tellFailure(question.fileName, result);
        return;
    }
    question.mimeType = result.mimeType;
    QVariantList apps;
    for (const QList<FileOpenApp>& list : {result.apps, result.otherApps}) {
        for (const FileOpenApp& app : list) {
            apps.append(QVariant::fromValue(app));
        }
    }
    const quint64 number = m_dialogs.show(DesktopDialogs::Kind::OpenWith, question.monitor,
                                          {{QStringLiteral("fileName"), question.fileName},
                                           {QStringLiteral("label"), m_items.labelOf(question.fileName)},
                                           {QStringLiteral("mimeType"), result.mimeType},
                                           {QStringLiteral("typeText"), result.typeText},
                                           {QStringLiteral("apps"), apps}});
    m_asked.insert(number, question);
}

void DesktopAppChoice::forget()
{
    m_lists.clear();
}

void DesktopAppChoice::pick(quint64 number, const QString& appId, bool always)
{
    const auto found = m_asked.constFind(number);
    if (found == m_asked.cend()) {
        return;
    }
    const Question question = *found;
    m_dialogs.close(number);
    QByteArrayList files{question.fileName};
    if (always && !question.mimeType.isEmpty()) {
        m_opener.setDefaultApp(question.mimeType, appId);
        const QMap<quint64, Question> others = m_asked;
        for (const auto& [other, waiting] : others.asKeyValueRange()) {
            if (waiting.mimeType == question.mimeType) {
                files.append(waiting.fileName);
                m_dialogs.close(other);
            }
        }
    }
    m_opener.open(files, appId, question.monitor);
}

} // namespace PhosphorShellApp
