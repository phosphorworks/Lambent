// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The start of main(): the command line, and then the QGuiApplication. The
// first must not take the windows of the shell away from screen readers.

#include "CommandLine.h"
#include "version.h"

#include <QAccessible>
#include <QGuiApplication>
#include <QProcess>
#include <QQuickWindow>
#include <QTest>

class TestCommandLine : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void aWindowHasAnAccessibleObject()
    {
        QQuickWindow window;
        QVERIFY(QAccessible::queryAccessibleInterface(&window));
    }

    void theOptionsOfTheQmlDebuggerAreNoRequest()
    {
        // `services` has the letter of -v, and `host` the one of -h. An answer would end this process.
        for (const char* const option : {"-qmljsdebugger=port:1,services:x", "--qmljsdebugger=port:1,host:x"}) {
            QByteArray program("lambent");
            QByteArray debugger(option);
            char* arguments[] = {program.data(), debugger.data(), nullptr};
            int count = 2;
            Lambent::answerCommandLine(count, arguments);
            QCOMPARE(count, 2);
        }
    }

    void testModeIsOnlyOnWithItsOption()
    {
        QByteArray program("lambent");
        QByteArray option("--test-mode");
        char* arguments[] = {program.data(), option.data(), nullptr};
        int count = 1;
        QVERIFY(!Lambent::answerCommandLine(count, arguments).testMode);
        count = 2;
        QVERIFY(Lambent::answerCommandLine(count, arguments).testMode);
    }

    void answersWithNoDisplay_data()
    {
        QTest::addColumn<QString>("option");
        QTest::addColumn<QString>("answer");
        const QString version = QStringLiteral("lambent %1\n").arg(Lambent::VERSION_STRING);
        QTest::newRow("version") << QStringLiteral("--version") << version;
        QTest::newRow("help") << QStringLiteral("--help") << QStringLiteral("Lambent, a desktop shell");
        QTest::newRow("help-all") << QStringLiteral("--help-all") << QStringLiteral("Lambent, a desktop shell");
        // A flag that the shell does not know does not stop the answer.
        QTest::newRow("unknown flag") << QStringLiteral("--unknown --version") << version;
    }

    void answersWithNoDisplay()
    {
        QFETCH(QString, option);
        QFETCH(QString, answer);
        QProcess process;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        // A QGuiApplication would abort with this platform.
        environment.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("none-such"));
        process.setProcessEnvironment(environment);
        process.start(QCoreApplication::applicationFilePath(), option.split(QLatin1Char(' ')));
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitStatus(), QProcess::NormalExit);
        QCOMPARE(process.exitCode(), 0);
        const QString output = QString::fromLocal8Bit(process.readAllStandardOutput());
        QVERIFY2(output.contains(answer), qPrintable(output));
    }
};

int main(int argc, char** argv)
{
    Lambent::answerCommandLine(argc, argv);
    QGuiApplication app(argc, argv);
    TestCommandLine test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_command_line.moc"
