// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <PhosphorIpc/IpcAccess.h>

#include <memory>
#include <vector>

namespace PhosphorShellApp {

/// Makes every target of the shell's IPC socket and registers it on @p router.
/// A new target is a file in this directory and one line in this function.
[[nodiscard]] std::vector<std::unique_ptr<ShellIpcTarget>> registerShellIpcTargets(PhosphorIpc::IpcRouter* router,
                                                                                   const ShellIpcContext& context);

/// The check that decides what a call can do while the session is locked. It
/// reads the lock class of the function table. A function without a class is
/// refused. Set it on each router of the process.
[[nodiscard]] PhosphorIpc::IpcAccessCheck shellAccessCheck(const ShellScene* scene);

} // namespace PhosphorShellApp
