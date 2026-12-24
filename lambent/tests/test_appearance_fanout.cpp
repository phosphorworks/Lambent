// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// End-to-end tests for AppearanceTemplateFanout and AppearanceDBusService:
// real PNG wallpaper -> AppearanceLibrary (in-process PaletteGenerator with
// PATH cleared) -> AppearanceStore -> AppearanceFeed -> AppearancePublisher ->
// async TemplateFanout + org.phosphor_works.Appearance on a private dbus-daemon.

#include "AppearanceDBusService.h"
#include "AppearanceFeed.h"
#include "AppearancePublisher.h"
#include "AppearanceSnapshot.h"
#include "AppearanceTemplateFanout.h"

#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QColor>
#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QVariantMap>

#include <memory>
#include <utility>

using namespace PhosphorShellApp;
using PhosphorShellPicker::AppearanceLibrary;
using PhosphorTheme::AppearanceStore;

namespace {

const QString TestServiceName = QStringLiteral("org.phosphor_works.Test.Appearance");
const QString AppearancePath = QString::fromLatin1(AppearanceDBusService::kObjectPath);
const QString AppearanceIface = QString::fromLatin1(AppearanceDBusService::kInterfaceName);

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

QVariantMap demarshalMap(const QVariant& value)
{
    if (value.metaType().id() == QMetaType::QVariantMap) {
        return value.toMap();
    }
    if (value.metaType() == QMetaType::fromType<QDBusArgument>()) {
        QVariantMap map;
        value.value<QDBusArgument>() >> map;
        return map;
    }
    return {};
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

class PaletteSignalListener final : public QObject
{
    Q_OBJECT
public:
    struct Event
    {
        QString mode;
        QVariantMap colors;
    };

    QList<Event> events;

public Q_SLOTS:
    void onPaletteChanged(const QString& mode, const QVariantMap& colors)
    {
        events.append(Event{mode, colors});
    }
};

class TestAppearanceFanout final : public QObject
{
    Q_OBJECT

    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QDBusConnection> m_serviceConn;
    std::unique_ptr<QDBusConnection> m_clientConn;
    int m_connCounter = 0;
    QString m_serviceConnName;
    QString m_clientConnName;

    QDBusMessage callAppearance(const QString& member)
    {
        const QDBusMessage msg =
            QDBusMessage::createMethodCall(TestServiceName, AppearancePath, AppearanceIface, member);
        return m_clientConn->call(msg, QDBus::BlockWithGui, 3000);
    }

    QString dbusMode()
    {
        const QDBusMessage reply = callAppearance(QStringLiteral("Mode"));
        return reply.type() == QDBusMessage::ReplyMessage ? reply.arguments().value(0).toString()
                                                          : QStringLiteral("<error>");
    }

    int dbusFocusStop()
    {
        const QDBusMessage reply = callAppearance(QStringLiteral("FocusStop"));
        return reply.type() == QDBusMessage::ReplyMessage ? reply.arguments().value(0).toInt() : -99;
    }

    QVariantMap dbusColors()
    {
        const QDBusMessage reply = callAppearance(QStringLiteral("Colors"));
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
            return {};
        }
        return demarshalMap(reply.arguments().at(0));
    }

    QString dbusPaletteJson()
    {
        const QDBusMessage reply = callAppearance(QStringLiteral("PaletteJson"));
        return reply.type() == QDBusMessage::ReplyMessage ? reply.arguments().value(0).toString() : QString();
    }

private Q_SLOTS:
    void initTestCase()
    {
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY2(m_daemon.waitForReadyRead(5000), "private dbus-daemon did not print its address");
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        QVERIFY(!m_address.isEmpty());
    }

    void cleanupTestCase()
    {
        QThreadPool::globalInstance()->waitForDone(5000);
        if (m_daemon.state() != QProcess::NotRunning) {
            m_daemon.terminate();
            if (!m_daemon.waitForFinished(3000)) {
                m_daemon.kill();
                m_daemon.waitForFinished(1000);
            }
        }
    }

    void init()
    {
        ++m_connCounter;
        m_serviceConnName = QStringLiteral("appearance-service-%1").arg(m_connCounter);
        m_clientConnName = QStringLiteral("appearance-client-%1").arg(m_connCounter);
        m_serviceConn = std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, m_serviceConnName));
        m_clientConn = std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, m_clientConnName));
        QVERIFY(m_serviceConn->isConnected());
        QVERIFY(m_clientConn->isConnected());
    }

    void cleanup()
    {
        QThreadPool::globalInstance()->waitForDone(5000);
        m_clientConn.reset();
        m_serviceConn.reset();
        QDBusConnection::disconnectFromBus(m_clientConnName);
        QDBusConnection::disconnectFromBus(m_serviceConnName);
    }

    void endToEndWallpaperPaletteFanoutAndDBus()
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
        AppearanceDBusService dbusService(&publisher, *m_serviceConn, TestServiceName);
        QVERIFY(dbusService.registerService());

        PaletteSignalListener listener;
        QVERIFY(m_clientConn->connect(TestServiceName, AppearancePath, AppearanceIface,
                                      QStringLiteral("PaletteChanged"), &listener,
                                      SLOT(onPaletteChanged(QString, QVariantMap))));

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

        // D-Bus PaletteChanged arrived with the committed generated colors.
        QTRY_VERIFY_WITH_TIMEOUT(!listener.events.isEmpty()
                                     && listener.events.constLast().colors.value(QStringLiteral("primary")).toString()
                                         == expectedPrimary.toRgb().name(QColor::HexRgb),
                                 5000);
        QCOMPARE(listener.events.constLast().mode, QStringLiteral("dark"));
        QCOMPARE(listener.events.constLast().colors.value(QStringLiteral("background")).toString(),
                 expectedBackground.toRgb().name(QColor::HexRgb));

        // D-Bus methods match the published snapshot.
        QCOMPARE(dbusMode(), QStringLiteral("dark"));
        QCOMPARE(dbusFocusStop(), -1);
        const QVariantMap remoteColors = dbusColors();
        QCOMPARE(remoteColors.value(QStringLiteral("primary")).toString(),
                 expectedPrimary.toRgb().name(QColor::HexRgb));
        QCOMPARE(remoteColors.value(QStringLiteral("background")).toString(),
                 expectedBackground.toRgb().name(QColor::HexRgb));

        const QJsonDocument parsedJson = QJsonDocument::fromJson(dbusPaletteJson().toUtf8());
        QVERIFY(parsedJson.isObject());
        QCOMPARE(parsedJson.object(), Appearance::colorsToJson(expected));
    }

    void previewEditsDoNotTriggerFanoutOrDBusUntilApply()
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
        AppearanceDBusService dbusService(&publisher, *m_serviceConn, TestServiceName);
        QVERIFY(dbusService.registerService());

        PaletteSignalListener listener;
        QVERIFY(m_clientConn->connect(TestServiceName, AppearancePath, AppearanceIface,
                                      QStringLiteral("PaletteChanged"), &listener,
                                      SLOT(onPaletteChanged(QString, QVariantMap))));
        QSignalSpy fanoutSpy(&fanout, &AppearanceTemplateFanout::fanoutFinished);

        // Start a preview and mutate mode, focus stop, and followSystemColorScheme.
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(QStringLiteral("colorMode"), QStringLiteral("light")));
        QVERIFY(store.setValue(QStringLiteral("focusStop"), 2));
        QVERIFY(store.setValue(QStringLiteral("followSystemColorScheme"), true));

        // Synchronize both D-Bus and the worker pool.
        QCOMPARE(dbusMode(), QStringLiteral("dark"));
        QCOMPARE(dbusFocusStop(), -1);
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();

        // Neither template fan-out nor D-Bus emitted during preview.
        QCOMPARE(fanoutSpy.size(), 0);
        QVERIFY(!QFileInfo::exists(outputPath));
        QCOMPARE(listener.events.size(), 0);

        // Revert preview: still nothing published.
        store.revertPreview();
        QCOMPARE(dbusMode(), QStringLiteral("dark"));
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(fanoutSpy.size(), 0);
        QCOMPARE(listener.events.size(), 0);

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

        QTRY_COMPARE_WITH_TIMEOUT(listener.events.size(), 1, 5000);
        QCOMPARE(listener.events.at(0).mode, QStringLiteral("light"));
        QCOMPARE(listener.events.at(0).colors.value(QStringLiteral("primary")).toString(),
                 applied.roles.value(QStringLiteral("primary")).toRgb().name(QColor::HexRgb));
        QCOMPARE(dbusMode(), QStringLiteral("light"));
        QCOMPARE(dbusFocusStop(), 2);

        const QJsonDocument parsedJson = QJsonDocument::fromJson(dbusPaletteJson().toUtf8());
        QVERIFY(parsedJson.isObject());
        QCOMPARE(parsedJson.object(), Appearance::colorsToJson(applied));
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

    void dbusUnsetAndWithdrawalState()
    {
        AppearancePublisher publisher;
        AppearanceDBusService dbusService(&publisher, *m_serviceConn, TestServiceName);
        QVERIFY(dbusService.registerService());

        PaletteSignalListener listener;
        QVERIFY(m_clientConn->connect(TestServiceName, AppearancePath, AppearanceIface,
                                      QStringLiteral("PaletteChanged"), &listener,
                                      SLOT(onPaletteChanged(QString, QVariantMap))));

        // Before first publish: empty mode, -1 focus stop, empty colors, "{}" JSON.
        QCOMPARE(dbusMode(), QString());
        QCOMPARE(dbusFocusStop(), -1);
        QVERIFY(dbusColors().isEmpty());
        QCOMPARE(dbusPaletteJson(), QStringLiteral("{}"));

        // Publish a snapshot.
        AppearanceSnapshot snap = makeSnapshot(true, QColor(0x33, 0x66, 0x99), QColor(0x10, 0x14, 0x18), 3);
        publisher.publish(snap);
        QTRY_COMPARE_WITH_TIMEOUT(listener.events.size(), 1, 5000);
        QCOMPARE(listener.events.at(0).mode, QStringLiteral("dark"));
        QCOMPARE(listener.events.at(0).colors.value(QStringLiteral("primary")).toString(), QStringLiteral("#336699"));
        QCOMPARE(dbusMode(), QStringLiteral("dark"));
        QCOMPARE(dbusFocusStop(), 3);

        // Changing non-wire fields (followsSystem) sends no extra D-Bus signal.
        snap.followsSystem = true;
        publisher.publish(snap);
        QCOMPARE(dbusMode(), QStringLiteral("dark"));
        QCOMPARE(listener.events.size(), 1);

        // Withdraw clears the exposed state and notifies listeners.
        publisher.withdraw();
        QTRY_COMPARE_WITH_TIMEOUT(listener.events.size(), 2, 5000);
        QCOMPARE(listener.events.at(1).mode, QString());
        QVERIFY(listener.events.at(1).colors.isEmpty());
        QCOMPARE(dbusMode(), QString());
        QCOMPARE(dbusFocusStop(), -1);
        QVERIFY(dbusColors().isEmpty());
        QCOMPARE(dbusPaletteJson(), QStringLiteral("{}"));

        // Unregistering releases the bus name cleanly.
        dbusService.unregisterService();
        QVERIFY(!dbusService.isRegistered());
        QVERIFY(!m_clientConn->interface()->isServiceRegistered(TestServiceName));
    }
};

QTEST_MAIN(TestAppearanceFanout)
#include "test_appearance_fanout.moc"
