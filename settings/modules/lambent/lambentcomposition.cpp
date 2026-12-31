// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lambentcomposition.h"

#include "lambentpages.h"
#include "lambentsettings.h"
#include "notificationrules.h"
#include "notificationspage.h"
#include "trayapps.h"

#include <PhosphorControl/ApplicationController.h>
#include <PhosphorControl/ModuleContext.h>
#include <PhosphorControl/Notice.h>
#include <PhosphorControl/PageRegistry.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorServiceUPower/UPowerHost.h>
#include <PhosphorShell/SystemStats.h>

#include <QDBusConnection>
#include <QUrl>

#include <memory>

namespace Lambent::ControlModule {

LambentComposition::LambentComposition(PhosphorControl::ModuleContext& context, QObject* parent)
    : QObject(parent)
    , m_app(context.application())
{
    const QString folder = PhosphorPaths::appConfigDirFor(QStringLiteral(LAMBENT_APP_DIRECTORY_NAME));
    auto* const settings = new LambentSettings(folder, this);
    auto* const rules = new NotificationRules(folder + QStringLiteral("/notification-rules.json"), this);

    auto* const power = new PhosphorServiceUPower::UPowerHost(this);
    for (const PageData& page : lambentPages()) {
        if (page.qmlFile.isEmpty()) {
            continue;
        }
        const QString id = context.pageId(page.id);
        LambentPageController* controller = nullptr;
        if (page.id == QLatin1String("look")) {
            controller = new LookPageController(id, *settings, page.entries, this);
        } else if (page.id == QLatin1String("bar")) {
            auto* const apps = new TrayApps(QDBusConnection::sessionBus(), this);
            controller = new BarPageController(id, *settings, page.entries, apps,
                                               std::make_unique<PhosphorShell::SystemStats>(), this);
        } else if (page.id == QLatin1String("dock")) {
            controller = new DockPageController(id, *settings, page.entries, this);
        } else if (page.id == QLatin1String("notifications")) {
            controller = new NotificationsPageController(id, *settings, page.entries, rules, this);
        } else if (!page.slot.isEmpty()) {
            controller = new IdlePageController(id, *settings, page.entries, power, this);
        } else {
            controller = new LambentPageController(id, *settings, page.entries, this);
        }
        const QUrl source(QStringLiteral("qrc:/qt/qml/org/phosphor/lambent/controlmodule/qml/") + page.qmlFile);
        if (!page.slot.isEmpty()) {
            context.registerExtension(page.id, controller, source);
            continue;
        }
        context.registerPage(page.id, controller, source);
        if (!m_firstPage) {
            m_firstPage = controller;
        }
    }
    context.registerDomain(rules);
    context.attachDomainToPage(rules, QStringLiteral("notifications"));
    for (PhosphorControl::Notice* const notice : settings->notices()) {
        context.registerNotice(notice);
    }
    context.registerNotice(rules->notice());
}

LambentComposition::~LambentComposition() = default;

bool LambentComposition::isBound() const
{
    return m_app && m_app->registry()->controller(m_firstPage->id()) == m_firstPage;
}

void LambentComposition::detachFrom(QObject* application)
{
    disconnect(this, nullptr, application, nullptr);
    const QList<QObject*> children = findChildren<QObject*>();
    for (QObject* const child : children) {
        disconnect(child, nullptr, application, nullptr);
    }
}

} // namespace Lambent::ControlModule
