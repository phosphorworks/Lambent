// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace Lambent {

/// Answer --help, --help-all and --version, and end the process. Return for
/// every other command line.
///
/// Call it before QGuiApplication exists: these options need no display, so a
/// box without a compositor still gets an answer on stdout.
///
/// It makes an application object only when it ends the process. Qt removes
/// the accessibility factories when an application object goes away, and the
/// factory of Qt Quick does not come back. An object that ends before the
/// QGuiApplication thus hides every window of the shell from screen readers.
void answerCommandLine(int& argc, char** argv);

} // namespace Lambent
