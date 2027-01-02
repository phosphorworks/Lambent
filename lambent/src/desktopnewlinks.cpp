// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopNewLinks.h"

#include "DesktopDialogs.h"
#include "DesktopOpener.h"
#include "DesktopTasks.h"

#include <PhosphorServiceFiles/AppLinks.h>
#include <PhosphorServiceFiles/FileName.h>
#include <PhosphorShellDesktop/DesktopPlaces.h>
#include <PhosphorShellLauncher/AppsProvider.h>

#include <QLoggingCategory>
#include <QVariantList>

#include <algorithm>

namespace {
Q_LOGGING_CATEGORY(lcDesktopNewLinks, "phosphorshell.desktop.newlinks")
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::AppLinkResult;
using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::displayText;
using PhosphorShellDesktop::DesktopPlaces;
using PhosphorShellLauncher::AppsProvider;
using PhosphorShellLauncher::DesktopEntry;

DesktopNewLinks::DesktopNewLinks(DesktopOpener& opener, const AppsProvider& apps, DesktopDialogs& dialogs,
                                 DesktopPlaces& places, DesktopTasks& tasks, QObject* parent)
    : QObject(parent)
    , m_opener(opener)
    , m_apps(apps)
    , m_dialogs(dialogs)
    , m_places(places)
    , m_tasks(tasks)
{
    connect(&opener.links(), &AppLinks::finished, this, &DesktopNewLinks::takeResult);
    connect(&apps, &AppsProvider::entriesChanged, this, [this] {
        for (const auto& [number, request] : std::as_const(m_asked).asKeyValueRange()) {
            if (request.isApp) {
                m_dialogs.setValues(number, appValues());
            }
        }
    });
    connect(&dialogs, &DesktopDialogs::closed, this, [this](quint64 number) {
        m_asked.remove(number);
    });
}

QVariantMap DesktopNewLinks::appValues() const
{
    QVariantList apps;
    for (const DesktopEntry& entry : m_apps.entries()) {
        apps.append(QVariantMap{{QStringLiteral("id"), entry.id},
                                {QStringLiteral("name"), displayText(entry.name)},
                                {QStringLiteral("icon"), entry.icon}});
    }
    return {{QStringLiteral("apps"), apps}};
}

void DesktopNewLinks::askForApp(const QString& monitor, QPoint cell)
{
    const quint64 number = m_dialogs.show(DesktopDialogs::Kind::LinkToApp, monitor, appValues());
    m_asked.insert(number, {.isApp = true, .monitor = monitor, .cell = cell, .number = number});
}

void DesktopNewLinks::askForLocation(const QString& monitor, QPoint cell)
{
    const quint64 number = m_dialogs.show(DesktopDialogs::Kind::LinkToLocation, monitor, {});
    m_asked.insert(number, {.isApp = false, .monitor = monitor, .cell = cell, .number = number});
}

bool DesktopNewLinks::canAdd(quint64 number, bool isApp) const
{
    const auto asked = m_asked.constFind(number);
    return asked != m_asked.cend() && asked->isApp == isApp
        && !std::ranges::contains(m_running, number, &Request::number);
}

void DesktopNewLinks::run(quint64 id, quint64 number, const QString& label)
{
    Request request = m_asked.value(number);
    request.label = displayText(label);
    m_running.insert(id, request);
}

quint64 DesktopNewLinks::makeAppLink(const DesktopEntry& entry)
{
    // The name of the file, where a dot at the start would hide it. The link still shows the name of the app.
    QString name = entry.name;
    name.replace(u'/', u'-');
    while (name.startsWith(u'.')) {
        name.removeFirst();
    }
    return m_opener.links().makeAppLink(entry.filePath, name.isEmpty() ? entry.id : name);
}

void DesktopNewLinks::addApp(quint64 number, const QString& appId)
{
    if (!canAdd(number, true)) {
        return;
    }
    const QList<DesktopEntry> entries = m_apps.entries();
    const auto entry = std::ranges::find(entries, appId, &DesktopEntry::id);
    if (entry == entries.cend()) {
        // The list of the dialog changes with the apps, so the user sees that it is gone.
        Q_EMIT refused(number, {});
        return;
    }
    run(makeAppLink(*entry), number, entry->name);
}

void DesktopNewLinks::addAppNow(const QString& appId)
{
    if (std::ranges::contains(m_running, appId, &Request::appId)) {
        return;
    }
    const QList<DesktopEntry> entries = m_apps.entries();
    const auto entry = std::ranges::find(entries, appId, &DesktopEntry::id);
    if (entry == entries.cend()) {
        // The launcher shows the same list, so the app went away at this moment.
        qCWarning(lcDesktopNewLinks) << "no app for the link:" << appId;
        return;
    }
    m_running.insert(makeAppLink(*entry), {.isApp = true, .label = displayText(entry->name), .appId = appId});
}

void DesktopNewLinks::addLocation(quint64 number, const QString& name, const QString& address)
{
    if (canAdd(number, false)) {
        run(m_opener.links().makeLocationLink(address, name), number, name);
    }
}

void DesktopNewLinks::keepTexts(quint64 number, const QString& name, const QString& address)
{
    const auto asked = m_asked.constFind(number);
    if (asked != m_asked.cend() && !asked->isApp) {
        m_dialogs.setValues(number, {{QStringLiteral("name"), name}, {QStringLiteral("address"), address}});
    }
}

void DesktopNewLinks::forget()
{
    // The result still comes, and the dialog waits for it.
    for (Request& request : m_running) {
        request.monitor.clear();
    }
}

void DesktopNewLinks::takeResult(const AppLinkResult& result)
{
    if (!m_running.contains(result.id)) {
        return;
    }
    const Request request = m_running.take(result.id);
    if (!result.fileName.isEmpty() && !request.monitor.isEmpty()) {
        m_places.expect(result.fileName, request.monitor, request.cell.x(), request.cell.y());
    }
    if (result.error == AppLinks::Error::NoError) {
        m_dialogs.close(request.number);
        return;
    }
    qCWarning(lcDesktopNewLinks) << "cannot make the link:" << result.reason;
    QString problem;
    if (!request.isApp && result.error == AppLinks::Error::RefusedAddress) {
        problem = QStringLiteral("address");
    } else if (!request.isApp && result.error == AppLinks::Error::InvalidName) {
        problem = QStringLiteral("name");
    }
    const bool isOpen = m_asked.contains(request.number);
    // The field of the dialog tells it, or the card when there is no field.
    if (!isOpen || problem.isEmpty()) {
        m_tasks.showLink(request.isApp ? QStringLiteral("app") : QStringLiteral("location"), request.label,
                         result.error);
    }
    if (isOpen) {
        Q_EMIT refused(request.number, problem);
    }
}

} // namespace PhosphorShellApp
