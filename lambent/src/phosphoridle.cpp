// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "IdleHolds.h"
#include "PhosphorLiveController.h"

#include <QPointer>

#include <utility>

namespace PhosphorShellApp {

IdleHolds::Phosphor phosphorIdle(PhosphorLiveController& compositor)
{
    const QPointer<PhosphorLiveController> live(&compositor);
    return {.isCompositor =
                [live] {
                    return live && live->available();
                },
            .isConnected =
                [live] {
                    return live && live->connected();
                },
            .inhibit =
                [live](const QString& reason, std::function<void(std::expected<QString, QString>)> done) {
                    if (live) {
                        live->inhibitIdle(reason, std::move(done));
                    }
                },
            .release =
                [live](const QString& id) {
                    if (live) {
                        live->releaseIdle(id);
                    }
                }};
}

void followCompositor(IdleHolds& holds, const PhosphorLiveController& compositor)
{
    QObject::connect(&compositor, &PhosphorLiveController::connectedChanged, &holds, &IdleHolds::compositorChanged);
    QObject::connect(&compositor, &PhosphorLiveController::availableChanged, &holds, &IdleHolds::compositorChanged);
}

} // namespace PhosphorShellApp
