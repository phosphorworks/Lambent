// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The appearance that other programs follow: the wire form, the rule of what
// is published, the feed from an in-memory appearance store, and the IPC
// target through real calls on private sockets.

#include "AppearanceFeed.h"
#include "AppearanceIpcTarget.h"
#include "AppearancePublisher.h"
#include "AppearanceSnapshot.h"

#include <PhosphorIpc/IpcClient.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QColor>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <optional>

using namespace PhosphorShellApp;
using PhosphorIpc::IpcClient;
using PhosphorIpc::IpcReply;
using PhosphorIpc::IpcRouter;
using PhosphorTheme::AppearanceStore;

namespace {

// The roles that PaletteGenerator gives for the wallpaper `path`, in the form
// of the store's `wallpaperPalette`.
QVariantMap wallpaperPalette(const QString& path)
{
    const QVariantMap dark{{QStringLiteral("background"), QStringLiteral("#0f1416")},
                           {QStringLiteral("surface"), QStringLiteral("#0f1416")},
                           {QStringLiteral("surface_container_low"), QStringLiteral("#171c1e")},
                           {QStringLiteral("surface_container"), QStringLiteral("#1b2022")},
                           {QStringLiteral("surface_container_high"), QStringLiteral("#252b2d")},
                           {QStringLiteral("surface_container_highest"), QStringLiteral("#303638")},
                           {QStringLiteral("on_surface"), QStringLiteral("#dee3e6")},
                           {QStringLiteral("on_surface_variant"), QStringLiteral("#bfc8cb")},
                           {QStringLiteral("outline"), QStringLiteral("#899295")},
                           {QStringLiteral("primary"), QStringLiteral("#85d2e7")},
                           {QStringLiteral("secondary"), QStringLiteral("#b2cbd3")},
                           {QStringLiteral("tertiary"), QStringLiteral("#bfc4eb")},
                           {QStringLiteral("source_color"), QStringLiteral("#28cff1")}};
    QVariantMap light = dark;
    light[QStringLiteral("surface")] = QStringLiteral("#f5fafc");
    light[QStringLiteral("background")] = QStringLiteral("#f5fafc");
    light[QStringLiteral("on_surface")] = QStringLiteral("#171d1e");
    light[QStringLiteral("primary")] = QStringLiteral("#00687a");
    return QVariantMap{{QStringLiteral("dark"), dark},
                       {QStringLiteral("light"), light},
                       {QStringLiteral("path"), path},
                       {QStringLiteral("scheme"), QStringLiteral("auto")},
                       {QStringLiteral("type"), QStringLiteral("tonal-spot")}};
}

AppearanceSource source(bool dark, const QColor& primary)
{
    AppearanceSource s;
    s.dark = dark;
    s.focusStop = 2;
    s.roles = Appearance::colorRoles({{QStringLiteral("primary"), primary},
                                      {QStringLiteral("background"), QColor(dark ? 0x101418 : 0xf7f9fc)},
                                      {QStringLiteral("shade"), QColor(0, 0, 0, 0x80)}});
    return s;
}

// One client of a router: its replies and events, in the order they came.
struct Client
{
    IpcClient ipc;
    QList<QJsonObject> events;
    std::optional<IpcReply> got;

    explicit Client(const QString& path)
    {
        QObject::connect(&ipc, &IpcClient::eventReceived, &ipc,
                         [this](qint64, const QString& target, const QString& name, const QJsonArray& args) {
                             if (target == QLatin1String("appearance") && name == QLatin1String("changed")) {
                                 events.append(args.at(0).toObject());
                             }
                         });
        ipc.connectToServer(path);
    }
    bool subscribe()
    {
        std::optional<IpcReply> reply;
        ipc.subscribe(QStringLiteral("appearance"), QStringLiteral("changed"), [&reply](const IpcReply& r) {
            reply = r;
        });
        return QTest::qWaitFor([&reply] {
                   return reply.has_value();
               })
            && !reply->isError();
    }
    QJsonObject get()
    {
        got.reset();
        ipc.call(QStringLiteral("appearance"), QStringLiteral("get"), {}, [this](const IpcReply& r) {
            got = r;
        });
        const bool answered = QTest::qWaitFor([this] {
            return got.has_value();
        });
        return answered && !got->isError() ? got->result.toObject() : QJsonObject{{QStringLiteral("failed"), true}};
    }
};

} // namespace

