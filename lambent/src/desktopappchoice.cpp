// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopAppChoice.h"

#include "DesktopDialogs.h"
#include "DesktopItems.h"
#include "DesktopOpener.h"

#include <QVariantList>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

using PhosphorServiceFiles::FileOpenApp;
using PhosphorServiceFiles::FileOpener;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FileOpenResult;

DesktopAppChoice::DesktopAppChoice(DesktopOpener& opener, const DesktopItems& items, DesktopDialogs& dialogs,
                                   QObject* parent)
    : QObject(parent)
    , m_opener(opener)
    , m_items(items)
    , m_dialogs(dialogs)
{
    connect(&opener, &DesktopOpener::appNeeded, this, &DesktopAppChoice::askForEach);
    connect(&opener, &DesktopOpener::appsListed, this, &DesktopAppChoice::takeApps);
    connect(&opener, &DesktopOpener::defaultAppEnded, this, [this](const FileOpenResult& result) {
        const QString app = m_defaults.take(result.id);
        if (result.error != FileOpener::Error::NoError) {
            Q_EMIT defaultAppNotSaved(app, result.error);
        }
    });
    connect(&dialogs, &DesktopDialogs::closed, this, [this](quint64 number) {
        m_asked.remove(number);
    });
}

void DesktopAppChoice::ask(const QByteArray& fileName, const QString& monitor)
{
    m_lists.insert(m_opener.listApps({fileName}), {{fileName}, monitor});
}

void DesktopAppChoice::askForEach(const QList<FileOpenFailure>& entries, const QString& monitor)
{
    // In the order of the first file of each type.
    QList<std::pair<QString, QByteArrayList>> types;
    for (const FileOpenFailure& entry : entries) {
        auto known = std::ranges::find(types, entry.mimeType, &std::pair<QString, QByteArrayList>::first);
        if (known == types.end()) {
            known = types.insert(types.end(), {entry.mimeType, {}});
        }
        known->second.append(entry.fileName);
    }
    for (const auto& [type, names] : std::as_const(types)) {
        m_lists.insert(m_opener.listApps(names), {names, monitor});
    }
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
        m_opener.tellFailure(question.fileNames, result);
        for (const FileOpenFailure& failure : result.failures) {
            question.fileNames.removeAll(failure.fileName);
        }
        if (result.failures.isEmpty() || question.fileNames.isEmpty()) {
            return;
        }
        // The others still need their app.
    }
    question.mimeType = result.mimeType;
    QVariantList apps;
    for (const QList<FileOpenApp>& list : {result.apps, result.otherApps}) {
        for (const FileOpenApp& app : list) {
            apps.append(QVariant::fromValue(app));
            question.appNames.insert(app.id, app.name);
        }
    }
    // Only a question for the same files takes the place of an old one. No name has a slash.
    const quint64 number = m_dialogs.show(DesktopDialogs::Kind::OpenWith, question.monitor,
                                          {{QStringLiteral("fileName"), question.fileNames.join('/')},
                                           {QStringLiteral("label"), m_items.labelOf(question.fileNames.constFirst())},
                                           {QStringLiteral("count"), question.fileNames.size()},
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
    QByteArrayList files = question.fileNames;
    if (always && !question.mimeType.isEmpty()) {
        m_defaults.insert(m_opener.setDefaultApp(question.mimeType, appId), question.appNames.value(appId));
        const QMap<quint64, Question> others = m_asked;
        for (const auto& [other, waiting] : others.asKeyValueRange()) {
            if (waiting.mimeType == question.mimeType) {
                for (const QByteArray& name : waiting.fileNames) {
                    // Two questions can have the same file.
                    if (!files.contains(name)) {
                        files.append(name);
                    }
                }
                m_dialogs.close(other);
            }
        }
    }
    m_opener.open(files, appId, question.monitor);
}

} // namespace PhosphorShellApp
