// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PolkitController.h"

#include <PhosphorLayer/IScreenProvider.h>

#include <QGuiApplication>
#include <QHash>
#include <QRect>
#include <QScreen>
#include <QStringList>
#include <QTest>
#include <QVariantList>
#include <QVariantMap>

namespace {

using ProcessInfo = PhosphorShellApp::PolkitController::ProcessInfo;

class AppScreenProvider final : public PhosphorLayer::IScreenProvider
{
public:
    QList<QScreen*> screens() const override
    {
        return QGuiApplication::screens();
    }
    QScreen* primary() const override
    {
        return QGuiApplication::primaryScreen();
    }
    QScreen* focused() const override
    {
        return QGuiApplication::primaryScreen();
    }
    PhosphorLayer::ScreenProviderNotifier* notifier() const override
    {
        return nullptr;
    }
};

class NullScreenProvider final : public PhosphorLayer::IScreenProvider
{
public:
    QList<QScreen*> screens() const override
    {
        return {};
    }
    QScreen* primary() const override
    {
        return nullptr;
    }
    QScreen* focused() const override
    {
        return nullptr;
    }
    PhosphorLayer::ScreenProviderNotifier* notifier() const override
    {
        return nullptr;
    }
};

} // namespace

class TestPolkitOutputTargeting final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void matchesDirectPidAndPrefersFocusedWindow()
    {
        const QVariantList compositorWindows{
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-1")},
                {QStringLiteral("pid"), 4242},
                {QStringLiteral("appId"), QStringLiteral("org.example.App")},
                {QStringLiteral("output"), QStringLiteral("DP-1")},
                {QStringLiteral("focused"), false},
                {QStringLiteral("x"), 10},
                {QStringLiteral("y"), 20},
                {QStringLiteral("width"), 640},
                {QStringLiteral("height"), 480},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-2")},
                {QStringLiteral("pid"), 4242},
                {QStringLiteral("appId"), QStringLiteral("org.example.App")},
                {QStringLiteral("output"), QStringLiteral("DP-2")},
                {QStringLiteral("focused"), true},
                {QStringLiteral("x"), 1920},
                {QStringLiteral("y"), 0},
                {QStringLiteral("width"), 800},
                {QStringLiteral("height"), 600},
            },
        };

        const auto reader = [](qint64 pid) {
            ProcessInfo info;
            info.pid = pid;
            info.ppid = 1;
            return info;
        };

        const QVariantMap match =
            PhosphorShellApp::PolkitController::resolveWindowForPid(4242, {}, compositorWindows, {}, reader);
        QCOMPARE(match.value(QStringLiteral("windowId")).toString(), QStringLiteral("win-2"));
        QCOMPARE(match.value(QStringLiteral("screenName")).toString(), QStringLiteral("DP-2"));
        QCOMPARE(match.value(QStringLiteral("anchorRect")).toRect(), QRect(1920, 0, 800, 600));
    }

    void walksAncestryPastWrappersAndMatchesReverseDnsAppId()
    {
        // pkexec (5003) -> bash (5002) -> afterglow (5001) -> systemd (1)
        const QHash<qint64, ProcessInfo> table{
            {5003, ProcessInfo{5003, 5002, QStringLiteral("pkexec"), QStringLiteral("pkexec")}},
            {5002, ProcessInfo{5002, 5001, QStringLiteral("bash"), QStringLiteral("bash")}},
            {5001, ProcessInfo{5001, 1, QStringLiteral("afterglow"), QStringLiteral("afterglow")}},
        };
        const auto reader = [&table](qint64 pid) {
            return table.value(pid);
        };

        const QVariantList compositorWindows{
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-browser")},
                {QStringLiteral("appId"), QStringLiteral("org.mozilla.firefox")},
                {QStringLiteral("output"), QStringLiteral("DP-1")},
                {QStringLiteral("focused"), false},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-term")},
                {QStringLiteral("appId"), QStringLiteral("org.phosphor_works.Afterglow")},
                {QStringLiteral("output"), QStringLiteral("DP-2")},
                {QStringLiteral("focused"), true},
                {QStringLiteral("x"), 2000},
                {QStringLiteral("y"), 100},
                {QStringLiteral("width"), 900},
                {QStringLiteral("height"), 700},
            },
        };

        const QVariantMap match =
            PhosphorShellApp::PolkitController::resolveWindowForPid(5003, {}, compositorWindows, {}, reader);
        QCOMPARE(match.value(QStringLiteral("windowId")).toString(), QStringLiteral("win-term"));
        QCOMPARE(match.value(QStringLiteral("screenName")).toString(), QStringLiteral("DP-2"));
        QCOMPARE(match.value(QStringLiteral("anchorRect")).toRect(), QRect(2000, 100, 900, 700));
    }

    void matchesForeignToplevelAndFallsBackToFocusedOutput()
    {
        const QHash<qint64, ProcessInfo> table{
            {6001, ProcessInfo{6001, 1, QStringLiteral("gpartedbin"), QStringLiteral("gparted")}},
            {7001, ProcessInfo{7001, 1, QStringLiteral("background-job"), QStringLiteral("background-job")}},
        };
        const auto reader = [&table](qint64 pid) {
            return table.value(pid);
        };

        const QVariantList toplevels{
            QVariantMap{
                {QStringLiteral("appId"), QStringLiteral("org.gnome.GParted")},
                {QStringLiteral("outputs"), QStringList{QStringLiteral("HDMI-A-1")}},
                {QStringLiteral("activated"), false},
            },
            QVariantMap{
                {QStringLiteral("appId"), QStringLiteral("org.kde.konsole")},
                {QStringLiteral("outputs"), QStringList{QStringLiteral("DP-3")}},
                {QStringLiteral("activated"), true},
            },
        };

        // App-name match on foreign toplevel resolves HDMI-A-1.
        const QVariantMap toplevelMatch =
            PhosphorShellApp::PolkitController::resolveWindowForPid(6001, {}, {}, toplevels, reader);
        QCOMPARE(toplevelMatch.value(QStringLiteral("screenName")).toString(), QStringLiteral("HDMI-A-1"));

        // Unmatched background process falls back to the currently activated toplevel's output.
        const QVariantMap focusedFallback =
            PhosphorShellApp::PolkitController::resolveWindowForPid(7001, {}, {}, toplevels, reader);
        QCOMPARE(focusedFallback.value(QStringLiteral("screenName")).toString(), QStringLiteral("DP-3"));
        QVERIFY(focusedFallback.value(QStringLiteral("windowId")).toString().isEmpty());

        // Controller Q_INVOKABLE handles empty window lists cleanly without error.
        NullScreenProvider screens;
        PhosphorShellApp::PolkitController ctrl(&screens);
        QVERIFY(ctrl.findWindowByPid(0, {}, {}).isEmpty());
    }

    void translatesGlobalAnchorRectToScreenLocalAndSkipsClosedOrOutputlessMatches()
    {
        // two-screens.json provides TEST-0 at (0, 0) and TEST-1 at (1920, 0).
        AppScreenProvider appScreens;
        QCOMPARE(appScreens.screens().size(), 2);
        PhosphorShellApp::PolkitController ctrl(&appScreens);

        const qint64 selfPid = QCoreApplication::applicationPid();
        const QVariantList windows{
            // Focused entry with no output must not shadow a sibling window that names its screen.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-no-output")},
                {QStringLiteral("pid"), selfPid},
                {QStringLiteral("focused"), true},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-test-1")},
                {QStringLiteral("pid"), selfPid},
                {QStringLiteral("output"), QStringLiteral("TEST-1")},
                {QStringLiteral("focused"), false},
                {QStringLiteral("x"), 2000},
                {QStringLiteral("y"), 100},
                {QStringLiteral("width"), 900},
                {QStringLiteral("height"), 700},
            },
        };
        const QVariantMap localMatch = ctrl.findWindowByPid(selfPid, windows, {});
        QCOMPARE(localMatch.value(QStringLiteral("windowId")).toString(), QStringLiteral("win-test-1"));
        QCOMPARE(localMatch.value(QStringLiteral("screenName")).toString(), QStringLiteral("TEST-1"));
        QCOMPARE(localMatch.value(QStringLiteral("anchorRect")).toRect(), QRect(80, 100, 900, 700));

        // Unknown/hot-unplugged output clears anchorRect so global coords never land on another screen.
        const QVariantList missingOutputWindows{
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-gone")},
                {QStringLiteral("pid"), selfPid},
                {QStringLiteral("output"), QStringLiteral("DP-GONE")},
                {QStringLiteral("focused"), true},
                {QStringLiteral("x"), 2000},
                {QStringLiteral("y"), 100},
                {QStringLiteral("width"), 900},
                {QStringLiteral("height"), 700},
            },
        };
        const QVariantMap goneMatch = ctrl.findWindowByPid(selfPid, missingOutputWindows, {});
        QCOMPARE(goneMatch.value(QStringLiteral("screenName")).toString(), QStringLiteral("DP-GONE"));
        QVERIFY(!goneMatch.contains(QStringLiteral("anchorRect")));

        // Closed toplevels are ignored.
        const QVariantList closedToplevels{
            QVariantMap{
                {QStringLiteral("appId"), QStringLiteral("org.kde.konsole")},
                {QStringLiteral("outputs"), QStringList{QStringLiteral("TEST-1")}},
                {QStringLiteral("activated"), true},
                {QStringLiteral("closed"), true},
            },
        };
        QVERIFY(ctrl.findWindowByPid(0, {}, closedToplevels).isEmpty());
    }
};

QTEST_MAIN(TestPolkitOutputTargeting)
#include "test_polkit_output_targeting.moc"
