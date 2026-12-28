// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <memory>
#include <vector>

namespace PhosphorShellApp {

/// Makes every target of the shell's IPC socket and registers it on @p router,
/// with the check that reads the lock class of each function while the session
/// is locked. A new target is a file in this directory and one line in this
/// function.
[[nodiscard]] std::vector<std::unique_ptr<ShellIpcTarget>> registerShellIpcTargets(PhosphorIpc::IpcRouter* router,
                                                                                   const ShellIpcContext& context);

/// Registers @p target on the router of the appearance socket, with the same
/// check. False: the router has the target already.
[[nodiscard]] bool attachAppearanceTarget(PhosphorIpc::IpcRouter* router, AppearanceIpcTarget* target,
                                          const ShellScene* scene);

} // namespace PhosphorShellApp
