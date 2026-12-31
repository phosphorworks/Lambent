// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plugin `lambent`, loaded as a settings app loads it.

#include <PhosphorControl/ModuleTestHost.h>

#include <QTemporaryDir>
#include <QTest>

class TestLambentModule : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void theHostTakesTheModule()
    {
        QTemporaryDir staging;
        QVERIFY(staging.isValid());
        PhosphorControl::ModuleTestHost host(QStringLiteral(LAMBENT_CONTROL_MODULE));
        host.setStagingDirectory(staging.path());
        const QStringList problems = host.run();
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }
};

QTEST_GUILESS_MAIN(TestLambentModule)
#include "test_lambent_module.moc"
