// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plugin `lambent`, loaded as a settings app loads it.

#include <PhosphorControl/ModuleTestHost.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

class TestLambentModule : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // The module has no QML pages yet, so each page misses its file. Nothing else may be wrong.
    void theHostTakesTheModule()
    {
        QFile file(QStringLiteral(LAMBENT_MODULE_METADATA));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray pages =
            QJsonDocument::fromJson(file.readAll()).object().value(QLatin1String("Pages")).toArray();
        QCOMPARE(pages.size(), 7);

        QTemporaryDir staging;
        QVERIFY(staging.isValid());
        PhosphorControl::ModuleTestHost host(QStringLiteral(LAMBENT_CONTROL_MODULE));
        host.setStagingDirectory(staging.path());
        QStringList problems = host.run();
        for (const QJsonValue& page : pages) {
            const QString id = page[QLatin1String("Id")].toString();
            const auto isMissing = [&id](const QString& problem) {
                return problem.contains(id) && problem.contains(QLatin1String("QML source"))
                    && problem.contains(QLatin1String("does not exist"));
            };
            QVERIFY2(problems.removeIf(isMissing) == 1,
                     qPrintable(id + QLatin1String(": ") + problems.join(QLatin1Char('\n'))));
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }
};

QTEST_GUILESS_MAIN(TestLambentModule)
#include "test_lambent_module.moc"
