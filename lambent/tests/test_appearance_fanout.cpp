// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// End-to-end tests for AppearanceTemplateFanout:
// real PNG wallpaper -> AppearanceLibrary (in-process PaletteGenerator with
// PATH cleared) -> AppearanceStore -> AppearanceFeed -> AppearancePublisher ->
// async TemplateFanout.

#include "AppearanceFeed.h"
#include "AppearancePublisher.h"
#include "AppearanceSnapshot.h"
#include "AppearanceTemplateFanout.h"

#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QColor>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QVariantMap>

#include <utility>

using namespace PhosphorShellApp;
using PhosphorShellPicker::AppearanceLibrary;
using PhosphorTheme::AppearanceStore;

namespace {

bool writeTextFile(const QString& path, const QByteArray& content)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(content) == content.size();
}

QString readTextFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

AppearanceSnapshot makeSnapshot(bool dark, const QColor& primary, const QColor& background, int focusStop = -1)
{
    AppearanceSnapshot snap;
    snap.dark = dark;
    snap.focusStop = focusStop;
    snap.roles.insert(QStringLiteral("primary"), primary);
    snap.roles.insert(QStringLiteral("background"), background);
    return snap;
}

bool createManifest(const QString& manifestPath, const QString& templatePath, const QString& outputPath)
{
    const QJsonObject entry{
        {QStringLiteral("input"), templatePath},
        {QStringLiteral("output"), outputPath},
        {QStringLiteral("enabled"), true},
    };
    const QJsonObject root{{QStringLiteral("templates"), QJsonArray{entry}}};
    return writeTextFile(manifestPath, QJsonDocument(root).toJson(QJsonDocument::Compact));
}

} // namespace

