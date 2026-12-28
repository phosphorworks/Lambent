// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/ShellIpc.h"

#include "AppearanceIpcTarget.h"
#include "ipc/AppearanceControlTarget.h"
#include "ipc/AudioIpcTarget.h"
#include "ipc/BluetoothIpcTarget.h"
#include "ipc/BrightnessIpcTarget.h"
#include "ipc/ConfigIpcTarget.h"
#include "ipc/DockIpcTarget.h"
#include "ipc/IdleIpcTarget.h"
#include "ipc/MediaIpcTarget.h"
#include "ipc/NetworkIpcTarget.h"
#include "ipc/NotificationsIpcTarget.h"
#include "ipc/PanelIpcTargets.h"
#include "ipc/PortalIpcTargets.h"
#include "ipc/PowerIpcTargets.h"
#include "ipc/RadiosIpcTarget.h"
#include "ipc/SessionIpcTargets.h"
#include "ipc/ShellControlTarget.h"
#include "ipc/SurfaceIpcTargets.h"
#include "ipc/TrayIpcTargets.h"

#include <PhosphorIpc/IpcAccess.h>
#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>

#include <QPointer>

namespace PhosphorShellApp {

namespace {

/// Decides by the lock class of the function table what a call can do while the
/// session is locked. A function without a class is refused.
PhosphorIpc::IpcAccessCheck shellAccessCheck(const ShellScene* scene)
{
    return [scene = QPointer<const ShellScene>(scene)](const PhosphorIpc::IpcCallInfo& call) {
        using PhosphorIpc::IpcAccess;
        using PhosphorIpc::IpcLockClass;
        if (scene && !scene->isLocked()) {
            return IpcAccess{};
        }
        switch (call.lockClass.value_or(IpcLockClass::Refused)) {
        case IpcLockClass::Allowed:
            return IpcAccess{};
        case IpcLockClass::Reduced:
            return IpcAccess{.kind = IpcAccess::Kind::Reduce};
        case IpcLockClass::Refused:
            break;
        }
        return IpcAccess{.kind = IpcAccess::Kind::Deny,
                         .code = QString::fromLatin1(PhosphorIpc::ErrorCode::SessionLocked),
                         .message = QStringLiteral("The session is locked.")};
    };
}

} // namespace

std::vector<std::unique_ptr<ShellIpcTarget>> registerShellIpcTargets(PhosphorIpc::IpcRouter* router,
                                                                     const ShellIpcContext& context)
{
    router->setAccessCheck(shellAccessCheck(context.scene));
    std::vector<std::unique_ptr<ShellIpcTarget>> targets;
    targets.push_back(std::make_unique<AppearanceControlTarget>(context));
    targets.push_back(std::make_unique<AudioIpcTarget>(context));
    targets.push_back(std::make_unique<BarIpcTarget>(context));
    targets.push_back(std::make_unique<BatteryIpcTarget>(context));
    targets.push_back(std::make_unique<BluetoothIpcTarget>(context));
    targets.push_back(std::make_unique<BrightnessIpcTarget>(context));
    targets.push_back(std::make_unique<CheatsheetIpcTarget>(context));
    targets.push_back(std::make_unique<ClipboardIpcTarget>(context));
    targets.push_back(std::make_unique<ConfigIpcTarget>(context));
    targets.push_back(std::make_unique<DashboardIpcTarget>(context));
    targets.push_back(std::make_unique<DockIpcTarget>(context));
    targets.push_back(std::make_unique<FilePickerIpcTarget>(context));
    if (context.testMode) {
        targets.push_back(std::make_unique<GlobalShortcutsTestIpcTarget>(context));
    } else {
        targets.push_back(std::make_unique<GlobalShortcutsIpcTarget>(context));
    }
    targets.push_back(std::make_unique<IdleIpcTarget>(context));
    targets.push_back(std::make_unique<LauncherIpcTarget>(context));
    targets.push_back(std::make_unique<LockIpcTarget>(context));
    targets.push_back(std::make_unique<MediaIpcTarget>(context));
    targets.push_back(std::make_unique<NetworkIpcTarget>(context));
    targets.push_back(std::make_unique<NightLightIpcTarget>(context));
    targets.push_back(std::make_unique<NotificationsIpcTarget>(context));
    targets.push_back(std::make_unique<OsdIpcTarget>(context));
    targets.push_back(std::make_unique<PanelsIpcTarget>(context));
    targets.push_back(std::make_unique<PowerProfileIpcTarget>(context));
    targets.push_back(std::make_unique<RadiosIpcTarget>(context));
    targets.push_back(std::make_unique<SessionIpcTarget>(context));
    targets.push_back(std::make_unique<ShellControlTarget>(context));
    targets.push_back(std::make_unique<TrayIpcTarget>(context));
    for (const auto& target : targets) {
        if (!target->attach(router)) {
            qCCritical(lcShellIpc) << "the IPC target" << target->name() << "did not register";
        }
    }
    return targets;
}

bool attachAppearanceTarget(PhosphorIpc::IpcRouter* router, AppearanceIpcTarget* target, const ShellScene* scene)
{
    router->setAccessCheck(shellAccessCheck(scene));
    return target->attach(router);
}

} // namespace PhosphorShellApp
