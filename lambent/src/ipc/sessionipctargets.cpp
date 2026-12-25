// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/SessionIpcTargets.h"

#include <PhosphorIpc/IpcProtocol.h>

namespace PhosphorShellApp {

LockIpcTarget::LockIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("lock"),
                     {{.name = QStringLiteral("lock"),
                       .lockClass = PhosphorIpc::IpcLockClass::Allowed,
                       .description = QStringLiteral("Locks the session."),
                       .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                                   .description = QStringLiteral("The compositor cannot lock the session.")},
                                  {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                                   .description = QStringLiteral("The shell shows no surfaces now.")}}}})
{
}

void LockIpcTarget::lock()
{
    const auto done = context().scene->ask("lockSession");
    if (done == false) {
        fail(PhosphorIpc::ErrorCode::NotSupported, QStringLiteral("The compositor cannot lock the session."));
        return;
    }
    expectDone(done);
}

} // namespace PhosphorShellApp
