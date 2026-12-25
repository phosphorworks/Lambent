// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ColorModeController.h"
#include <PhosphorTheme/AppearanceStore.h>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using PhosphorShellApp::ColorModeController;
using PhosphorTheme::AppearanceStore;
namespace {
const QString Service = QStringLiteral("org.phosphor_works.Test.ColorMode");
const QString Path = QStringLiteral("/org/freedesktop/portal/desktop");
}
class FakeColorPortal : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Settings")
public:
    uint scheme = 1;
    bool failRead = false;
    // No settings backend has the key: the frontend answers NotFound.
    bool notFound = false;
    // The frontend answers with a value that is not a uint.
    bool invalid = false;
    // The answer comes this late, so that a test can act while a read waits.
    int delayMs = 0;
    // Simulates a legacy v1 portal that rejects ReadOne with UnknownMethod.
    bool rejectReadOne = false;
    int reads = 0;
    int readOneCalls = 0;
    int readCalls = 0;
    void change(uint value)
    {
        scheme = value;
        Q_EMIT SettingChanged(QStringLiteral("org.freedesktop.appearance"), QStringLiteral("color-scheme"),
                              QDBusVariant(value));
    }
public Q_SLOTS:
    QDBusVariant ReadOne(const QString&, const QString&)
    {
        ++readOneCalls;
        if (rejectReadOne) {
            sendErrorReply(QDBusError::UnknownMethod, QStringLiteral("No such method ReadOne"));
            return {};
        }
        ++reads;
        answerRead(/*doubleWrap=*/false);
        return {};
    }
    QDBusVariant Read(const QString&, const QString&)
    {
        ++readCalls;
        ++reads;
        answerRead(/*doubleWrap=*/true);
        return {};
    }

private:
    void answerRead(bool doubleWrap)
    {
        setDelayedReply(true);
        const QDBusMessage request = message();
        QDBusConnection bus = connection();
        auto answer = [this, request, bus, doubleWrap]() mutable {
            if (failRead) {
                bus.send(request.createErrorReply(QDBusError::Failed, QStringLiteral("Unavailable")));
            } else if (notFound) {
                bus.send(request.createErrorReply(QStringLiteral("org.freedesktop.portal.Error.NotFound"),
                                                  QStringLiteral("Requested setting not found")));
            } else if (invalid) {
                const QVariant inner = QVariant::fromValue(QDBusVariant(QStringLiteral("dark")));
                bus.send(request.createReply(doubleWrap ? QVariant::fromValue(QDBusVariant(inner)) : inner));
            } else {
                const QVariant inner = QVariant::fromValue(QDBusVariant(scheme));
                bus.send(request.createReply(doubleWrap ? QVariant::fromValue(QDBusVariant(inner)) : inner));
            }
        };
        if (delayMs > 0)
            QTimer::singleShot(delayMs, this, answer);
        else
            answer();
    }
Q_SIGNALS:
    void SettingChanged(const QString& group, const QString& key, const QDBusVariant& value);
};
class TestColorModeController : public QObject
{
    Q_OBJECT
    FakeColorPortal portal;
    // The controller reads through `bus`. The fake portal has a connection of
    // its own, as the real frontend has: a call to an object of the same
    // connection runs at once, and a delayed reply never comes back.
    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusConnection portalBus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("portal"));
