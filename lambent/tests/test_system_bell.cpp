// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhosphorLiveController.h"
#include "SystemBellController.h"

#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorShell/PanelWindow.h>
#include <PhosphorShell/QmlRegistration.h>
#include <PhosphorShell/ScreenModel.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QScopeGuard>
#include <QScreen>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantMap>

#include <memory>

using PhosphorShellApp::PhosphorLiveController;
using PhosphorShellApp::SystemBellController;
using PhosphorTheme::AppearanceStore;

namespace {

bool writeFile(const QString& path, const QByteArray& contents)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

} // namespace

class FakeSessionTarget final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT

public:
    explicit FakeSessionTarget(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    Q_INVOKABLE QVariantMap status()
    {
        return QVariantMap{
            {QStringLiteral("running"), true},
            {QStringLiteral("locked"), false},
            {QStringLiteral("lockBeforeSleep"), false},
            {QStringLiteral("sleepInhibitorHeld"), false},
        };
    }

Q_SIGNALS:
    void lockedChanged(bool locked);
    void systemBell(const QVariantMap& event);
};

class TestScreens final : public PhosphorLayer::IScreenProvider
{
public:
    QList<QScreen*> outputs = QGuiApplication::screens();
    mutable PhosphorLayer::ScreenProviderNotifier changes;

    QList<QScreen*> screens() const override
    {
        return outputs;
    }

    QScreen* primary() const override
    {
        return outputs.isEmpty() ? nullptr : outputs.first();
    }

    QScreen* focused() const override
    {
        return primary();
    }

    PhosphorLayer::ScreenProviderNotifier* notifier() const override
    {
        return &changes;
    }
};

class TestShell final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractListModel* screens MEMBER screens CONSTANT)

public:
    QAbstractListModel* screens = nullptr;
};

