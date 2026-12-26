// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "FakePlacementSettings.h"
#include "PlacementSettings.h"
#include "WindowGapController.h"

#include <PhosphorTheme/AppearanceStore.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using PhosphorShellApp::PlacementSettings;
using PhosphorShellApp::WindowGapController;
using PhosphorTheme::AppearanceStore;
namespace {
const QString Gap = QStringLiteral("gap");
const QString InnerGap = QStringLiteral("innerGap");

int gapOf(const AppearanceStore& store)
{
    return store.values().value(Gap).toInt();
}
// The part of the shell that the test runs. Its end closes the connection.
struct Shell
{
    PlacementSettings settings;
    WindowGapController controller;
    Shell(AppearanceStore& store, const FakePlacementSettings& host)
        : settings(host.socketPath())
        , controller(&store, &settings)
    {
        settings.start();
    }
    [[nodiscard]] bool available() const
    {
        return controller.available();
    }
};
void breakFile(const QString& path)
{
    QFile broken(path);
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("{");
}
}
class TestWindowGapController : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void theStartTakesTheValueOfTheCompositor()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(path);
        {
            // The same value writes nothing on either side.
            Shell shell(store, host);
            QTRY_VERIFY(shell.available());
            QVERIFY(!QFileInfo::exists(path));
        }
        host.saved.insert(InnerGap, 12);
        Shell shell(store, host);
        QTRY_COMPARE(gapOf(store), 12);
        QCOMPARE(host.writes, 0);
    }
    void aPreviewShowsAndOnlyAnAppliedValueIsSaved()
    {
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        store.revertPreview();
        QTRY_COMPARE(host.shownGap(), 8);
        QVERIFY(store.setValue(Gap, 30));
        QTRY_COMPARE(host.shownGap(), 30);
        store.endPreview();
        QTRY_COMPARE(host.shownGap(), 8);
        QCOMPARE(gapOf(store), 8);
        QCOMPARE(host.writes, 0);
        // An applied value stays, also when the user goes on from it and drops that.
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 16));
        QVERIFY(store.applyPreview());
        QTRY_COMPARE(host.savedGap(), 16);
        QVERIFY(store.setValue(Gap, 40));
        QTRY_COMPARE(host.shownGap(), 40);
        store.endPreview();
        QTRY_COMPARE(host.shownGap(), 16);
        QTest::qWait(100);
        QCOMPARE(host.savedGap(), 16);
        QCOMPARE(gapOf(store), 16);
        QCOMPARE(host.writes, 1);
        QVERIFY(!host.draft);
    }
    void quickChangesEndAtTheLastValue()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        for (int gap = 10; gap <= 40; ++gap)
            QVERIFY(store.setValue(Gap, gap));
        QTRY_COMPARE(host.savedGap(), 40);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 40);
        QCOMPARE(host.savedGap(), 40);
    }
    void aValueOfAnotherProgramWaitsForTheEndOfAPreview()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        host.change(InnerGap, 18);
        QTRY_COMPARE(gapOf(store), 18);
        QVERIFY(store.beginPreview());
        host.change(InnerGap, 4);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 18);
        QVERIFY(!store.dirty());
        store.endPreview();
        QTRY_COMPARE(gapOf(store), 4);
        QCOMPARE(host.writes, 0);

        // The host ends an open draft then, and the draft comes back until the user drops it.
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.change(InnerGap, 10);
        QCOMPARE(host.shownGap(), 10);
        QTRY_COMPARE(host.shownGap(), 24);
        QCOMPARE(gapOf(store), 24);
        store.endPreview();
        QTRY_COMPARE(gapOf(store), 10);
        QCOMPARE(host.shownGap(), 10);
        QCOMPARE(host.writes, 0);
    }
    void aLockedSessionLosesNoChange_data()
    {
        QTest::addColumn<bool>("apply");
        QTest::addColumn<bool>("startsLocked");
        for (const bool startsLocked : {false, true}) {
            const char* const when = startsLocked ? "locked at the start" : "locked later";
            QTest::addRow("apply, %s", when) << true << startsLocked;
            QTest::addRow("discard, %s", when) << false << startsLocked;
        }
    }
    void aLockedSessionLosesNoChange()
    {
        QFETCH(bool, apply);
        QFETCH(bool, startsLocked);
        QTemporaryDir dir;
        FakePlacementSettings host;
        if (startsLocked)
            host.lock();
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        if (!startsLocked) {
            QTRY_COMPARE(host.shownGap(), 24);
            host.lock();
        }
        QTest::qWait(100);
        if (apply)
            QVERIFY(store.applyPreview());
        store.endPreview();
        QTest::qWait(100);
        const int expected = apply ? 24 : 8;
        QCOMPARE(gapOf(store), expected);
        QCOMPARE(host.savedGap(), 8);
        host.unlock();
        QTRY_COMPARE(host.savedGap(), expected);
        QTRY_COMPARE(host.shownGap(), expected);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), expected);
        // The compositor has the word again.
        host.change(InnerGap, 14);
        QTRY_COMPARE(gapOf(store), 14);
    }
    void aDraftShowsAfterTheUnlock_data()
    {
        QTest::addColumn<bool>("startsLocked");
        QTest::newRow("locked at the start") << true;
        QTest::newRow("locked later") << false;
    }
    void aDraftShowsAfterTheUnlock()
    {
        QFETCH(bool, startsLocked);
        FakePlacementSettings host;
        if (startsLocked)
            host.lock();
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        if (!startsLocked)
            host.lock();
        QTest::qWait(100);
        QVERIFY(store.setValue(Gap, 24));
        QTest::qWait(100);
        QCOMPARE(host.shownGap(), 8);
        host.unlock();
        QTRY_COMPARE(host.shownGap(), 24);
        QCOMPARE(gapOf(store), 24);
        store.endPreview();
        QTRY_COMPARE(host.shownGap(), 8);
    }
    void aRefusedValueGoesBack_data()
    {
        QTest::addColumn<int>("maximum");
        QTest::addColumn<bool>("readOnly");
        QTest::newRow("out of the range") << 20 << false;
        QTest::newRow("file not written") << 200 << true;
    }
    void aRefusedValueGoesBack()
    {
        QFETCH(int, maximum);
        QFETCH(bool, readOnly);
        FakePlacementSettings host;
        host.maximumGap = maximum;
        host.isReadOnly = readOnly;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("did not take the gap")));
        QVERIFY(store.setValue(Gap, 50));
        QTRY_COMPARE(gapOf(store), 8);
        QCOMPARE(host.savedGap(), 8);
    }
    void aDraftShowsAgainAfterARestartOfTheCompositor()
    {
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        QCOMPARE(host.shownGap(), 8);
        QVERIFY(host.publish());
        QTRY_COMPARE(host.shownGap(), 24);
        // A revert while the compositor is away has nothing to send.
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        store.endPreview();
        QVERIFY(host.publish());
        QTRY_VERIFY(shell.available());
        QTest::qWait(100);
        QCOMPARE(host.shownGap(), 8);
        QCOMPARE(gapOf(store), 8);
        QCOMPARE(host.writes, 0);
        // After that the compositor has the word again.
        host.change(InnerGap, 14);
        QTRY_COMPARE(gapOf(store), 14);
    }
    void anAppliedDraftReachesACompositorThatWasAway()
    {
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        QVERIFY(store.applyPreview());
        store.endPreview();
        QVERIFY(host.publish());
        QTRY_COMPARE(host.savedGap(), 24);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 24);
        QCOMPARE(host.writes, 1);
    }
    // The compositor ends with the call in its hands.
    void aLostChangeIsSentAgain()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        host.silentWrites = 1;
        host.silentReads = 1;
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.silentWrites, 0);
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        QCOMPARE(host.savedGap(), 8);
        host.silentReads = 0;
        QVERIFY(host.publish());
        QTRY_COMPARE(host.savedGap(), 24);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 24);
    }
    // The compositor hangs for one time limit of the calls, and then does each new call.
    void aChangeWithoutAnAnswerIsSentAgain()
    {
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        constexpr int Many = 1000;
        host.silentWrites = host.silentEnds = host.silentReads = Many;
        QVERIFY(store.applyPreview());
        store.endPreview();
        QTRY_VERIFY(host.silentEnds < Many);
        QTest::qWait(500);
        const int first = host.calls;
        // Two more rounds of 5 seconds have at most one call of each kind.
        QTest::qWait(10500);
        QVERIFY2(host.calls - first <= 9, qPrintable(QString::number(host.calls - first)));
        QCOMPARE(host.savedGap(), 8);
        host.silentWrites = host.silentEnds = host.silentReads = 0;
        QTRY_COMPARE_WITH_TIMEOUT(host.savedGap(), 24, 15000);
        QTRY_VERIFY(!host.draft);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 24);
        host.change(InnerGap, 14);
        QTRY_COMPARE_WITH_TIMEOUT(gapOf(store), 14, 15000);
    }
    void anAppliedGapWaitsForTheTarget()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        host.removeTarget();
        QVERIFY(store.setValue(Gap, 24));
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 24);
        QVERIFY(host.restoreTarget());
        QTRY_COMPARE_WITH_TIMEOUT(host.savedGap(), 24, 15000);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 24);
    }
    void aDraftWaitsForThePreviewOfAnotherProgram_data()
    {
        QTest::addColumn<bool>("tells");
        QTest::newRow("the end changes a value") << true;
        QTest::newRow("the end changes no value") << false;
    }
    void aDraftWaitsForThePreviewOfAnotherProgram()
    {
        QFETCH(bool, tells);
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        host.isBusy = true;
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTest::qWait(100);
        QCOMPARE(host.shownGap(), 8);
        host.isBusy = false;
        if (tells)
            host.tell({QStringLiteral("zoneBorderColor")});
        // The event sends the draft before the timer does.
        QTRY_COMPARE_WITH_TIMEOUT(host.shownGap(), 24, tells ? 500 : 5000);
        store.endPreview();
        QTRY_COMPARE(host.shownGap(), 8);
    }
    void aDraftWithoutAnAnswerGoesOutAgain()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        host.silentPreviews = 1;
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.silentPreviews, 0);
        QCOMPARE(host.shownGap(), 8);
        // No event tells that the host can take it now, so the time limit of the call sends it again.
        QTRY_COMPARE_WITH_TIMEOUT(host.shownGap(), 24, 15000);
        store.endPreview();
        QTRY_COMPARE(host.shownGap(), 8);
    }
    // Each step of the slider before the hang is a call of its own, and only the last one repeats.
    void aHangDuringADraftDoesNotAddCalls()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        constexpr int Many = 1000;
        host.silentPreviews = host.silentReads = Many;
        QVERIFY(store.beginPreview());
        for (int gap = 20; gap <= 24; ++gap)
            QVERIFY(store.setValue(Gap, gap));
        QTRY_COMPARE(host.silentPreviews, Many - 5);
        const int steps = host.calls;
        // Two time limits: each sends the draft and a read again.
        QTest::qWait(12000);
        QVERIFY2(host.calls > steps, qPrintable(QString::number(host.calls)));
        QVERIFY2(host.calls <= steps + 6, qPrintable(QString::number(host.calls - steps)));
        host.silentPreviews = host.silentReads = 0;
        QTRY_COMPARE_WITH_TIMEOUT(host.shownGap(), 24, 15000);
        store.endPreview();
        QTRY_COMPARE(host.shownGap(), 8);
    }
    void aDiscardDuringThePreviewOfAnotherProgramLeavesNoDraft()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        host.isBusy = true;
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTest::qWait(100);
        store.endPreview();
        QTest::qWait(100);
        host.isBusy = false;
        host.change(InnerGap, 14);
        QTRY_COMPARE(gapOf(store), 14);
        // Longer than the time after which a refused draft goes out again.
        QTest::qWait(1500);
        QCOMPARE(host.shownGap(), 14);
        QCOMPARE(gapOf(store), 14);
    }
    void aRefusedApplyShowsTheOldValueWhileAppearanceIsOpen()
    {
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.isReadOnly = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("did not take the gap")));
        QVERIFY(store.applyPreview());
        QTRY_COMPARE(gapOf(store), 8);
        QVERIFY(store.editing());
        QVERIFY(!store.dirty());
        QCOMPARE(host.shownGap(), 8);
        store.revertPreview();
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 8);
        // It is no draft of the user, so the value of another program stays.
        host.change(InnerGap, 14);
        QTest::qWait(100);
        QCOMPARE(host.shownGap(), 14);
        // The user can choose the same value again.
        host.isReadOnly = false;
        QVERIFY(store.setValue(Gap, 24));
        QVERIFY(store.dirty());
        QTRY_COMPARE(host.shownGap(), 24);
        QVERIFY(store.applyPreview());
        QTRY_COMPARE(host.savedGap(), 24);
        store.endPreview();
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 24);
    }
    void aRefusedApplyWaitsForAFileThatCanBeWritten_data()
    {
        QTest::addColumn<QString>("blocked");
        QTest::newRow("the file of the preview") << QStringLiteral("appearance.json.preview");
        QTest::newRow("the file of the settings") << QStringLiteral("appearance.json");
    }
    void aRefusedApplyWaitsForAFileThatCanBeWritten()
    {
        QFETCH(QString, blocked);
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.isReadOnly = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("did not take the gap")));
        QVERIFY(store.applyPreview());
        // A folder in the place of the file stops each write, also one of root.
        QVERIFY(QFile::remove(dir.filePath(blocked)) && QDir(dir.path()).mkdir(blocked));
        QTRY_COMPARE(host.shownGap(), 8);
        QTest::qWait(200);
        QVERIFY(!store.dirty());
        QCOMPARE(gapOf(store), 24);
        QVERIFY(QDir(dir.path()).rmdir(blocked));
        // The next change in Appearance tries again.
        QVERIFY(store.setValue(QStringLiteral("notificationPreviews"), false));
        store.revertPreview();
        QTRY_COMPARE(gapOf(store), 8);
        QVERIFY(!store.dirty());
        store.endPreview();
        QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("appearance.json.preview"))));
    }
    void aDiscardAfterARefusedApplyLeavesNoPreviewFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(path);
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.isReadOnly = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("did not take the gap")));
        QVERIFY(store.applyPreview());
        QVERIFY(store.setValue(QStringLiteral("notificationPreviews"), false));
        QTRY_COMPARE(host.shownGap(), 8);
        QTest::qWait(200);
        QCOMPARE(gapOf(store), 24);
        store.endPreview();
        QTRY_COMPARE(gapOf(store), 8);
        QVERIFY(!QFileInfo::exists(path + QStringLiteral(".preview")));
    }
    // The user did not apply the value that is in effect, so the notice about the copy of a file with values that were
    // not valid stays.
    void aRefusedApplyKeepsTheNoticeOfTheCopy()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(R"({"version":1,"settings":{"gap":8,"edge":"botom"}})");
        }
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(path);
        QVERIFY(!store.notice().isEmpty());
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.isReadOnly = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("did not take the gap")));
        QVERIFY(store.applyPreview());
        const QString notice = store.notice();
        QVERIFY2(notice.contains(QStringLiteral(".bak")), qPrintable(notice));
        QTRY_COMPARE(gapOf(store), 8);
        QVERIFY(!store.dirty());
        QCOMPARE(store.notice(), notice);
        store.endPreview();
    }
    void aRefusedApplyKeepsTheNextDraftOfTheUser_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QVariant>("value");
        QTest::addColumn<int>("shown");
        QTest::newRow("the gap") << Gap << QVariant(40) << 40;
        QTest::newRow("another setting") << QStringLiteral("notificationPreviews") << QVariant(false) << 8;
    }
    void aRefusedApplyKeepsTheNextDraftOfTheUser()
    {
        QFETCH(QString, key);
        QFETCH(QVariant, value);
        QFETCH(int, shown);
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        host.isReadOnly = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("did not take the gap")));
        QVERIFY(store.applyPreview());
        QVERIFY(store.values().value(key) != value);
        QVERIFY(store.setValue(key, value));
        QTRY_COMPARE(host.shownGap(), shown);
        QTest::qWait(100);
        QCOMPARE(store.values().value(key), value);
        QVERIFY(store.dirty());
        // The refused value goes when the draft is over, also while Appearance is open.
        store.revertPreview();
        QTRY_COMPARE(gapOf(store), 8);
        QVERIFY(store.editing());
        QVERIFY(!store.dirty());
        QCOMPARE(host.shownGap(), 8);
        store.endPreview();
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 8);
        QCOMPARE(host.savedGap(), 8);
    }
    void aLostApplyAndTheNextDraftBothComeBack()
    {
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        host.silentWrites = 1;
        QVERIFY(store.setValue(Gap, 16));
        QVERIFY(store.applyPreview());
        QVERIFY(store.setValue(Gap, 40));
        QTRY_COMPARE(host.shownGap(), 40);
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        QCOMPARE(host.savedGap(), 8);
        QVERIFY(host.publish());
        QTRY_COMPARE(host.savedGap(), 16);
        QTRY_COMPARE(host.shownGap(), 40);
        store.endPreview();
        QTRY_COMPARE(host.shownGap(), 16);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 16);
    }
    void theEndOfTheShellTakesTheDraftBack()
    {
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        auto shell = std::make_unique<Shell>(store, host);
        QTRY_VERIFY(shell->available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 16));
        QVERIFY(store.applyPreview());
        QVERIFY(store.setValue(Gap, 24));
        QTRY_COMPARE(host.shownGap(), 24);
        shell.reset();
        QTRY_COMPARE(host.shownGap(), 16);
        QCOMPARE(host.writes, 1);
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
        breakFile(path);
        FakePlacementSettings host;
        host.saved.insert(InnerGap, 12);
        QVERIFY(host.publish());
        AppearanceStore store(path);
        QVERIFY(store.unreadable());
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(QFile::remove(path) && QFile::copy(saved, path));
        QVERIFY(store.beginPreview());
        QTest::qWait(100);
        QCOMPARE(host.writes, 0);
        QCOMPARE(gapOf(store), 12);
        QVERIFY(store.setValue(Gap, 20));
        QTRY_COMPARE(host.shownGap(), 20);
    }
    // The user makes a mistake in the file and then corrects it, with another gap. The store had the values of the user
    // all the time, so the gap is an edit of the user as in each other save.
    void aGapThatCorrectsAMistakeReachesTheCompositor()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(path);
        QVERIFY(store.setValue(Gap, 16));
        store.followFile();
        host.saved.insert(InnerGap, 16);
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray saved = file.readAll();
        file.close();
        breakFile(path);
        QTRY_VERIFY(store.unreadable());
        QVERIFY(!store.neverRead());
        QByteArray edited = saved;
        edited.replace("\"gap\": 16", "\"gap\": 24");
        QVERIFY(edited != saved);
        const auto save = [&path](const QByteArray& bytes) {
            QSaveFile next(path);
            return next.open(QIODevice::WriteOnly) && next.write(bytes) == bytes.size() && next.commit();
        };
        QVERIFY(save(edited));
        QTRY_COMPARE(host.savedGap(), 24);
        QCOMPARE(gapOf(store), 24);

        // Another program changes the gap while the file has a mistake. The store takes it when it can save it.
        breakFile(path);
        QTRY_VERIFY(store.unreadable());
        host.change(InnerGap, 30);
        QTest::qWait(100);
        QCOMPARE(gapOf(store), 24);
        QVERIFY(save(edited));
        QTRY_COMPARE(gapOf(store), 30);
        QCOMPARE(host.savedGap(), 30);

        // An edit while the compositor is away for a moment.
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        QVERIFY(save(saved));
        QTRY_COMPARE(gapOf(store), 16);
        QVERIFY(host.publish());
        QTRY_COMPARE(host.savedGap(), 16);
        QCOMPARE(gapOf(store), 16);
    }
    // A file that is gone gives no values, so the first change is the user's.
    void aChangeAfterTheBrokenFileIsGoneReachesTheCompositor()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        breakFile(path);
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(path);
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(QFile::remove(path));
        QVERIFY(store.setValue(Gap, 20));
        QTRY_COMPARE(host.savedGap(), 20);
        QCOMPARE(gapOf(store), 20);
    }
    // The recovery itself then changes no value of the store.
    void theCompositorHasTheWordAfterTheBrokenFileIsGone()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        breakFile(path);
        FakePlacementSettings host;
        host.saved.insert(InnerGap, 12);
        QVERIFY(host.publish());
        AppearanceStore store(path);
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(QFile::remove(path));
        QVERIFY(store.setValue(QStringLiteral("motion"), false));
        QTRY_COMPARE(gapOf(store), 12);
        QCOMPARE(host.writes, 0);
    }
    // A compositor that has the applied value and comes back with another one has the word.
    void anAppliedGapIsNotSentAgain()
    {
        QTemporaryDir dir;
        FakePlacementSettings host;
        QVERIFY(host.publish());
        AppearanceStore store(dir.filePath(QStringLiteral("appearance.json")));
        Shell shell(store, host);
        QTRY_VERIFY(shell.available());
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(Gap, 16));
        QVERIFY(store.applyPreview());
        store.endPreview();
        QTRY_COMPARE(host.savedGap(), 16);
        QTest::qWait(100);
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        host.saved.insert(InnerGap, 12);
        QVERIFY(host.publish());
        QTRY_COMPARE(gapOf(store), 12);
        QCOMPARE(host.writes, 1);
    }
    void aCompositorThatDoesNotAnswerIsAskedAgain()
    {
        FakePlacementSettings host;
        host.saved.insert(InnerGap, 12);
        host.silentReads = 1;
        QVERIFY(host.publish());
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTRY_VERIFY_WITH_TIMEOUT(shell.available(), 15000);
        QCOMPARE(gapOf(store), 12);
    }
    void withoutTheValueThereIsNoControl()
    {
        FakePlacementSettings host;
        AppearanceStore store{QString()};
        Shell shell(store, host);
        QTest::qWait(100);
        QVERIFY(!shell.available());
        QVERIFY(store.setValue(Gap, 20));
        // A compositor that comes later has the word.
        host.saved.insert(InnerGap, 6);
        QVERIFY(host.publish());
        QTRY_VERIFY(shell.available());
        QTRY_COMPARE(gapOf(store), 6);
        QCOMPARE(host.writes, 0);
        host.withdraw();
        QTRY_VERIFY(!shell.available());
        host.saved = {};
        const int reads = host.reads;
        QVERIFY(host.publish());
        QTRY_VERIFY(host.reads > reads);
        QTest::qWait(100);
        QVERIFY(!shell.available());
        QCOMPARE(gapOf(store), 6);
    }
};
QTEST_GUILESS_MAIN(TestWindowGapController)
#include "test_window_gap_controller.moc"
