// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lambentmodule.h"

#include "lambentcomposition.h"

#include <PhosphorControl/ApplicationController.h>
#include <PhosphorControl/ModuleContext.h>

#include <QTimer>

#include <utility>

namespace Lambent::ControlModule {

LambentModule::LambentModule(QObject* parent)
    : QObject(parent)
{
}

LambentModule::~LambentModule() = default;

void LambentModule::registerInto(PhosphorControl::ModuleContext& context)
{
    dropRefused();
    Entry entry;
    entry.composition = std::make_unique<LambentComposition>(context, nullptr);
    if (PhosphorControl::ApplicationController* app = context.application()) {
        const LambentComposition* composition = entry.composition.get();
        entry.applicationGone = connect(app, &QObject::destroyed, this, [this, composition](QObject* application) {
            dropApplication(composition, application);
        });
    }
    m_compositions.push_back(std::move(entry));
    QTimer::singleShot(0, this, [this] {
        dropRefused();
    });
}

void LambentModule::dropRefused()
{
    for (std::size_t i = m_compositions.size(); i-- > 0;) {
        if (!m_compositions[i].composition->isBound()) {
            disconnect(m_compositions[i].applicationGone);
            m_compositions.erase(m_compositions.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }
}

void LambentModule::dropApplication(const LambentComposition* composition, QObject* application)
{
    for (std::size_t i = 0; i < m_compositions.size(); ++i) {
        if (m_compositions[i].composition.get() == composition) {
            m_compositions[i].composition->detachFrom(application);
            disconnect(m_compositions[i].applicationGone);
            m_compositions.erase(m_compositions.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    }
}

} // namespace Lambent::ControlModule
