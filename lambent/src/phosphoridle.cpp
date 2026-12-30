// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "IdleController.h"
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

void followCompositor(IdleController& idle, const PhosphorLiveController& compositor)
{
    const auto sync = [&idle, &compositor] {
        const bool isPhosphor = compositor.available();
        const bool ofCompositor = isPhosphor && !compositor.idleClaimed();
        // The times end before the other value changes, and start after it.
        if (ofCompositor) {
            idle.setCompositorOwnsIdle(true);
        }
        idle.setControlsComputer(!isPhosphor || compositor.isFullSession());
        idle.setCompositorOwnsIdle(ofCompositor);
    };
    sync();
    QObject::connect(&compositor, &PhosphorLiveController::availableChanged, &idle, sync);
    QObject::connect(&compositor, &PhosphorLiveController::idleClaimedChanged, &idle, sync);
    QObject::connect(&compositor, &PhosphorLiveController::sessionStatusChanged, &idle, sync);
}

} // namespace PhosphorShellApp
