// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorControl/ControlModule.h>

#include <QObject>

#include <memory>
#include <vector>

namespace Lambent::ControlModule {

class LambentComposition;

/// The `lambent` control module plugin loaded by a PhosphorControl ModuleHost
/// (Facet) from the `control` seam.
class LambentModule final : public QObject, public PhosphorControl::IControlModule
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PhosphorControlModule_iid FILE "module_metadata.json")
    Q_INTERFACES(PhosphorControl::IControlModule)

public:
    explicit LambentModule(QObject* parent = nullptr);
    ~LambentModule() override;

    void registerInto(PhosphorControl::ModuleContext& context) override;

private:
    struct Entry
    {
        std::unique_ptr<LambentComposition> composition;
        QMetaObject::Connection applicationGone;
    };

    void dropRefused();
    void dropApplication(const LambentComposition* composition, QObject* application);

    std::vector<Entry> m_compositions;
};

} // namespace Lambent::ControlModule