class TestSystemBell final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
    }

    void configLoadingDefaultsAndMalformedJson()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString cfgPath = dir.filePath(QStringLiteral("bell.json"));
        QStringList played;
        auto player = [&played](const QString& path) {
            played.append(path);
            return true;
        };

        // Missing file uses safe defaults.
        {
            SystemBellController ctrl(cfgPath, player);
            // The span of the shared table itself, not a copy of it.
            QCOMPARE(ctrl.config().rules().data(), PhosphorShellApp::BellSettings::Rules.data());
            QCOMPARE(ctrl.config().rules().size(), PhosphorShellApp::BellSettings::Rules.size());
            QVERIFY(ctrl.enabled());
            QVERIFY(ctrl.audible());
            QVERIFY(ctrl.visual());
            QVERIFY(ctrl.respectDoNotDisturb());
            QVERIFY(ctrl.soundPath().isEmpty());
            QCOMPARE(ctrl.minIntervalMs(), SystemBellController::DefaultMinIntervalMs);
        }

        // Valid JSON overrides all fields.
        QVERIFY(writeFile(cfgPath, R"json({
            "enabled": true,
            "audible": false,
            "visual": true,
            "respectDoNotDisturb": false,
            "soundPath": "/tmp/custom-bell.oga",
            "minIntervalMs": 250
        })json"));
        {
            SystemBellController ctrl(cfgPath, player);
            QVERIFY(ctrl.enabled());
            QVERIFY(!ctrl.audible());
            QVERIFY(ctrl.visual());
            QVERIFY(!ctrl.respectDoNotDisturb());
            QCOMPARE(ctrl.soundPath(), QStringLiteral("/tmp/custom-bell.oga"));
            QCOMPARE(ctrl.minIntervalMs(), 250);

            // A value that is out of range keeps the one from before. The rest of the file counts.
            QVERIFY(writeFile(cfgPath, R"json({ "minIntervalMs": -50 })json"));
            ctrl.config().load();
            QCOMPARE(ctrl.minIntervalMs(), 250);
            QVERIFY(ctrl.audible());

            QVERIFY(writeFile(cfgPath, R"json({ "minIntervalMs": 999999 })json"));
            ctrl.config().load();
            QCOMPARE(ctrl.minIntervalMs(), 250);

            // The setters clamp.
            ctrl.setMinIntervalMs(-50);
            QCOMPARE(ctrl.minIntervalMs(), 0);
            ctrl.setMinIntervalMs(SystemBellController::MaxMinIntervalMs + 5000);
            QCOMPARE(ctrl.minIntervalMs(), SystemBellController::MaxMinIntervalMs);

            QVERIFY(writeFile(cfgPath, R"json({ "audible": false, "minIntervalMs": 300 })json"));
            ctrl.config().load();

            // Malformed JSON keeps the settings from before.
            QVERIFY(writeFile(cfgPath, "{ not valid json"));
            ctrl.config().load();
            QVERIFY(ctrl.enabled());
            QVERIFY(!ctrl.audible());
            QCOMPARE(ctrl.minIntervalMs(), 300);

            // Non-object JSON document keeps them too.
            QVERIFY(writeFile(cfgPath, "[1, 2, 3]"));
            ctrl.config().load();
            QVERIFY(!ctrl.audible());
            QCOMPARE(ctrl.minIntervalMs(), 300);

            // Oversized config file (> 64 KiB) keeps them too.
            QByteArray oversized = QByteArrayLiteral("{\"enabled\":false,\"pad\":\"");
            oversized.append(QByteArray(70 * 1024, 'a'));
            oversized.append("\"}");
            QVERIFY(writeFile(cfgPath, oversized));
            ctrl.config().load();
            QVERIFY(ctrl.enabled());
            QCOMPARE(ctrl.minIntervalMs(), 300);
        }

        // Non-file config path (directory) falls back to safe defaults.
        {
            SystemBellController dirCtrl(dir.path(), player);
            QVERIFY(dirCtrl.enabled());
            QCOMPARE(dirCtrl.minIntervalMs(), SystemBellController::DefaultMinIntervalMs);
        }
    }

    void ringNullAndSurfaceViaIpc()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        PhosphorIpc::IpcRouter router;
        FakeSessionTarget sessionTarget;
        QVERIFY(router.registerTarget(QStringLiteral("session"), &sessionTarget));
        const QString sockPath = dir.filePath(QStringLiteral("phosphor-bell.sock"));
        QVERIFY(router.start(sockPath));
        auto cleanupRouter = qScopeGuard([&]() {
            router.stop();
            router.unregisterTarget(QStringLiteral("session"), &sessionTarget);
        });

        PhosphorLiveController live;
        auto stopLive = qScopeGuard([&]() {
            live.stop();
        });
        live.setSocketPathOverride(sockPath);
        live.start();
        QTRY_VERIFY(live.connected());
        QTRY_VERIFY(router.hasSubscribers(QStringLiteral("session"), QStringLiteral("systemBell")));

        QStringList played;
        qint64 nowMs = 1000;
        SystemBellController ctrl(QString(), [&played](const QString& path) {
            played.append(path);
            return true;
        });
        ctrl.setClockProvider([&nowMs]() {
            return nowMs;
        });
        ctrl.setSoundSearchDirs({});
        ctrl.attachCompositorLive(&live);

        QSignalSpy bellSpy(&ctrl, &SystemBellController::bellRung);
        QSignalSpy cueSpy(&ctrl, &SystemBellController::visualCueChanged);

        // 1. ring(null) payload over IPC.
        const QJsonObject nullPayload{
            {QStringLiteral("windowId"), QString()},        {QStringLiteral("appId"), QString()},
            {QStringLiteral("title"), QString()},           {QStringLiteral("output"), QString()},
            {QStringLiteral("timestampMs"), qint64{12345}},
        };
        router.broadcastEvent(QStringLiteral("session"), QStringLiteral("systemBell"), QJsonArray{nullPayload});

        QTRY_COMPARE(bellSpy.count(), 1);
        QCOMPARE(ctrl.bellCount(), 1);
        QVERIFY(ctrl.visualCueActive());
        QVERIFY(ctrl.visualCueWindowId().isEmpty());
        QVERIFY(ctrl.visualCueAppId().isEmpty());
        QVERIFY(ctrl.visualCueTitle().isEmpty());
        QVERIFY(ctrl.visualCueOutput().isEmpty());
        QCOMPARE(played.size(), 1);
        QCOMPARE(bellSpy.at(0).at(4).toLongLong(), qint64{12345});
        QVERIFY(cueSpy.count() >= 1);

        // 2. ring(surface) payload over IPC after cooldown elapses.
        nowMs += 200;
        const QJsonObject surfPayload{
            {QStringLiteral("windowId"), QStringLiteral("phosphor-view-7")},
            {QStringLiteral("appId"), QStringLiteral("org.phosphor_works.Afterglow")},
            {QStringLiteral("title"), QStringLiteral("Afterglow")},
            {QStringLiteral("output"), QStringLiteral("DP-1")},
            {QStringLiteral("timestampMs"), qint64{12545}},
        };
        router.broadcastEvent(QStringLiteral("session"), QStringLiteral("systemBell"), QJsonArray{surfPayload});

        QTRY_COMPARE(bellSpy.count(), 2);
        QCOMPARE(ctrl.bellCount(), 2);
        QVERIFY(ctrl.visualCueActive());
        QCOMPARE(ctrl.visualCueWindowId(), QStringLiteral("phosphor-view-7"));
        QCOMPARE(ctrl.visualCueAppId(), QStringLiteral("org.phosphor_works.Afterglow"));
        QCOMPARE(ctrl.visualCueTitle(), QStringLiteral("Afterglow"));
        QCOMPARE(ctrl.visualCueOutput(), QStringLiteral("DP-1"));
        QCOMPARE(played.size(), 2);
        QCOMPARE(bellSpy.at(1).at(0).toString(), QStringLiteral("phosphor-view-7"));
        QCOMPARE(bellSpy.at(1).at(1).toString(), QStringLiteral("org.phosphor_works.Afterglow"));
        QCOMPARE(bellSpy.at(1).at(2).toString(), QStringLiteral("Afterglow"));
        QCOMPARE(bellSpy.at(1).at(3).toString(), QStringLiteral("DP-1"));
        QCOMPARE(bellSpy.at(1).at(4).toLongLong(), qint64{12545});
    }

    void signalOrderVisualCueBeforeBellCount()
    {
        qint64 nowMs = 1000;
        SystemBellController ctrl(QString(), [](const QString&) {
            return true;
        });
        ctrl.setClockProvider([&nowMs]() {
            return nowMs;
        });
        ctrl.setSoundSearchDirs({});

        QStringList order;
        bool cueWasActiveOnCueSignal = false;
        int bellCountOnCueSignal = 0;
        QObject::connect(&ctrl, &SystemBellController::visualCueChanged, &ctrl, [&]() {
            order.append(QStringLiteral("visualCueChanged"));
            cueWasActiveOnCueSignal = ctrl.visualCueActive();
            bellCountOnCueSignal = ctrl.bellCount();
        });
        QObject::connect(&ctrl, &SystemBellController::bellCountChanged, &ctrl, [&]() {
            order.append(QStringLiteral("bellCountChanged"));
        });
        QObject::connect(&ctrl, &SystemBellController::bellRung, &ctrl, [&]() {
            order.append(QStringLiteral("bellRung"));
        });

        QVERIFY(ctrl.handleBellEvent(QVariantMap{{QStringLiteral("title"), QStringLiteral("Ordered")}}));
        QCOMPARE(order,
                 (QStringList{QStringLiteral("visualCueChanged"), QStringLiteral("bellCountChanged"),
                              QStringLiteral("bellRung")}));
        QVERIFY(cueWasActiveOnCueSignal);
        QCOMPARE(bellCountOnCueSignal, 1);
    }

    void rateLimitingMinInterval()
    {
        QStringList played;
        qint64 nowMs = 500;
        SystemBellController ctrl(QString(), [&played](const QString& path) {
            played.append(path);
            return true;
        });
        ctrl.setClockProvider([&nowMs]() {
            return nowMs;
        });
        ctrl.setSoundSearchDirs({});
        ctrl.setMinIntervalMs(100);

        QVERIFY(ctrl.handleBellEvent(QVariantMap{{QStringLiteral("timestampMs"), 500}}));
        QCOMPARE(ctrl.bellCount(), 1);
        QCOMPARE(played.size(), 1);

        nowMs = 550;
        QVERIFY(!ctrl.handleBellEvent(QVariantMap{{QStringLiteral("timestampMs"), 550}}));
        QCOMPARE(ctrl.bellCount(), 1);
        QCOMPARE(played.size(), 1);

        nowMs = 599;
        QVERIFY(!ctrl.handleBellEvent(QVariantMap{{QStringLiteral("timestampMs"), 599}}));
        QCOMPARE(ctrl.bellCount(), 1);

        nowMs = 600;
        QVERIFY(ctrl.handleBellEvent(QVariantMap{{QStringLiteral("timestampMs"), 600}}));
        QCOMPARE(ctrl.bellCount(), 2);
        QCOMPARE(played.size(), 2);
    }

    void doNotDisturbSuppression()
    {
        QStringList played;
        qint64 nowMs = 1000;
        SystemBellController ctrl(QString(), [&played](const QString& path) {
            played.append(path);
            return true;
        });
        ctrl.setClockProvider([&nowMs]() {
            return nowMs;
        });
        ctrl.setSoundSearchDirs({});

        // respectDoNotDisturb defaults to true.
        ctrl.setDoNotDisturb(true);
        QVERIFY(!ctrl.handleBellEvent(QVariantMap{{QStringLiteral("title"), QStringLiteral("Blocked")}}));
        QCOMPARE(ctrl.bellCount(), 0);
        QVERIFY(played.isEmpty());
        QVERIFY(!ctrl.visualCueActive());

        // Turn DND off so the bell succeeds, then enable DND to clear the active visual cue.
        ctrl.setDoNotDisturb(false);
        QVERIFY(ctrl.handleBellEvent(QVariantMap{{QStringLiteral("title"), QStringLiteral("Allowed")}}));
        QCOMPARE(ctrl.bellCount(), 1);
        QCOMPARE(played.size(), 1);
        QVERIFY(ctrl.visualCueActive());

        ctrl.setDoNotDisturb(true);
        QVERIFY(!ctrl.visualCueActive());

        // With respectDoNotDisturb = false, DND does not suppress bells.
        nowMs += 200;
        ctrl.setRespectDoNotDisturb(false);
        QVERIFY(ctrl.handleBellEvent(QVariantMap{{QStringLiteral("title"), QStringLiteral("Override")}}));
        QCOMPARE(ctrl.bellCount(), 2);
        QCOMPARE(played.size(), 2);
        QVERIFY(ctrl.visualCueActive());
    }

    void reducedMotionAndAutoClearTimer()
    {
        qint64 nowMs = 1000;
        SystemBellController ctrl(QString(), [](const QString&) {
            return true;
        });
        ctrl.setClockProvider([&nowMs]() {
            return nowMs;
        });
        ctrl.setSoundSearchDirs({});
        ctrl.setVisualCueDurationMs(60);

        QCOMPARE(ctrl.reducedMotion(), false);
        QCOMPARE(ctrl.visualCueStyle(), QStringLiteral("pulse"));

        QSignalSpy styleSpy(&ctrl, &SystemBellController::visualCueStyleChanged);
        ctrl.setReducedMotion(true);
        QCOMPARE(ctrl.reducedMotion(), true);
        QCOMPARE(ctrl.visualCueStyle(), QStringLiteral("static"));
        QCOMPARE(styleSpy.count(), 1);

        QVERIFY(ctrl.handleBellEvent(QVariantMap{
            {QStringLiteral("appId"), QStringLiteral("org.phosphor_works.Test")},
            {QStringLiteral("title"), QStringLiteral("Quiet Cue")},
            {QStringLiteral("output"), QStringLiteral("HDMI-A-1")},
        }));
        QVERIFY(ctrl.visualCueActive());
        QCOMPARE(ctrl.visualCueTitle(), QStringLiteral("Quiet Cue"));

        QTRY_VERIFY(!ctrl.visualCueActive());
        QVERIFY(ctrl.visualCueOutput().isEmpty());
        QVERIFY(ctrl.visualCueAppId().isEmpty());
        QVERIFY(ctrl.visualCueTitle().isEmpty());
        QVERIFY(ctrl.visualCueWindowId().isEmpty());
    }

    void audibleVisualAndEnabledToggles()
    {
        QStringList played;
        qint64 nowMs = 1000;
        SystemBellController ctrl(QString(), [&played](const QString& path) {
            played.append(path);
            return true;
        });
        ctrl.setClockProvider([&nowMs]() {
            return nowMs;
        });
        ctrl.setSoundSearchDirs({});

        // Disabled suppresses everything.
        ctrl.setEnabled(false);
        QVERIFY(!ctrl.handleBellEvent(QVariantMap{}));
        QCOMPARE(ctrl.bellCount(), 0);
        QVERIFY(played.isEmpty());
        QVERIFY(!ctrl.visualCueActive());

        // Visual-only (audible = false).
        ctrl.setEnabled(true);
        ctrl.setAudible(false);
        ctrl.setVisual(true);
        QVERIFY(ctrl.handleBellEvent(QVariantMap{{QStringLiteral("title"), QStringLiteral("Visual Only")}}));
        QCOMPARE(ctrl.bellCount(), 1);
        QVERIFY(played.isEmpty());
        QVERIFY(ctrl.visualCueActive());

        // Audible-only (visual = false).
        nowMs += 200;
        ctrl.setAudible(true);
        ctrl.setVisual(false);
        QVERIFY(!ctrl.visualCueActive());
        QVERIFY(ctrl.handleBellEvent(QVariantMap{{QStringLiteral("title"), QStringLiteral("Audible Only")}}));
        QCOMPARE(ctrl.bellCount(), 2);
        QCOMPARE(played.size(), 1);
        QVERIFY(!ctrl.visualCueActive());
    }

    void soundPathAndFreedesktopFallbackLookup()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString soundsRoot = dir.filePath(QStringLiteral("sounds"));
        const QString bellOga = soundsRoot + QStringLiteral("/freedesktop/stereo/bell.oga");
        const QString bellOgg = soundsRoot + QStringLiteral("/freedesktop/stereo/bell.ogg");
        const QString bellWav = soundsRoot + QStringLiteral("/freedesktop/stereo/bell.wav");
        const QString customSound = dir.filePath(QStringLiteral("custom-chime.ogg"));

        QVERIFY(writeFile(bellOga, "oga"));
        QVERIFY(writeFile(bellOgg, "ogg"));
        QVERIFY(writeFile(bellWav, "wav"));
        QVERIFY(writeFile(customSound, "custom"));

        // Absolute readable custom path wins over freedesktop lookup.
        QCOMPARE(SystemBellController::resolveSoundPath(customSound, {soundsRoot}), customSound);

        // Relative custom path is rejected and falls back to freedesktop lookup.
        QCOMPARE(SystemBellController::resolveSoundPath(QStringLiteral("custom-chime.ogg"), {soundsRoot}), bellOga);
        QCOMPARE(SystemBellController::resolveSoundPath(QStringLiteral("-evil.oga"), {soundsRoot}), bellOga);

        // Nonexistent custom path falls back to freedesktop lookup (bell.oga first).
        QCOMPARE(SystemBellController::resolveSoundPath(dir.filePath(QStringLiteral("missing.oga")), {soundsRoot}),
                 bellOga);

        // Fallback order checks bell.oga, then bell.ogg, then bell.wav, then empty.
        QVERIFY(QFile::remove(bellOga));
        QCOMPARE(SystemBellController::resolveSoundPath(QString(), {soundsRoot}), bellOgg);

        QVERIFY(QFile::remove(bellOgg));
        QCOMPARE(SystemBellController::resolveSoundPath(QString(), {soundsRoot}), bellWav);

        QVERIFY(QFile::remove(bellWav));
        QVERIFY(SystemBellController::resolveSoundPath(QString(), {soundsRoot}).isEmpty());

        // Injectable player receives the resolved custom sound path with zero real audio.
        QStringList played;
        SystemBellController ctrl(QString(), [&played](const QString& path) {
            played.append(path);
            return true;
        });
        ctrl.setSoundSearchDirs({soundsRoot});
        ctrl.setSoundPath(customSound);
        QVERIFY(ctrl.handleBellEvent(QVariantMap{}));
        QCOMPARE(played, QStringList{customSound});
    }

    void theProgramOfTheSystemPlaysTheSound()
    {
        QTest::failOnWarning();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // The player of the test writes the file that it gets.
        const QString player = dir.filePath(QStringLiteral("pw-play"));
        const QString played = dir.filePath(QStringLiteral("played"));
        const QString sound = dir.filePath(QStringLiteral("my bell.oga"));
        QVERIFY(writeFile(player, "#!/bin/sh\nprintf '%s' \"$2\" > \"${0%/*}/played\"\n"));
        QVERIFY(QFile::setPermissions(player, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(writeFile(sound, "oga"));
        const QByteArray path = qgetenv("PATH");
        const auto restore = qScopeGuard([&path] {
            qputenv("PATH", path);
        });
        qputenv("PATH", QByteArray(QFile::encodeName(dir.path()) + ':' + path));

        SystemBellController ctrl(QString(), {});
        ctrl.setSoundPath(sound);
        QVERIFY(ctrl.handleBellEvent({}));
        const auto playedFile = [&played] {
            QFile file(played);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QTRY_COMPARE(playedFile(), QFile::encodeName(sound));
    }

    void systemBellSurfaceQmlCompilesAndResponds()
    {
        PhosphorShell::registerQmlTypes();

        TestScreens screens;
        QCOMPARE(screens.outputs.size(), 2);
        PhosphorShell::ScreenModel screenModel(&screens);
        TestShell shell;
        shell.screens = &screenModel;

        qint64 nowMs = 1000;
        SystemBellController ctrl(QString(), [](const QString&) {
            return true;
        });
        ctrl.setClockProvider([&nowMs]() {
            return nowMs;
        });
        ctrl.setSoundSearchDirs({});
        ctrl.setVisualCueDurationMs(5000);

        QQmlEngine engine;
        QSignalSpy warningsSpy(&engine, &QQmlEngine::warnings);
        engine.rootContext()->setContextProperty(QStringLiteral("PhosphorShell"), &shell);
        engine.rootContext()->setContextProperty(QStringLiteral("SystemBellRegistry"), &ctrl);

        auto* store = engine.singletonInstance<AppearanceStore*>(QStringLiteral("Phosphor.Theme"),
                                                                 QStringLiteral("AppearanceStore"));
        QVERIFY(store != nullptr);
        const QVariantMap savedAppearance = store->values();
        auto restoreAppearance = qScopeGuard([store, savedAppearance]() {
            store->setValues(savedAppearance);
        });
        QVERIFY(store->setValue(QStringLiteral("motion"), true));
        QVERIFY(store->setValue(QStringLiteral("edge"), QStringLiteral("top")));

        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/SystemBellSurface.qml")));
        QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));

        std::unique_ptr<QObject> obj(component.create());
        QVERIFY2(obj != nullptr, qPrintable(component.errorString()));

        const auto panels = obj->findChildren<PhosphorShell::PanelWindow*>();
        QCOMPARE(panels.size(), 2);

        PhosphorShell::PanelWindow* primaryPanel = nullptr;
        PhosphorShell::PanelWindow* secondaryPanel = nullptr;
        for (PhosphorShell::PanelWindow* panel : panels) {
            QVERIFY(panel->screen() != nullptr);
            QVERIFY(panel->inputRegion().isValid() && panel->inputRegion().toList().isEmpty());
            QCOMPARE(panel->panelLayer(), PhosphorShell::PanelWindow::LayerOverlay);
            QCOMPARE(panel->keyboardFocus(), PhosphorShell::PanelWindow::None);
            QVERIFY(!panel->mapped());
            // Top bar is enabled so topOffset clears the bar thickness.
            QVERIFY(panel->property("topOffset").toInt() > 8);
            QVERIFY(panel->thickness() > panel->property("topOffset").toInt());
            if (panel->screen()->name() == QLatin1String("TEST-0")) {
                primaryPanel = panel;
            } else if (panel->screen()->name() == QLatin1String("TEST-1")) {
                secondaryPanel = panel;
            }
        }
        QVERIFY(primaryPanel != nullptr);
        QVERIFY(secondaryPanel != nullptr);

        auto* primaryPill = primaryPanel->findChild<QQuickItem*>(QStringLiteral("systemBellCuePill"));
        auto* primaryPulse = primaryPanel->findChild<QObject*>(QStringLiteral("systemBellPulseAnimation"));
        auto* secondaryPulse = secondaryPanel->findChild<QObject*>(QStringLiteral("systemBellPulseAnimation"));
        QVERIFY(primaryPill != nullptr);
        QVERIFY(primaryPulse != nullptr);
        QVERIFY(secondaryPulse != nullptr);

        QCOMPARE(obj->property("cueActive").toBool(), false);
        QCOMPARE(obj->property("cueStyle").toString(), QStringLiteral("pulse"));
        QCOMPARE(obj->property("cueLabel").toString(), QStringLiteral("System bell"));

        // 1. Single-output targeting maps only TEST-1 and starts its pulse animation on first bell.
        QVERIFY(ctrl.handleBellEvent(QVariantMap{
            {QStringLiteral("appId"), QStringLiteral("org.phosphor_works.Editor")},
            {QStringLiteral("title"), QStringLiteral("Notes")},
            {QStringLiteral("output"), QStringLiteral("TEST-1")},
        }));
        QCOMPARE(obj->property("cueActive").toBool(), true);
        QCOMPARE(obj->property("cueLabel").toString(), QStringLiteral("Notes"));
        QVERIFY(!primaryPanel->mapped());
        QVERIFY(secondaryPanel->mapped());
        QVERIFY(!primaryPulse->property("running").toBool());
        QVERIFY(secondaryPulse->property("running").toBool());

        // 2. Empty output maps both panels. Whitespace title/appId trims to "System bell".
        nowMs += 200;
        QVERIFY(ctrl.handleBellEvent(QVariantMap{
            {QStringLiteral("appId"), QStringLiteral("   ")},
            {QStringLiteral("title"), QStringLiteral("  \t ")},
            {QStringLiteral("output"), QString()},
        }));
        QCOMPARE(obj->property("cueLabel").toString(), QStringLiteral("System bell"));
        QVERIFY(primaryPanel->mapped());
        QVERIFY(secondaryPanel->mapped());
        QVERIFY(primaryPulse->property("running").toBool());
        QVERIFY(secondaryPulse->property("running").toBool());

        // 3. Locking the shell unmaps both panels and stops pulse animations.
        obj->setProperty("locked", true);
        QVERIFY(!primaryPanel->mapped());
        QVERIFY(!secondaryPanel->mapped());
        QVERIFY(!primaryPulse->property("running").toBool());
        QVERIFY(!secondaryPulse->property("running").toBool());
        obj->setProperty("locked", false);
        QVERIFY(primaryPanel->mapped());

        // 4. Unknown/unplugged output falls back to primary screen TEST-0.
        nowMs += 200;
        QVERIFY(ctrl.handleBellEvent(QVariantMap{
            {QStringLiteral("title"), QStringLiteral("Fallback")},
            {QStringLiteral("output"), QStringLiteral("DP-UNKNOWN")},
        }));
        QVERIFY(primaryPanel->mapped());
        QVERIFY(!secondaryPanel->mapped());

        // 5. Clearing visual cue unmaps panel and stops animation cleanly.
        ctrl.clearVisualCue();
        QVERIFY(!primaryPanel->mapped());
        QVERIFY(!primaryPulse->property("running").toBool());

        // 6. Switching reducedMotion false -> true keeps animation stopped and cuePill opacity at 1.0.
        ctrl.setReducedMotion(true);
        QCOMPARE(obj->property("reducedMotion").toBool(), true);
        QCOMPARE(obj->property("cueStyle").toString(), QStringLiteral("static"));
        nowMs += 200;
        QVERIFY(ctrl.handleBellEvent(QVariantMap{
            {QStringLiteral("title"), QStringLiteral("Calm Cue")},
            {QStringLiteral("output"), QStringLiteral("TEST-0")},
        }));
        QVERIFY(primaryPanel->mapped());
        QVERIFY(!primaryPulse->property("running").toBool());
        QCOMPARE(primaryPill->opacity(), 1.0);

        // 7. In-shell Appearance.motion = false also switches SystemBellSurface to static reduced motion.
        ctrl.setReducedMotion(false);
        QCOMPARE(obj->property("reducedMotion").toBool(), false);
        QVERIFY(store->setValue(QStringLiteral("motion"), false));
        QCOMPARE(obj->property("reducedMotion").toBool(), true);
        QCOMPARE(obj->property("cueStyle").toString(), QStringLiteral("static"));
        QVERIFY(!primaryPulse->property("running").toBool());
        QCOMPARE(primaryPill->opacity(), 1.0);

        QVERIFY2(warningsSpy.isEmpty(),
                 qPrintable(QStringLiteral("Unexpected QML warnings: %1").arg(warningsSpy.size())));
    }
};

QTEST_MAIN(TestSystemBell)
#include "test_system_bell.moc"
