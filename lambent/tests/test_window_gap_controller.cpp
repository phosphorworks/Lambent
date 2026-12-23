// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "WindowGapController.h"

#include <PhosphorProtocol/ServiceConstants.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

using PhosphorShellApp::WindowGapController;
using PhosphorTheme::AppearanceStore;
namespace {
const QString ServiceName = QStringLiteral("org.phosphor_works.Test.WindowGap");
const QString Path = QStringLiteral("/org/phosphor_works/Placement");
const QString Gap = QStringLiteral("gap");
}
// The settings of the compositor: one value, clamped as the engine does.
class FakePlacementSettings : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.phosphor_works.Placement.Settings")
public:
    int gap = 8;
    int maximum = 200;
    int writes = 0;
    // A compositor that does not have the value.
    bool unknown = false;
    // The next reads that get no answer.
    int silentReads = 0;
    void change(int value)
    {
        gap = value;
        Q_EMIT settingsChanged();
    }
public Q_SLOTS:
    QDBusVariant getSetting(const QString& key)
    {
        if (silentReads > 0) {
            --silentReads;
            setDelayedReply(true);
            return QDBusVariant(QVariant());
        }
        if (unknown || key != QLatin1String("innerGap")) {
            sendErrorReply(QDBusError::InvalidArgs, QStringLiteral("unknown setting"));
            return QDBusVariant(QVariant());
        }
        return QDBusVariant(gap);
    }
    bool setSetting(const QString& key, const QDBusVariant& value)
    {
        if (key != QLatin1String("innerGap"))
            return false;
        ++writes;
        change(std::min(value.variant().toInt(), maximum));
        return true;
    }
Q_SIGNALS:
    void settingsChanged();
};
class TestWindowGapController : public QObject
{
    Q_OBJECT
    // The compositor has a connection of its own, as the real one has.
    QDBusConnection m_compositorBus =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("compositor"));

    bool publish(FakePlacementSettings* settings)
    {
        return m_compositorBus.registerObject(Path, settings,
                                              QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals)
            && m_compositorBus.registerService(ServiceName);
    }
    static int gapOf(const AppearanceStore& store)
    {
        return store.values().value(Gap).toInt();
    }
