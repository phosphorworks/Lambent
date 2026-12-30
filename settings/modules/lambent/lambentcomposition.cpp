// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lambentcomposition.h"

#include "lambentpages.h"
#include "lambentsettings.h"
#include "notificationrules.h"

#include <PhosphorControl/ApplicationController.h>
#include <PhosphorControl/ModuleContext.h>
#include <PhosphorControl/Notice.h>
#include <PhosphorControl/PageRegistry.h>
#include <PhosphorPaths/SuiteDirectories.h>

#include <QUrl>

namespace Lambent::ControlModule {

LambentComposition::LambentComposition(PhosphorControl::ModuleContext& context, QObject* parent)
    : QObject(parent)
    , m_app(context.application())
{
    const QString folder = PhosphorPaths::appConfigDirFor(QStringLiteral(LAMBENT_APP_DIRECTORY_NAME));
    auto* const settings = new LambentSettings(folder, this);
    auto* const rules = new NotificationRules(folder + QStringLiteral("/notification-rules.json"), this);
    const QString notificationsPage = QStringLiteral("notifications");

    context.registerDomain(rules);
    for (const PageData& page : lambentPages()) {
        const QString id = context.pageId(page.id);
        LambentPageController* controller = nullptr;
        if (page.id == QLatin1String("look")) {
            controller = new LookPageController(id, *settings, page.entries, this);
        } else if (page.id == notificationsPage) {
            controller = new NotificationsPageController(id, *settings, page.entries, rules, this);
        } else {
            controller = new LambentPageController(id, *settings, page.entries, this);
        }
        context.registerPage(
            page.id, controller,
            QUrl(QStringLiteral("qrc:/qt/qml/org/phosphor/lambent/controlmodule/qml/") + page.qmlFile));
        if (!m_firstPage) {
            m_firstPage = controller;
        }
    }
    context.attachDomainToPage(rules, notificationsPage);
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
