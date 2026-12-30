// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

namespace PhosphorControl {
class ApplicationController;
class ModuleContext;
class PageController;
}

namespace Lambent::ControlModule {

/// The settings and the page controllers of the module `lambent` for one ApplicationController.
class LambentComposition final : public QObject
{
    Q_OBJECT

public:
    explicit LambentComposition(PhosphorControl::ModuleContext& context, QObject* parent = nullptr);
    ~LambentComposition() override;

    /// The host kept the registration.
    [[nodiscard]] bool isBound() const;
    void detachFrom(QObject* application);

private:
    QPointer<PhosphorControl::ApplicationController> m_app;
    PhosphorControl::PageController* m_firstPage = nullptr;
};

} // namespace Lambent::ControlModule