private Q_SLOTS:
    void initTestCase()
    {
        QCOMPARE(Path, QString(PhosphorProtocol::Service::ObjectPath));
        QVERIFY(m_compositorBus.isConnected());
    }
    void cleanupTestCase()
    {
        QDBusConnection::disconnectFromBus(m_compositorBus.name());
    }
    void cleanup()
    {
        m_compositorBus.unregisterObject(Path);
        m_compositorBus.unregisterService(ServiceName);
    }
    void theStartTakesTheValueOfTheCompositor()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store(path);
        {
            // The same value writes nothing on either side.
            WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
            QTRY_VERIFY(controller.available());
            QVERIFY(!QFileInfo::exists(path));
        }
        settings.gap = 12;
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_COMPARE(gapOf(store), 12);
        QCOMPARE(settings.writes, 0);
    }
    void aPreviewReachesTheCompositorAndARevertTakesItBack()
    {
        QTemporaryDir dir;
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(settings.gap, 24);
        store.revertPreview();
        QTRY_COMPARE(settings.gap, 8);
        QVERIFY(store.setValue(Gap, 30));
        QTRY_COMPARE(settings.gap, 30);
        store.endPreview();
        QTRY_COMPARE(settings.gap, 8);
        QCOMPARE(gapOf(store), 8);
        // An applied value stays.
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 16));
        QVERIFY(store.applyPreview());
        store.endPreview();
        QTRY_COMPARE(settings.gap, 16);
        QTest::qWait(100);
        QCOMPARE(settings.gap, 16);
        QCOMPARE(gapOf(store), 16);
    }
    void quickChangesEndAtTheLastValue()
    {
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store{QString()};
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        for (int gap = 10; gap <= 40; ++gap)
            QVERIFY(store.setValue(Gap, gap));
        QTRY_COMPARE(settings.gap, 40);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 40);
        QCOMPARE(settings.gap, 40);
    }
    void aValueOfAnotherProgramWaitsForTheEndOfAPreview()
    {
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store{QString()};
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        settings.change(18);
        QTRY_COMPARE(gapOf(store), 18);
        QVERIFY(store.beginPreview());
        settings.change(4);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 18);
        QVERIFY(!store.dirty());
        store.endPreview();
        QTRY_COMPARE(gapOf(store), 4);
        QCOMPARE(settings.writes, 0);
    }
    void theCompositorKeepsTheLimit()
    {
        FakePlacementSettings settings;
        settings.maximum = 20;
        QVERIFY(publish(&settings));
        AppearanceStore store{QString()};
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(store.setValue(Gap, 50));
        QTRY_COMPARE(gapOf(store), 20);
        QCOMPARE(settings.gap, 20);
    }
    // The compositor saves the draft, so a revert while its service is away
    // must reach it later.
    void aRevertReachesACompositorThatWasAway()
    {
        QTemporaryDir dir;
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(settings.gap, 24);
        m_compositorBus.unregisterService(ServiceName);
        QTRY_VERIFY(!controller.available());
        store.endPreview();
        QVERIFY(m_compositorBus.registerService(ServiceName));
        QTRY_COMPARE(settings.gap, 8);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 8);
        // After that the compositor has the word again.
        settings.change(14);
        QTRY_COMPARE(gapOf(store), 14);
    }
    void theEndOfTheShellTakesTheDraftBack()
    {
        QTemporaryDir dir;
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        controller.dropDraft();
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 16));
        QVERIFY(store.applyPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(settings.gap, 24);
        controller.dropDraft();
        QTRY_COMPARE(settings.gap, 16);
        QCOMPARE(settings.writes, 3);
    }
    // The gap of a file that is readable again is as old as the file.
    void aRecoveredFileDoesNotChangeTheCompositor()
    {
        QTemporaryDir dir;
        const QString saved = dir.filePath(QStringLiteral("saved.json"));
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        {
            AppearanceStore other(saved);
            QVERIFY(other.setValue(Gap, 16));
        }
        QFile broken(path);
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("{");
        broken.close();
        FakePlacementSettings settings;
        settings.gap = 12;
        QVERIFY(publish(&settings));
        AppearanceStore store(path);
        QVERIFY(store.unreadable());
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(QFile::remove(path) && QFile::copy(saved, path));
        QVERIFY(store.beginPreview());
        QTest::qWait(100);
        QCOMPARE(settings.writes, 0);
        QCOMPARE(gapOf(store), 12);
        QVERIFY(store.setValue(Gap, 20));
        QTRY_COMPARE(settings.gap, 20);
    }
    // A file that is gone gives no values, so the first change is the user's.
    void aChangeAfterTheBrokenFileIsGoneReachesTheCompositor()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        QFile broken(path);
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("{");
        broken.close();
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store(path);
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(QFile::remove(path));
        QVERIFY(store.setValue(Gap, 20));
        QTRY_COMPARE(settings.gap, 20);
        QCOMPARE(gapOf(store), 20);
    }
    // The recovery itself then changes no value of the store.
    void theCompositorHasTheWordAfterTheBrokenFileIsGone()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        QFile broken(path);
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("{");
        broken.close();
        FakePlacementSettings settings;
        settings.gap = 12;
        QVERIFY(publish(&settings));
        AppearanceStore store(path);
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(QFile::remove(path));
        QVERIFY(store.setValue(QStringLiteral("motion"), false));
        QTRY_COMPARE(gapOf(store), 12);
        QCOMPARE(settings.writes, 0);
    }
    // An applied gap is no draft: a compositor that comes back with another
    // value has the word.
    void anAppliedGapIsNotSentAgain()
    {
        QTemporaryDir dir;
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 16));
        QTRY_COMPARE(settings.gap, 16);
        QVERIFY(store.applyPreview());
        QTest::qWait(100);
        store.endPreview();
        QTest::qWait(100);
        m_compositorBus.unregisterService(ServiceName);
        QTRY_VERIFY(!controller.available());
        settings.gap = 12;
        QVERIFY(m_compositorBus.registerService(ServiceName));
        QTRY_COMPARE(gapOf(store), 12);
        QCOMPARE(settings.writes, 1);
    }
    // The shell ends after the service came back and before its answer.
    void theEndOfTheShellSendsAPendingRevert()
    {
        QTemporaryDir dir;
        FakePlacementSettings settings;
        QVERIFY(publish(&settings));
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY(controller.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(settings.gap, 24);
        m_compositorBus.unregisterService(ServiceName);
        QTRY_VERIFY(!controller.available());
        store.endPreview();
        // No read gets an answer: one from before the restart can still come, and it must not use up the silence.
        const int silence = 100;
        settings.silentReads = silence;
        QVERIFY(m_compositorBus.registerService(ServiceName));
        QTRY_VERIFY(settings.silentReads < silence);
        QCOMPARE(settings.gap, 24);
        controller.dropDraft();
        QTRY_COMPARE(settings.gap, 8);
    }
    void aCompositorThatDoesNotAnswerIsAskedAgain()
    {
        FakePlacementSettings settings;
        settings.gap = 12;
        settings.silentReads = 1;
        QVERIFY(publish(&settings));
        AppearanceStore store{QString()};
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTRY_VERIFY_WITH_TIMEOUT(controller.available(), 15000);
        QCOMPARE(gapOf(store), 12);
    }
    void withoutTheValueThereIsNoControl()
    {
        FakePlacementSettings settings;
        AppearanceStore store{QString()};
        WindowGapController controller(&store, QDBusConnection::sessionBus(), ServiceName);
        QTest::qWait(100);
        QVERIFY(!controller.available());
        QVERIFY(store.setValue(Gap, 20));
        // A compositor that comes later has the word.
        settings.gap = 6;
        QVERIFY(publish(&settings));
        QTRY_VERIFY(controller.available());
        QTRY_COMPARE(gapOf(store), 6);
        QCOMPARE(settings.writes, 0);
        m_compositorBus.unregisterService(ServiceName);
        QTRY_VERIFY(!controller.available());
        settings.unknown = true;
        QVERIFY(m_compositorBus.registerService(ServiceName));
        QTest::qWait(100);
        QVERIFY(!controller.available());
        QCOMPARE(gapOf(store), 6);
    }
};
QTEST_GUILESS_MAIN(TestWindowGapController)
#include "test_window_gap_controller.moc"
