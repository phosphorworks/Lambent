// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A stand-in for the module `phosphor`: its page `session` with the places that Lambent fills.

#include <PhosphorControl/ControlModule.h>
#include <PhosphorControl/ModuleContext.h>
#include <PhosphorControl/PageController.h>

#include <QObject>
#include <QUrl>

class SessionPage : public PhosphorControl::PageController
{
    Q_OBJECT

public:
    using PhosphorControl::PageController::PageController;
    bool isDirty() const override
    {
        return false;
    }
    void apply() override
    {
        Q_EMIT applyResult(true, QString());
    }
    void discard() override
    {
        Q_EMIT discardResult(true, QString());
    }
};

class SessionModule : public QObject, public PhosphorControl::IControlModule
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PhosphorControlModule_iid FILE "module_metadata.json")
    Q_INTERFACES(PhosphorControl::IControlModule)

public:
    void registerInto(PhosphorControl::ModuleContext& context) override
    {
        const QString page = QStringLiteral("session");
        context.registerPage(page, new SessionPage(context.pageId(page), this),
                             QUrl(QStringLiteral("qrc:/session.qml")));
    }
};

#include "sessionmodule.moc"
