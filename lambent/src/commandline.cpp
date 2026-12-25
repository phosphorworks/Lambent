// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CommandLine.h"

#include "version.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QStringList>

namespace Lambent {

CommandLineOptions answerCommandLine(int& argc, char** argv)
{
    QStringList arguments;
    for (int i = 0; i < argc; ++i) {
        // The application object takes the options of the QML debugger away, and here is none yet. The parser would
        // read the letters of the value as short options.
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (!argument.startsWith(QLatin1String("-qmljsdebugger"))
            && !argument.startsWith(QLatin1String("--qmljsdebugger"))) {
            arguments << argument;
        }
    }

    // parse() rather than process(): an unknown flag is not fatal here, so
    // the shell keeps ignoring what it does not understand. --help-all gets
    // the ordinary help text, since the extended Qt-options form is
    // reachable only through process(). The shell tier
    // carries no PhosphorI18n link (see barcontroller.cpp), so the
    // description is a plain literal like every other shell-side string.
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Lambent, a desktop shell"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption testMode(
        QStringLiteral("test-mode"),
        QStringLiteral("Let lambentctl set and save the shortcuts in the dialog of an app. For tests only."));
    parser.addOption(testMode);
    parser.parse(arguments);
    const bool help = parser.isSet(QStringLiteral("help")) || parser.isSet(QStringLiteral("help-all"));
    if (!help && !parser.isSet(QStringLiteral("version"))) {
        return {.testMode = parser.isSet(testMode)};
    }

    // The texts take the name and the version from the application object.
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("lambent"));
    QCoreApplication::setApplicationVersion(Lambent::VERSION_STRING);
    if (help) {
        parser.showHelp(0);
    }
    parser.showVersion();
    Q_UNREACHABLE_RETURN({});
}

} // namespace Lambent