class TestAppearanceIpc : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void aColorIsNineCharactersAlphaFirst()
    {
        QCOMPARE(Appearance::encodeColor(QColor(0x12, 0xab, 0xEF)), QStringLiteral("#ff12abef"));
        QCOMPARE(Appearance::encodeColor(QColor(0x12, 0xab, 0xef, 0x40)), QStringLiteral("#4012abef"));
        // Another color model goes out as sRGB.
        QCOMPARE(Appearance::encodeColor(QColor::fromHsv(0, 255, 255)), QStringLiteral("#ffff0000"));
        // QColor reads its own form back: the reader needs no parser.
        QCOMPARE(QColor(QStringLiteral("#4012abef")), QColor(0x12, 0xab, 0xef, 0x40));
    }

    void theWireFormHasTheVersionTheModeTheRolesAndTheFocus()
    {
        const auto json = Appearance::toJson(Appearance::snapshotOf(source(false, QColor(0x33, 0x66, 0x99))));
        QCOMPARE(json.keys(),
                 (QStringList{QStringLiteral("animations"), QStringLiteral("cornerRadius"), QStringLiteral("density"),
                              QStringLiteral("focusStop"), QStringLiteral("mode"), QStringLiteral("roles"),
                              QStringLiteral("textScale"), QStringLiteral("uiFont"), QStringLiteral("version")}));
        // The colors alone are what D-Bus gives.
        QCOMPARE(Appearance::colorsToJson(Appearance::snapshotOf(source(false, Qt::red))).keys(),
                 (QStringList{QStringLiteral("focusStop"), QStringLiteral("mode"), QStringLiteral("roles"),
                              QStringLiteral("version")}));
        QCOMPARE(json.value(QStringLiteral("version")).toInt(), 1);
        QCOMPARE(json.value(QStringLiteral("mode")).toString(), QStringLiteral("light"));
        QCOMPARE(json.value(QStringLiteral("focusStop")).toInt(), 2);
        const auto roles = json.value(QStringLiteral("roles")).toObject();
        QCOMPARE(roles.size(), 3);
        QCOMPARE(roles.value(QStringLiteral("primary")).toString(), QStringLiteral("#ff336699"));
        QCOMPARE(roles.value(QStringLiteral("shade")).toString(), QStringLiteral("#80000000"));
        QCOMPARE(
            Appearance::toJson(Appearance::snapshotOf(source(true, Qt::red))).value(QStringLiteral("mode")).toString(),
            QStringLiteral("dark"));
    }

    void anEntryThatIsNoColorIsLeftOutAndTheFocusStaysInRange()
    {
        const auto roles = Appearance::colorRoles({{QStringLiteral("primary"), QColor(Qt::red)},
                                                   {QStringLiteral("broken"), QStringLiteral("not a color")},
                                                   {QStringLiteral("named"), QStringLiteral("#102030")},
                                                   // The mode of the store's map: the snapshot has it as `dark`.
                                                   {QStringLiteral("dark"), true},
                                                   {QStringLiteral("count"), 7},
                                                   {QString(), QColor(Qt::blue)}});
        QCOMPARE(roles.keys(), (QStringList{QStringLiteral("named"), QStringLiteral("primary")}));
        QCOMPARE(roles.value(QStringLiteral("named")), QColor(0x10, 0x20, 0x30));

        AppearanceSource s = source(true, Qt::red);
        s.focusStop = 9;
        QCOMPARE(Appearance::snapshotOf(s).focusStop, 3);
        s.focusStop = -7;
        QCOMPARE(Appearance::snapshotOf(s).focusStop, -1);
    }

    void aPreviewStepIsNotPublishedAndApplyIs()
    {
        // Outside a transaction: at once.
        auto published = Appearance::nextSnapshot(std::nullopt, source(true, Qt::red));
        QVERIFY(published);
        QCOMPARE(published->roles.value(QStringLiteral("primary")), QColor(Qt::red));

        // A transaction opens, with no change: still what is saved.
        AppearanceSource editing = source(true, Qt::red);
        editing.editing = true;
        QCOMPARE(Appearance::nextSnapshot(published, editing), published);

        // A step of the preview: the published colors stay.
        AppearanceSource step = source(false, Qt::green);
        step.editing = true;
        step.dirty = true;
        step.focusStop = 0;
        QCOMPARE(Appearance::nextSnapshot(published, step), published);

        // Apply: the draft is saved, the transaction is still open.
        step.dirty = false;
        const auto applied = Appearance::nextSnapshot(published, step);
        QVERIFY(applied);
        QVERIFY(!applied->dark);
        QCOMPARE(applied->focusStop, 0);
        QCOMPARE(applied->roles.value(QStringLiteral("primary")), QColor(Qt::green));

        // With nothing published before, a preview publishes nothing.
        step.dirty = true;
        QVERIFY(!Appearance::nextSnapshot(std::nullopt, step));
    }

    void followSystemIsLiveAlsoInsideAPreview()
    {
        const auto published = Appearance::nextSnapshot(std::nullopt, source(true, Qt::red));
        AppearanceSource step = source(false, Qt::green);
        step.editing = true;
        step.dirty = true;
        step.followsSystem = true;
        const auto next = Appearance::nextSnapshot(published, step);
        QVERIFY(next);
        QVERIFY(next->followsSystem);
        QVERIFY(next->followIsDraft);
        // The colors are still the saved ones.
        QVERIFY(next->dark);
        QCOMPARE(next->roles, published->roles);

        // A second step keeps the mark, a step back takes it off, and Apply
        // makes the choice the saved one.
        QVERIFY(Appearance::nextSnapshot(next, step)->followIsDraft);
        step.followsSystem = false;
        const auto back = Appearance::nextSnapshot(next, step);
        QVERIFY(!back->followsSystem);
        QVERIFY(!back->followIsDraft);
        step.followsSystem = true;
        step.dirty = false;
        const auto applied = Appearance::nextSnapshot(Appearance::nextSnapshot(back, step), step);
        QVERIFY(applied->followsSystem);
        QVERIFY(!applied->followIsDraft);
    }

    // The feed over a real appearance store that keeps its settings in memory.
    void theFeedPublishesWhatTheStoreSaves()
    {
        AppearanceStore store{QString()};
        AppearancePublisher publisher;
        AppearanceFeed feed(&store, &publisher);
        QVERIFY(publisher.snapshot());
        const auto first = *publisher.snapshot();
        QVERIFY(first.dark);
        QVERIFY(first.roles.contains(QStringLiteral("primary")));
        QVERIFY(first.roles.contains(QStringLiteral("background")));
        QVERIFY(first.roles.contains(QStringLiteral("brand_stop_3")));
        QCOMPARE(first.focusStop, -1);
        // Every role of the store but its `dark` key, which is the mode.
        QVERIFY(store.roles().contains(QStringLiteral("dark")));
        QVERIFY(!first.roles.contains(QStringLiteral("dark")));
        QCOMPARE(first.roles.size(), store.roles().size() - 1);

        QSignalSpy changes(&publisher, &AppearancePublisher::changed);
        // Outside the picker: at once.
        QVERIFY(store.setValue(QStringLiteral("focusStop"), 1));
        QCOMPARE(changes.size(), 1);
        QCOMPARE(publisher.snapshot()->focusStop, 1);

        // In the picker: a step is not published, Apply is, in one change.
        QVERIFY(store.beginPreview());
        QCOMPARE(changes.size(), 1);
        QVERIFY(store.setValue(QStringLiteral("colorMode"), QStringLiteral("light")));
        QVERIFY(store.setValue(QStringLiteral("focusStop"), 3));
        QVERIFY(store.dirty());
        QCOMPARE(changes.size(), 1);
        QVERIFY(publisher.snapshot()->dark);
        QVERIFY(store.applyPreview());
        QCOMPARE(changes.size(), 2);
        QVERIFY(!publisher.snapshot()->dark);
        QCOMPARE(publisher.snapshot()->focusStop, 3);
        QVERIFY(publisher.snapshot()->roles != first.roles);

        // Revert of a second draft: nothing is published.
        QVERIFY(store.setValue(QStringLiteral("focusStop"), 0));
        store.revertPreview();
        store.endPreview();
        QCOMPARE(changes.size(), 2);
        QCOMPARE(publisher.snapshot()->focusStop, 3);

        // A value that the app derives in the background (here a wallpaper
        // palette from PaletteGenerator) in an open preview with no change of
        // the user: it is in the draft only, so it is not published. It is for
        // the saved wallpaper, so the end of the preview keeps it as saved
        // (AppearanceStore keeps the derived values of the saved wallpaper),
        // and the feed publishes it once, with the saved roles.
        {
            QTemporaryDir dir;
            QImage image(8, 8, QImage::Format_RGB32);
            image.fill(Qt::darkCyan);
            const QString picture = dir.filePath(QStringLiteral("w.png"));
            QVERIFY(image.save(picture));
            QVERIFY(store.setValue(QStringLiteral("palette"), QStringLiteral("wallpaper")));
            QVERIFY(store.setWallpaper(picture, QString(), QStringLiteral("fill")));
            const auto saved = *publisher.snapshot();
            const int before = changes.size();
            QVERIFY(store.beginPreview());
            QVERIFY(!store.dirty());
            QVERIFY(store.setValue(QStringLiteral("wallpaperPalette"), wallpaperPalette(picture)));
            QVERIFY(!store.dirty());
            QVERIFY(Appearance::colorRoles(store.roles()) != saved.roles);
            QCOMPARE(*publisher.snapshot(), saved);
            QCOMPARE(changes.size(), before);
            store.endPreview();
            QCOMPARE(store.values().value(QStringLiteral("wallpaperPalette")).toMap(), wallpaperPalette(picture));
            QCOMPARE(changes.size(), before + 1);
            QCOMPARE(publisher.snapshot()->roles, Appearance::colorRoles(store.roles()));
            QVERIFY(publisher.snapshot()->roles != saved.roles);
        }

        // stop() withdraws, and the store no longer reaches the publisher.
        const int published = changes.size();
        feed.stop();
        QCOMPARE(changes.size(), published + 1);
        QVERIFY(!publisher.snapshot());
        QVERIFY(store.setValue(QStringLiteral("focusStop"), 2));
        QCOMPARE(changes.size(), published + 1);
    }

    void theFeedPublishesTheFontInUseAndTheRestOfTheLook()
    {
        AppearanceStore store{QString()};
        AppearancePublisher publisher;
        QString bundled = QStringLiteral("Bundled Sans");
        AppearanceFeed feed(&store, &publisher, [&bundled](const QString& selected) {
            return selected == QLatin1String("Installed Sans") ? selected : bundled;
        });
        const auto wire = [&publisher] {
            return Appearance::toJson(*publisher.snapshot());
        };
        QCOMPARE(wire().value(QStringLiteral("uiFont")).toString(), bundled);
        QCOMPARE(wire().value(QStringLiteral("textScale")).toInt(), 100);
        QCOMPARE(wire().value(QStringLiteral("cornerRadius")).toInt(), 18);
        QCOMPARE(wire().value(QStringLiteral("density")).toString(), QStringLiteral("comfortable"));
        QVERIFY(wire().value(QStringLiteral("animations")).toBool());

        QVERIFY(store.setValue(QStringLiteral("uiFont"), QStringLiteral("Installed Sans")));
        QCOMPARE(wire().value(QStringLiteral("uiFont")).toString(), QStringLiteral("Installed Sans"));
        QVERIFY(store.setValue(QStringLiteral("uiFont"), QStringLiteral("Missing Sans")));
        QCOMPARE(wire().value(QStringLiteral("uiFont")).toString(), bundled);

        // A preview is not published, and Apply is, in one change.
        QSignalSpy changes(&publisher, &AppearancePublisher::changed);
        QVERIFY(store.beginPreview());
        QVERIFY(store.setValue(QStringLiteral("uiFont"), QStringLiteral("Installed Sans")));
        QVERIFY(store.setValue(QStringLiteral("textScale"), 115));
        QVERIFY(store.setValue(QStringLiteral("radius"), 8));
        QVERIFY(store.setValue(QStringLiteral("density"), QStringLiteral("compact")));
        QVERIFY(store.setValue(QStringLiteral("motion"), false));
        QCOMPARE(changes.size(), 0);
        QVERIFY(store.applyPreview());
        store.endPreview();
        QCOMPARE(changes.size(), 1);
        QCOMPARE(wire().value(QStringLiteral("uiFont")).toString(), QStringLiteral("Installed Sans"));
        QCOMPARE(wire().value(QStringLiteral("textScale")).toInt(), 115);
        QCOMPARE(wire().value(QStringLiteral("cornerRadius")).toInt(), 8);
        QCOMPARE(wire().value(QStringLiteral("density")).toString(), QStringLiteral("compact"));
        QVERIFY(!wire().value(QStringLiteral("animations")).toBool());

        // A font that the program adds or removes changes the family in use.
        QVERIFY(store.setValue(QStringLiteral("uiFont"), QStringLiteral("Missing Sans")));
        bundled = QStringLiteral("Other Sans");
        Q_EMIT qGuiApp->fontDatabaseChanged();
        QTRY_COMPARE(wire().value(QStringLiteral("uiFont")).toString(), bundled);
        // One that is still queued when the shell ends publishes nothing.
        Q_EMIT qGuiApp->fontDatabaseChanged();
        feed.stop();
        QCoreApplication::processEvents();
        QVERIFY(!publisher.snapshot());
    }

    void theTargetAnswersOnBothSocketsAndSendsEachChangeOnce()
    {
        QTemporaryDir dir;
        AppearancePublisher publisher;
        publisher.publish(Appearance::snapshotOf(source(true, QColor(0x33, 0x66, 0x99))));
        AppearanceIpcTarget target(&publisher);
        IpcRouter shell;
        IpcRouter appearance;
        QVERIFY(target.attach(&shell));
        QVERIFY(target.attach(&appearance));
        QVERIFY(!target.attach(&appearance));
        QVERIFY(shell.start(dir.filePath(QStringLiteral("shell.sock"))));
        QVERIFY(appearance.start(dir.filePath(QStringLiteral("appearance.sock"))));
        // The appearance socket has this target and no other.
        QCOMPARE(appearance.listTargets(), QStringList{QStringLiteral("appearance")});

        Client app(appearance.socketPath());
        Client ctl(shell.socketPath());
        QVERIFY(app.subscribe());
        QVERIFY(ctl.subscribe());

        const QJsonObject first = app.get();
        QCOMPARE(first, Appearance::toJson(*publisher.snapshot()));
        QCOMPARE(ctl.get(), first);
        QCOMPARE(first.value(QStringLiteral("roles")).toObject().value(QStringLiteral("primary")).toString(),
                 QStringLiteral("#ff336699"));

        // A change: one event on each socket, with the payload of get().
        publisher.publish(Appearance::snapshotOf(source(false, QColor(0x99, 0x66, 0x33))));
        QTRY_COMPARE(app.events.size(), 1);
        QTRY_COMPARE(ctl.events.size(), 1);
        QCOMPARE(app.events.at(0).value(QStringLiteral("mode")).toString(), QStringLiteral("light"));
        QCOMPARE(app.events.at(0), app.get());
        QCOMPARE(ctl.events.at(0), app.events.at(0));

        // A change that is not on the wire sends nothing: get() is the
        // sentinel that every earlier event has arrived.
        auto follows = *publisher.snapshot();
        follows.followsSystem = true;
        publisher.publish(follows);
        QCOMPARE(app.get(), app.events.at(0));
        QCOMPARE(app.events.size(), 1);

        // The withdrawal of a clean shutdown: an empty object.
        publisher.withdraw();
        QTRY_COMPARE(app.events.size(), 2);
        QVERIFY(app.events.at(1).isEmpty());
        QVERIFY(app.get().isEmpty());
        QTRY_COMPARE(ctl.events.size(), 2);

        // The schema names the call and the event, for lambentctl.
        const auto schema = shell.schemaFor(QStringLiteral("appearance"));
        const QByteArray text = QJsonDocument(schema).toJson();
        QVERIFY2(text.contains("\"get\""), text.constData());
        QVERIFY2(text.contains("\"changed\""), text.constData());
    }

    void nothingPublishedAnswersAnEmptyObject()
    {
        QTemporaryDir dir;
        AppearancePublisher publisher;
        AppearanceIpcTarget target(&publisher);
        IpcRouter router;
        QVERIFY(target.attach(&router));
        QVERIFY(router.start(dir.filePath(QStringLiteral("a.sock"))));
        Client app(router.socketPath());
        QVERIFY(app.get().isEmpty());
    }

    // The readers take only an absolute path: the shell binds no socket at a
    // relative name, where no reader would look.
    void theSocketPathIsAbsoluteOrNone()
    {
        const QByteArray before = qgetenv("PHOSPHOR_APPEARANCE_SOCKET");
        const bool had = qEnvironmentVariableIsSet("PHOSPHOR_APPEARANCE_SOCKET");
        const auto restore = qScopeGuard([&] {
            if (had) {
                qputenv("PHOSPHOR_APPEARANCE_SOCKET", before);
            } else {
                qunsetenv("PHOSPHOR_APPEARANCE_SOCKET");
            }
        });
        qputenv("PHOSPHOR_APPEARANCE_SOCKET", "relative.sock");
        QCOMPARE(PhosphorShellApp::AppearanceIpcTarget::socketPath(), QString());
        qputenv("PHOSPHOR_APPEARANCE_SOCKET", "/run/user/0/test-appearance.sock");
        QCOMPARE(PhosphorShellApp::AppearanceIpcTarget::socketPath(),
                 QStringLiteral("/run/user/0/test-appearance.sock"));
    }

    void aTargetThatGoesAwayLeavesTheRouters()
    {
        QTemporaryDir dir;
        AppearancePublisher publisher;
        IpcRouter router;
        {
            AppearanceIpcTarget target(&publisher);
            QVERIFY(target.attach(&router));
            QCOMPARE(router.listTargets(), QStringList{QStringLiteral("appearance")});
        }
        QVERIFY(router.listTargets().isEmpty());
    }
};

QTEST_MAIN(TestAppearanceIpc)
#include "test_appearance_ipc.moc"