class TestAppearanceFanout final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void cleanup()
    {
        QThreadPool::globalInstance()->waitForDone(5000);
    }

    void endToEndWallpaperPaletteFanout()
    {
        // Clear PATH so no external matugen executable can be resolved.
        const QByteArray oldPath = qgetenv("PATH");
        const bool hadPath = qEnvironmentVariableIsSet("PATH");
        const auto restorePath = qScopeGuard([&] {
            if (hadPath) {
                qputenv("PATH", oldPath);
            } else {
                qunsetenv("PATH");
            }
        });
        qputenv("PATH", "");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(5000);
            QCoreApplication::processEvents();
        });

        // Real colorful PNG wallpaper for in-process PaletteGenerator.
        QImage wallpaper(64, 64, QImage::Format_RGB32);
        wallpaper.fill(QColor(0x1b, 0x6b, 0x93));
        for (int y = 0; y < 32; ++y) {
            for (int x = 0; x < 32; ++x) {
                wallpaper.setPixelColor(x, y, QColor(0xe0, 0x5a, 0x47));
            }
        }
        const QString pngPath = dir.filePath(QStringLiteral("wallpaper.png"));
        QVERIFY(wallpaper.save(pngPath, "PNG"));

        const QString templatePath = dir.filePath(QStringLiteral("colors.conf.template"));
        const QString outputPath = dir.filePath(QStringLiteral("out/colors.conf"));
        const QString manifestPath = dir.filePath(QStringLiteral("templates.json"));
        QVERIFY(writeTextFile(templatePath,
                              QByteArrayLiteral("primary={{primary}}\n"
                                                "background={{background}}\n"
                                                "primary_rgb={{primary.rgb}}\n")));
        QVERIFY(createManifest(manifestPath, templatePath, outputPath));

        AppearanceStore store{QString()};
        AppearancePublisher publisher;
        AppearanceFeed feed(&store, &publisher);
        AppearanceLibrary library(&store, QString());
        AppearanceTemplateFanout fanout(&publisher, manifestPath);
        QSignalSpy fanoutSpy(&fanout, &AppearanceTemplateFanout::fanoutFinished);

        QVERIFY(store.setValue(QStringLiteral("palette"), QStringLiteral("wallpaper")));
        QVERIFY(store.setWallpaper(pngPath, QString(), QStringLiteral("fill")));

        // Wait for PaletteGenerator (with PATH empty) to populate wallpaperPalette.
        QTRY_VERIFY_WITH_TIMEOUT(
            store.values().value(QStringLiteral("wallpaperPalette")).toMap().value(QStringLiteral("path")).toString()
                == pngPath,
            10000);

        QVERIFY(publisher.snapshot().has_value());
        const AppearanceSnapshot expected = *publisher.snapshot();
        const QColor expectedPrimary = expected.roles.value(QStringLiteral("primary"));
        const QColor expectedBackground = expected.roles.value(QStringLiteral("background"));
        QVERIFY(expectedPrimary.isValid());
        QVERIFY(expectedBackground.isValid());

        const QString expectedContent = QStringLiteral("primary=%1\nbackground=%2\nprimary_rgb=%3, %4, %5\n")
                                            .arg(expectedPrimary.toRgb().name(QColor::HexRgb).toUpper(),
                                                 expectedBackground.toRgb().name(QColor::HexRgb).toUpper())
                                            .arg(expectedPrimary.red())
                                            .arg(expectedPrimary.green())
                                            .arg(expectedPrimary.blue());

        // Template file renders atomically with the final generated palette.
        QTRY_COMPARE_WITH_TIMEOUT(readTextFile(outputPath), expectedContent, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!fanoutSpy.isEmpty(), 5000);
        const QVariantList lastFanout = fanoutSpy.constLast();
        QCOMPARE(lastFanout.at(0).toInt(), 1);
        QVERIFY(lastFanout.at(1).toStringList().isEmpty());
    }

    void previewEditsDoNotTriggerFanoutUntilApply()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(5000);
            QCoreApplication::processEvents();
        });

        const QString templatePath = dir.filePath(QStringLiteral("theme.css.template"));
        const QString outputPath = dir.filePath(QStringLiteral("theme.css"));
        const QString manifestPath = dir.filePath(QStringLiteral("templates.json"));
        QVERIFY(writeTextFile(templatePath, QByteArrayLiteral("bg={{background}};primary={{primary}};")));
        QVERIFY(createManifest(manifestPath, templatePath, outputPath));

        AppearanceStore store{QString()};
        AppearancePublisher publisher;
        AppearanceFeed feed(&store, &publisher);
        AppearanceTemplateFanout fanout(&publisher, manifestPath);
        QSignalSpy fanoutSpy(&fanout, &AppearanceTemplateFanout::fanoutFinished);

        // Start a preview and mutate mode, focus stop, and followSystemColorScheme.
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(QStringLiteral("colorMode"), QStringLiteral("light")));
        QVERIFY(store.setValue(QStringLiteral("focusStop"), 2));
        QVERIFY(store.setValue(QStringLiteral("followSystemColorScheme"), true));

        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();

        // Nothing is rendered during the preview.
        QCOMPARE(fanoutSpy.size(), 0);
        QVERIFY(!QFileInfo::exists(outputPath));

        // Revert preview: still nothing published.
        store.revertPreview();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(fanoutSpy.size(), 0);

        // Make a preview edit and commit with applyPreview().
        QVERIFY(store.setValue(QStringLiteral("colorMode"), QStringLiteral("light")));
        QVERIFY(store.setValue(QStringLiteral("focusStop"), 2));
        QVERIFY(store.applyPreview());

        QVERIFY(publisher.snapshot().has_value());
        const AppearanceSnapshot applied = *publisher.snapshot();
        QVERIFY(!applied.dark);
        QCOMPARE(applied.focusStop, 2);

        const QString expectedCss =
            QStringLiteral("bg=%1;primary=%2;")
                .arg(applied.roles.value(QStringLiteral("background")).toRgb().name(QColor::HexRgb).toUpper(),
                     applied.roles.value(QStringLiteral("primary")).toRgb().name(QColor::HexRgb).toUpper());

        QTRY_COMPARE_WITH_TIMEOUT(fanoutSpy.size(), 1, 5000);
        QCOMPARE(fanoutSpy.at(0).at(0).toInt(), 1);
        QVERIFY(fanoutSpy.at(0).at(1).toStringList().isEmpty());
        QCOMPARE(readTextFile(outputPath), expectedCss);
    }

    void rapidSequentialCommitsSerializeFinalPaletteWins()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(10000);
            QCoreApplication::processEvents();
        });

        const QString templatePath = dir.filePath(QStringLiteral("rapid.template"));
        const QString outputPath = dir.filePath(QStringLiteral("rapid.out"));
        const QString manifestPath = dir.filePath(QStringLiteral("templates.json"));
        QVERIFY(writeTextFile(templatePath, QByteArrayLiteral("{{primary}}|{{background}}")));
        QVERIFY(createManifest(manifestPath, templatePath, outputPath));

        AppearancePublisher publisher;
        AppearanceTemplateFanout fanout(&publisher, manifestPath);
        QSignalSpy fanoutSpy(&fanout, &AppearanceTemplateFanout::fanoutFinished);

        // Publish 25 rapid commits. Superseded generations skip and the final
        // snapshot must win on disk.
        for (int i = 0; i < 24; ++i) {
            publisher.publish(makeSnapshot(true, QColor(10 + i * 5, 40, 80), QColor(16, 16, 20 + i)));
        }
        const QColor finalPrimary(0xab, 0x12, 0xcd);
        const QColor finalBackground(0x10, 0x20, 0x30);
        publisher.publish(makeSnapshot(false, finalPrimary, finalBackground, 1));

        QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
        QTRY_VERIFY_WITH_TIMEOUT(!fanoutSpy.isEmpty(), 5000);
        QCOMPARE(readTextFile(outputPath), QStringLiteral("#AB12CD|#102030"));
        for (const QVariantList& args : std::as_const(fanoutSpy)) {
            QCOMPARE(args.at(0).toInt(), 1);
            QVERIFY(args.at(1).toStringList().isEmpty());
        }
    }

    void missingManifestIsQuietNoOp()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(5000);
            QCoreApplication::processEvents();
        });

        const QString absentManifest = dir.filePath(QStringLiteral("does-not-exist.json"));
        AppearancePublisher publisher;
        AppearanceTemplateFanout fanout(&publisher, absentManifest);
        QSignalSpy fanoutSpy(&fanout, &AppearanceTemplateFanout::fanoutFinished);

        publisher.publish(makeSnapshot(true, QColor(0x11, 0x22, 0x33), QColor(0x0a, 0x0b, 0x0c)));
        fanout.sync();

        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(fanoutSpy.size(), 0);
        QVERIFY(!QFileInfo::exists(absentManifest));
    }

    void missingManifestRestoreAndRecommitRenders()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(5000);
            QCoreApplication::processEvents();
        });

        const QString templatePath = dir.filePath(QStringLiteral("restore.template"));
        const QString outputPath = dir.filePath(QStringLiteral("restore.out"));
        const QString manifestPath = dir.filePath(QStringLiteral("templates.json"));
        QVERIFY(writeTextFile(templatePath, QByteArrayLiteral("{{primary}}")));
        QVERIFY(createManifest(manifestPath, templatePath, outputPath));

        const AppearanceSnapshot s1 = makeSnapshot(true, QColor(0x11, 0x22, 0x33), QColor(0x0a, 0x0b, 0x0c));
        const AppearanceSnapshot s2 = makeSnapshot(true, QColor(0x44, 0x55, 0x66), QColor(0x0d, 0x0e, 0x0f));

        AppearancePublisher publisher;
        AppearanceTemplateFanout fanout(&publisher, manifestPath);
        QSignalSpy fanoutSpy(&fanout, &AppearanceTemplateFanout::fanoutFinished);

        // Render S1 while manifest exists.
        publisher.publish(s1);
        QTRY_COMPARE_WITH_TIMEOUT(fanoutSpy.size(), 1, 5000);
        QCOMPARE(readTextFile(outputPath), QStringLiteral("#112233"));

        // Remove manifest and output, then publish S2 (quiet no-op resets cached roles).
        QVERIFY(QFile::remove(manifestPath));
        QVERIFY(QFile::remove(outputPath));
        publisher.publish(s2);
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(fanoutSpy.size(), 1);
        QVERIFY(!QFileInfo::exists(outputPath));

        // Restore manifest and re-commit S1: must render S1 again cleanly.
        QVERIFY(createManifest(manifestPath, templatePath, outputPath));
        publisher.publish(s1);
        QTRY_COMPARE_WITH_TIMEOUT(fanoutSpy.size(), 2, 5000);
        QCOMPARE(fanoutSpy.at(1).at(0).toInt(), 1);
        QVERIFY(fanoutSpy.at(1).at(1).toStringList().isEmpty());
        QCOMPARE(readTextFile(outputPath), QStringLiteral("#112233"));
    }

    void anEditOfTheManifestRendersAgain()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(5000);
            QCoreApplication::processEvents();
        });
        const QString templatePath = dir.filePath(QStringLiteral("a.template"));
        const QString firstPath = dir.filePath(QStringLiteral("first.out"));
        const QString secondPath = dir.filePath(QStringLiteral("second.out"));
        const QString manifestPath = dir.filePath(QStringLiteral("templates.json"));
        QVERIFY(writeTextFile(templatePath, QByteArrayLiteral("{{primary}}")));
        QVERIFY(createManifest(manifestPath, templatePath, firstPath));

        AppearancePublisher publisher;
        publisher.publish(makeSnapshot(true, QColor(0x11, 0x22, 0x33), QColor(0x0a, 0x0b, 0x0c)));
        AppearanceTemplateFanout fanout(&publisher, manifestPath);
        QSignalSpy finished(&fanout, &AppearanceTemplateFanout::fanoutFinished);
        QSignalSpy messages(&fanout, &AppearanceTemplateFanout::fileMistake);
        // The file as it is now counts at once.
        fanout.followFile();
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(readTextFile(firstPath), QStringLiteral("#112233"));

        QVERIFY(createManifest(manifestPath, templatePath, secondPath));
        QTRY_COMPARE(readTextFile(secondPath), QStringLiteral("#112233"));
        QCOMPARE(messages.size(), 0);
        QVERIFY(fanout.mistakes().isEmpty());

        // One wrong entry is left out, and the other one renders.
        QVERIFY(QFile::remove(secondPath));
        const QJsonObject good{{QStringLiteral("input"), templatePath}, {QStringLiteral("output"), secondPath}};
        const QJsonObject wrong{{QStringLiteral("input"), templatePath}, {QStringLiteral("output"), 1}};
        const auto manifest = [](const QJsonArray& templates) {
            return QJsonDocument(QJsonObject{{QStringLiteral("templates"), templates}}).toJson();
        };
        QVERIFY(writeTextFile(manifestPath, manifest({good, wrong})));
        QTRY_COMPARE(messages.size(), 1);
        QCOMPARE(messages.at(0).at(0).toString(),
                 QStringLiteral("templates.json: in template 2, output must be text. Leaving it out."));
        QCOMPARE(readTextFile(secondPath), QStringLiteral("#112233"));
        QCOMPARE(fanout.mistakes().size(), 1);

        // Other colors render with the same mistake, and only the edit has the message.
        const int before = finished.size();
        publisher.publish(makeSnapshot(true, QColor(0x44, 0x55, 0x66), QColor(0x0a, 0x0b, 0x0c)));
        QTRY_COMPARE(readTextFile(secondPath), QStringLiteral("#445566"));
        QTRY_VERIFY(finished.size() > before);
        QCOMPARE(messages.size(), 1);

        // A file that cannot be read keeps the manifest from before, also for other colors.
        QVERIFY(writeTextFile(manifestPath, "{"));
        QTRY_COMPARE(messages.size(), 2);
        QVERIFY(messages.at(1).at(0).toString().endsWith(QLatin1String("Keeping the current settings.")));
        QCOMPARE(readTextFile(secondPath), QStringLiteral("#445566"));
        publisher.publish(makeSnapshot(true, QColor(0x77, 0x88, 0x99), QColor(0x0a, 0x0b, 0x0c)));
        QTRY_COMPARE(readTextFile(secondPath), QStringLiteral("#778899"));
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(messages.size(), 2);
        QCOMPARE(fanout.mistakes().size(), 1);
        QVERIFY(fanout.mistakes().at(0).line > 0);
        // So does a file with no list.
        QVERIFY(writeTextFile(manifestPath, R"({"templates": {}})"));
        QTRY_COMPARE(messages.size(), 3);
        QCOMPARE(messages.at(2).at(0).toString(),
                 QStringLiteral("templates.json: templates must be a list. Keeping the current value."));

        // While held, an edit waits, and other colors use the manifest from before.
        fanout.setFileHeld(true);
        QVERIFY(QFile::remove(firstPath));
        QVERIFY(createManifest(manifestPath, templatePath, firstPath));
        publisher.publish(makeSnapshot(true, QColor(0xaa, 0xbb, 0xcc), QColor(0x0a, 0x0b, 0x0c)));
        QTRY_COMPARE(readTextFile(secondPath), QStringLiteral("#AABBCC"));
        QTest::qWait(500);
        QVERIFY(!QFile::exists(firstPath));
        fanout.setFileHeld(false);
        QTRY_COMPARE(readTextFile(firstPath), QStringLiteral("#AABBCC"));
        QVERIFY(fanout.mistakes().isEmpty());

        // Without the file, there is nothing to render and nothing to tell.
        QVERIFY(writeTextFile(manifestPath, "{"));
        QTRY_COMPARE(messages.size(), 4);
        QVERIFY(QFile::remove(manifestPath));
        QTRY_VERIFY(fanout.mistakes().isEmpty());
        const int runs = finished.size();
        publisher.publish(makeSnapshot(true, QColor(0x11, 0x22, 0x33), QColor(0x0a, 0x0b, 0x0c)));
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), runs);
        QCOMPARE(messages.size(), 4);
    }

    // The result of a run comes from the event loop, so the test decides what happens before it.
    void aRunThatEndsLate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(5000);
            QCoreApplication::processEvents();
        });
        const QString wrongPath = dir.filePath(QStringLiteral("wrong.json"));
        const QString goodPath = dir.filePath(QStringLiteral("good.json"));
        QVERIFY(writeTextFile(wrongPath, R"({"templates": [1]})"));
        QVERIFY(writeTextFile(goodPath, R"({"templates": []})"));
        AppearancePublisher publisher;
        publisher.publish(makeSnapshot(true, QColor(0x11, 0x22, 0x33), QColor(0x0a, 0x0b, 0x0c)));

        // In a hold, the message comes after the end of the hold.
        AppearanceTemplateFanout held(&publisher, wrongPath);
        QSignalSpy heldFinished(&held, &AppearanceTemplateFanout::fanoutFinished);
        QSignalSpy heldMessages(&held, &AppearanceTemplateFanout::fileMistake);
        held.followFile();
        held.setFileHeld(true);
        QTRY_COMPARE(heldFinished.size(), 1);
        QCOMPARE(heldMessages.size(), 0);
        held.setFileHeld(false);
        QCOMPARE(heldMessages.size(), 1);
        QCOMPARE(heldMessages.at(0).at(0).toString(),
                 QStringLiteral("wrong.json: template 1 must be an object. Leaving it out."));

        // The mistakes of an earlier manifest do not count for the next one.
        AppearanceTemplateFanout changed(&publisher, wrongPath);
        QSignalSpy finished(&changed, &AppearanceTemplateFanout::fanoutFinished);
        QSignalSpy messages(&changed, &AppearanceTemplateFanout::fileMistake);
        changed.followFile();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        changed.setManifestPath(goodPath);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(messages.size(), 0);
        QVERIFY(changed.mistakes().isEmpty());
    }

    void aFaultyManifestAtTheStart()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString manifestPath = dir.filePath(QStringLiteral("templates.json"));
        QVERIFY(writeTextFile(manifestPath, "{"));
        AppearancePublisher publisher;
        AppearanceTemplateFanout fanout(&publisher, manifestPath);
        QSignalSpy messages(&fanout, &AppearanceTemplateFanout::fileMistake);
        fanout.followFile();
        QTRY_COMPARE(messages.size(), 1);
        QVERIFY(messages.at(0).at(0).toString().endsWith(QLatin1String("Using the defaults.")));
    }

    void destroyMidFlightDoesNotCrash()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto waitWorkers = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone(10000);
            QCoreApplication::processEvents();
        });

        QJsonArray entries;
        for (int i = 0; i < 8; ++i) {
            const QString tplPath = dir.filePath(QStringLiteral("t%1.template").arg(i));
            const QString outPath = dir.filePath(QStringLiteral("out%1.txt").arg(i));
            QVERIFY(writeTextFile(tplPath, QByteArrayLiteral("p={{primary}}\nb={{background}}\n")));
            entries.append(QJsonObject{
                {QStringLiteral("input"), tplPath},
                {QStringLiteral("output"), outPath},
                {QStringLiteral("enabled"), true},
            });
        }
        const QString manifestPath = dir.filePath(QStringLiteral("templates.json"));
        QVERIFY(
            writeTextFile(manifestPath, QJsonDocument(QJsonObject{{QStringLiteral("templates"), entries}}).toJson()));

        AppearancePublisher publisher;
        {
            AppearanceTemplateFanout fanout(&publisher, manifestPath);
            for (int i = 0; i < 10; ++i) {
                publisher.publish(makeSnapshot(true, QColor(20 + i * 10, 50, 90), QColor(12, 14, 18)));
            }
            // Destroy fanout immediately while worker tasks are queued/in flight.
        }

        // Let every worker finish and drain any queued main-thread events safely.
        QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
        QCoreApplication::processEvents();
    }
};

QTEST_MAIN(TestAppearanceFanout)
#include "test_appearance_fanout.moc"