private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(portalBus.isConnected());
    }
    void cleanupTestCase()
    {
        QDBusConnection::disconnectFromBus(portalBus.name());
    }
    void init()
    {
        portal.scheme = 1;
        portal.failRead = false;
        portal.notFound = false;
        portal.invalid = false;
        portal.delayMs = 0;
        portal.rejectReadOne = false;
        portal.reads = 0;
        portal.readOneCalls = 0;
        portal.readCalls = 0;
        QVERIFY(portalBus.registerService(Service));
        QVERIFY(portalBus.registerObject(Path, &portal,
                                         QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
    }
    void cleanup()
    {
        portalBus.unregisterObject(Path);
        portalBus.unregisterService(Service);
    }
    void manualModePreservesStyleAndMaterial()
    {
        QTemporaryDir dir;
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        QVERIFY(store.applyPreset(QStringLiteral("ember")));
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        const auto palette = store.values().value(QStringLiteral("palette"));
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QCOMPARE(controller.mode(), QStringLiteral("light"));
        QCOMPARE(store.values().value(QStringLiteral("palette")), palette);
        QVERIFY(controller.setMode(QStringLiteral("dark")));
        QCOMPARE(store.values().value(QStringLiteral("material")).toString(), QStringLiteral("solid"));
        QVERIFY(controller.setMode(QStringLiteral("system")));
        portal.change(2);
        QTRY_VERIFY(!controller.effectiveDark());
        QVERIFY(controller.systemKnown());
        QVERIFY(store.setValue(QStringLiteral("colorMode"), QStringLiteral("dark")));
        QCOMPARE(controller.mode(), QStringLiteral("dark"));
        // A mode of its own: a value that comes now can be the shell's own,
        // so the mode of the system is not known.
        QVERIFY(!controller.systemKnown());
        portal.change(1);
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_VERIFY(controller.systemKnown());
        QVERIFY(controller.systemDark());
        QVERIFY(controller.effectiveDark());
        QCOMPARE(store.values().value(QStringLiteral("material")).toString(), QStringLiteral("solid"));
        portal.change(2);
        QTRY_VERIFY(!controller.systemDark());
        QVERIFY(!controller.effectiveDark());
        QVERIFY(controller.setMode(QStringLiteral("dark")));
        QCOMPARE(controller.mode(), QStringLiteral("dark"));
        QCOMPARE(store.values().value(QStringLiteral("material")).toString(), QStringLiteral("solid"));
        QVERIFY(!controller.setMode(QStringLiteral("invalid")));
    }
    void followSystemPersistsAndRecoversAfterPortalRestart()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        QTRY_VERIFY(controller.systemKnown());
        QVERIFY(portalBus.unregisterService(Service));
        QTRY_VERIFY(!controller.systemAvailable());
        QVERIFY(controller.effectiveDark());
        QVERIFY(!controller.error().isEmpty());
        portal.scheme = 2;
        QVERIFY(portalBus.registerService(Service));
        QTRY_VERIFY(controller.systemAvailable());
        QTRY_VERIFY(!controller.effectiveDark());
        QVERIFY(controller.error().isEmpty());
        portal.change(77); // Portal specifies unknown preference values as no preference.
        QTRY_VERIFY(!controller.systemDark());
    }
    void appearancePreviewDefersSystemChangesAndRestoresMode()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_VERIFY(controller.systemKnown());
        QVERIFY(store.beginPreview());
        portal.change(2);
        QTRY_VERIFY(!controller.systemDark());
        QVERIFY(controller.effectiveDark());
        QVERIFY(!store.dirty());
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QVERIFY(store.dirty());
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        store.endPreview();
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        // The end of the preview brings "follow system" back: the controller
        // reads the mode of the system again, and the shell takes it.
        QTRY_VERIFY(!controller.effectiveDark());
        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("dark")));
        QVERIFY(store.applyPreview());
        store.endPreview();
        QCOMPARE(controller.mode(), QStringLiteral("dark"));
        QVERIFY(controller.effectiveDark());
        QVERIFY(!AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
    }
    void unavailablePreferenceAllowsManualChoiceAndRetry()
    {
        portal.failRead = true;
        QTemporaryDir dir;
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(!controller.error().isEmpty());
        QVERIFY(!controller.systemAvailable());
        QVERIFY(!controller.setMode(QStringLiteral("system")));
        QVERIFY(controller.setMode(QStringLiteral("light")));
        portal.failRead = false;
        controller.refresh();
        QTRY_VERIFY(controller.systemAvailable());
        QCOMPARE(controller.mode(), QStringLiteral("light"));
        QVERIFY(controller.setMode(QStringLiteral("system")));
        // The value came while the shell had a mode of its own, so it can be
        // the shell's own color-scheme. The choice keeps the look until the
        // read that it starts has the answer of the system.
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QTRY_VERIFY(controller.effectiveDark());
    }
    // The frontend answers, and no settings backend has the key: a choice of
    // "follow system" can be tried, goes back to the mode before it, and the
    // reason stays until a read while the shell follows finds a value.
    void noSystemBackendKeepsTheModeAndTheReason()
    {
        portal.notFound = true;
        QTemporaryDir dir;
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        QVERIFY(store.setColorMode(QStringLiteral("light"), false));
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        // A read while the shell has a mode of its own is no question for the
        // mode of the system: no reason shows.
        QVERIFY(controller.error().isEmpty());
        QVERIFY(!controller.systemKnown());

        QVERIFY(controller.setMode(QStringLiteral("system")));
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(!controller.effectiveDark()); // the look is kept while it waits
        // A second "system" while the choice waits writes nothing.
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QCOMPARE(store.values().value(QStringLiteral("colorMode")).toString(), QStringLiteral("light"));
        QTRY_COMPARE(controller.mode(), QStringLiteral("light"));
        QVERIFY(!store.values().value(QStringLiteral("followSystemColorScheme")).toBool());
        const QString reason = controller.error();
        QVERIFY(!reason.isEmpty());
        QVERIFY(controller.systemAvailable());

        // A backend comes: the next choice finds its value.
        portal.notFound = false;
        portal.scheme = 1;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_VERIFY(controller.systemKnown());
        QVERIFY(controller.error().isEmpty());
        QVERIFY(controller.effectiveDark());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
    }

    // The frontend fails for a moment while a choice of "follow system"
    // waits: the choice stays saved with the look from before it, and the
    // next read finishes it. Nothing is reverted.
    void aFailedReadDuringAChoiceKeepsTheChoice()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("light"), false));
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        portal.failRead = true;
        const int reads = portal.reads;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_COMPARE(portal.reads, reads + 1);
        QTRY_VERIFY(!controller.systemAvailable());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(!controller.effectiveDark());
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());

        portal.failRead = false;
        portal.scheme = 1;
        controller.refresh();
        QTRY_VERIFY(controller.systemKnown());
        QTRY_VERIFY(controller.effectiveDark());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
    }

    // "Follow system" is saved and no backend has the key: a second "system"
    // writes no mode, and the saved choice stays.
    void aSavedFollowWithNoBackendWritesNoMode()
    {
        QTemporaryDir dir;
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        QVERIFY(store.setColorMode(QStringLiteral("system"), true));
        portal.notFound = true;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(!controller.error().isEmpty());
        QVERIFY(controller.systemAvailable());
        QVERIFY(!controller.systemKnown());
        const QVariantMap before = store.values();
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QCOMPARE(store.values(), before);
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(controller.effectiveDark());
    }

    // A saved "follow system" that a Revert brings back is no choice of the
    // user: with no backend it stays saved, and the draft is not saved.
    void aRevertToASavedFollowWithNoBackendKeepsIt()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("system"), true));
        portal.notFound = true;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(!controller.error().isEmpty());

        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QVERIFY(store.dirty());
        // Revert, and Discard.
        const int reads = portal.reads;
        store.revertPreview();
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        store.endPreview();
        // The read that the change started gets NotFound.
        QTRY_COMPARE(portal.reads, reads + 1);
        QTest::qWait(100);
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(controller.effectiveDark());
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        QVERIFY(!controller.error().isEmpty());
    }

    // A Revert while a choice of "follow system" waits: the draft is the
    // saved follow again. The answer saves nothing, also when it is NotFound.
    void aRevertWhileAChoiceWaitsSavesNothing()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("system"), true));
        portal.notFound = true;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(!controller.error().isEmpty());

        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QVERIFY(store.setValue(QStringLiteral("density"), QStringLiteral("compact")));
        portal.delayMs = 200;
        const int reads = portal.reads;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QVERIFY(store.dirty());
        store.revertPreview();
        QVERIFY(!store.dirty());
        QTRY_COMPARE(portal.reads, reads + 1);
        QTest::qWait(400);
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(!store.dirty());
        const QVariantMap saved = AppearanceStore(path).values();
        QVERIFY(saved.value(QStringLiteral("followSystemColorScheme")).toBool());
        QCOMPARE(saved.value(QStringLiteral("density")).toString(), QStringLiteral("comfortable"));
        store.endPreview();
    }

    // The same with a Discard: the end of the preview restores the saved follow.
    void aDiscardWhileAChoiceWaitsSavesNothing()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("system"), true));
        portal.notFound = true;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(!controller.error().isEmpty());

        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QVERIFY(store.setValue(QStringLiteral("density"), QStringLiteral("compact")));
        portal.delayMs = 200;
        const int reads = portal.reads;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        store.endPreview();
        QTRY_COMPARE(portal.reads, reads + 1);
        QTest::qWait(400);
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
    }

    // The frontend fails during a choice, and then answers that no backend has
    // the key: the choice ends as it would have, and the mode before it comes
    // back.
    void anUnknownAnswerThenNotFoundEndsTheChoice()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("light"), false));
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        portal.failRead = true;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_VERIFY(!controller.systemAvailable());
        QCOMPARE(controller.mode(), QStringLiteral("system"));

        portal.failRead = false;
        portal.notFound = true;
        controller.refresh();
        QTRY_COMPARE(controller.mode(), QStringLiteral("light"));
        QVERIFY(!AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        QVERIFY(!controller.error().isEmpty());
    }

    // The frontend goes away while a choice waits, and comes back with a value:
    // the choice ends with the mode of the system.
    void theFrontendGoesAwayWhileAChoiceWaits()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("light"), false));
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        portal.delayMs = 300;
        portal.scheme = 1;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QVERIFY(portalBus.unregisterService(Service));
        QTRY_VERIFY(!controller.systemAvailable());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(!controller.effectiveDark()); // the look from before the choice
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());

        portal.delayMs = 0;
        QVERIFY(portalBus.registerService(Service));
        QTRY_VERIFY(controller.systemKnown());
        QVERIFY(controller.effectiveDark());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
    }

    // An answer that is not a uint ends a choice as NotFound does, and keeps
    // a saved follow that a preview brought back.
    void anInvalidAnswerEndsAChoiceAndKeepsARestoredFollow()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("light"), false));
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        portal.invalid = true;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_COMPARE(controller.mode(), QStringLiteral("light"));
        QVERIFY(!AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        // The answer makes the system preference unavailable, with its
        // reason, until the user checks it again (refresh).
        QVERIFY(!controller.systemAvailable());
        QVERIFY(!controller.error().isEmpty());
        QVERIFY(!controller.setMode(QStringLiteral("system")));

        // A saved follow that the end of a preview brings back stays.
        portal.invalid = false;
        controller.refresh();
        QTRY_VERIFY(controller.systemAvailable());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_VERIFY(controller.systemKnown());
        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("dark")));
        portal.invalid = true;
        const int reads = portal.reads;
        store.endPreview();
        QTRY_COMPARE(portal.reads, reads + 1);
        QTest::qWait(100);
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
    }

    // The system mode was known while the shell follows, and then no backend
    // has the key: the mode is no longer known, and the follow stays.
    void aKnownModeThatGoesIsNoLongerKnown()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_VERIFY(controller.systemKnown());
        portal.notFound = true;
        controller.refresh();
        QTRY_VERIFY(!controller.systemKnown());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
    }

    // NotFound for a choice in a preview: without Apply the draft goes back,
    // and nothing is saved. With Apply before the answer, the mode before the
    // choice is saved.
    void notFoundForAChoiceInAPreview()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        AppearanceStore store(path);
        QVERIFY(store.setColorMode(QStringLiteral("light"), false));
        portal.notFound = true;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());

        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_COMPARE(controller.mode(), QStringLiteral("light"));
        QVERIFY(store.editing());
        QVERIFY(!AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        store.endPreview();

        QVERIFY(store.beginPreview());
        portal.delayMs = 200;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QVERIFY(store.applyPreview());
        QVERIFY(AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        QTRY_COMPARE(controller.mode(), QStringLiteral("light"));
        QVERIFY(!AppearanceStore(path).values().value(QStringLiteral("followSystemColorScheme")).toBool());
        QVERIFY(!store.dirty());
        store.endPreview();
    }

    // The answer to an applied choice saves the mode of the system. The user
    // did not apply that, so the notice about the copy of a file with values
    // that were not valid stays.
    void theAnswerToAChoiceKeepsTheNoticeOfTheCopy()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("appearance.json"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(R"({"version":1,"settings":{"colorMode":"dark","edge":"botom"}})");
        }
        AppearanceStore store(path);
        QVERIFY(!store.notice().isEmpty());
        portal.scheme = 2;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        QVERIFY(store.beginPreview());
        portal.delayMs = 200;
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QVERIFY(store.applyPreview());
        const QString notice = store.notice();
        QVERIFY2(notice.contains(QStringLiteral(".bak")), qPrintable(notice));
        QTRY_VERIFY(!controller.effectiveDark());
        QVERIFY(!store.dirty());
        QCOMPARE(AppearanceStore(path).values().value(QStringLiteral("colorMode")).toString(), QStringLiteral("light"));
        QCOMPARE(store.notice(), notice);
        store.endPreview();
    }

    // A value that a signal brings while the shell follows clears the reason.
    void aSignalWhileFollowingClearsTheReason()
    {
        QTemporaryDir dir;
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        QVERIFY(store.setColorMode(QStringLiteral("system"), true));
        portal.notFound = true;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(!controller.error().isEmpty());
        portal.notFound = false;
        portal.change(2);
        QTRY_VERIFY(controller.error().isEmpty());
        QVERIFY(controller.systemKnown());
        QVERIFY(!controller.effectiveDark());
    }

    // A mode of its own clears the reason of the last "follow system".
    void anOwnModeClearsTheReason()
    {
        QTemporaryDir dir;
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        QVERIFY(store.setColorMode(QStringLiteral("light"), false));
        portal.notFound = true;
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemAvailable());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_COMPARE(controller.mode(), QStringLiteral("light"));
        QVERIFY(!controller.error().isEmpty());
        QVERIFY(controller.setMode(QStringLiteral("dark")));
        QVERIFY(controller.error().isEmpty());
    }

    void usesReadOneByDefaultAndFallsBackToReadOnV1Portal()
    {
        QTemporaryDir dir;
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        QVERIFY(store.setColorMode(QStringLiteral("system"), true));
        portal.scheme = 2;

        // v2 portal: calls ReadOne (single-wrapped) and never deprecated Read.
        ColorModeController controller(&store, bus, Service);
        QTRY_VERIFY(controller.systemKnown());
        QVERIFY(!controller.effectiveDark());
        QVERIFY(portal.readOneCalls >= 1);
        QCOMPARE(portal.readCalls, 0);

        // Legacy v1 portal (ReadOne -> UnknownMethod): falls back to Read (double-wrapped).
        portal.rejectReadOne = true;
        portal.scheme = 1;
        portal.readOneCalls = 0;
        portal.readCalls = 0;
        controller.refresh();
        QTRY_VERIFY(controller.effectiveDark());
        QCOMPARE(portal.readOneCalls, 1);
        QCOMPARE(portal.readCalls, 1);
    }
};
QTEST_GUILESS_MAIN(TestColorModeController)
#include "test_color_mode_controller.moc"
