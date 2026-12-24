// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PickerController.h"
#include "version.h"

#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorServiceSni/QmlRegistration.h>
#include <PhosphorShell/PanelWindow.h>
#include <PhosphorShell/QmlRegistration.h>
#include <PhosphorShell/ScreenModel.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QLockFile>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScreen>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using PhosphorShellApp::PickerController;
using PhosphorTheme::AppearanceStore;

namespace {
QQuickItem* itemNamed(QQuickItem* root, const QString& name)
{
    if (root->objectName() == name)
        return root;
    for (QQuickItem* child : root->childItems()) {
        if (QQuickItem* found = itemNamed(child, name))
            return found;
    }
    return nullptr;
}
} // namespace

class EntryScreens : public PhosphorLayer::IScreenProvider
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

class EntryShell : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractListModel* screens MEMBER screens CONSTANT)
public:
    QAbstractListModel* screens = nullptr;
};

class RecordedEffects : public QObject
{
    Q_OBJECT
public:
    QHash<QQuickItem*, QRect> regions;
    QHash<QQuickItem*, qreal> radii;
    Q_INVOKABLE bool setBlurBehind(QQuickItem* item, const QRect& region, const QRect&, qreal radius)
    {
        regions[item] = region;
        radii[item] = radius;
        return true;
    }
};

// What the IPC target reads of the appearance that the shell publishes.
class PublishedStub : public QObject
{
    Q_OBJECT
public:
    Q_INVOKABLE QVariantMap get() const
    {
        return {};
    }
Q_SIGNALS:
    void changed(const QVariantMap& appearance);
};

class TestShellAppearanceEntry : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase()
    {
        // Where main.cpp puts the shell's appearance, under the test's own
        // config home.
        PhosphorPaths::setAppDirectoryName(Lambent::APP_DIRECTORY_NAME);
        AppearanceStore::setSingletonPath(PhosphorPaths::appConfigDir() + QStringLiteral("/appearance.json"));
        PhosphorShellPicker::AppearanceLibrary::setSingletonDirectory(PhosphorPaths::appDataDir()
                                                                      + QStringLiteral("/appearance"));
        PhosphorShell::registerQmlTypes();
        // The preview of the bar shows the tray.
        PhosphorServiceSni::registerQmlTypes();
        QVERIFY(QGuiApplication::screens().size() >= 2);
        for (const auto* screen : QGuiApplication::screens())
            QVERIFY(!screen->name().isEmpty());
    }
    void cleanup()
    {
        auto* store = AppearanceStore::create(nullptr, nullptr);
        store->endPreview();
        QVERIFY(store->setValues(AppearanceStore::defaults()));
    }
    void unavailableOutputReportsFailure()
    {
        EntryScreens screens;
        screens.outputs.clear();
        PickerController controller(&screens);
        QSignalSpy failures(&controller, &PickerController::openingFailed);
        QVERIFY(!controller.show());
        QVERIFY(!controller.toggle());
        QCOMPARE(failures.size(), 2);
        QVERIFY(!failures.first().first().toString().isEmpty());
        QVERIFY(controller.openScreen().isEmpty());
        QVERIFY(!AppearanceStore::create(nullptr, nullptr)->editing());
    }
    // apply() saves a preview. With no preview it does nothing: the store
    // would write its file again, and report a save that nobody made.
    void applyOutsideAPreviewDoesNothing()
    {
        EntryScreens screens;
        PickerController controller(&screens);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(!store->editing());
        QFile::remove(AppearanceStore::singletonPath());
        QSignalSpy changes(store, &AppearanceStore::changed);
        QVERIFY(!controller.apply(true));
        QVERIFY(!controller.apply(false));
        QCOMPARE(changes.size(), 0);
        QVERIFY(!QFile::exists(AppearanceStore::singletonPath()));

        QVERIFY(controller.show(screens.primary()->name()));
        QVERIFY(store->setValue(QStringLiteral("focusStop"), 2));
        QVERIFY(controller.apply(true));
        QVERIFY(!store->editing());
        QVERIFY(QFile::exists(AppearanceStore::singletonPath()));
        QCOMPARE(store->values().value(QStringLiteral("focusStop")).toInt(), 2);
    }
    void lockedPreviewReportsFailureThenRecovers()
    {
        const auto path = AppearanceStore::singletonPath() + QStringLiteral(".preview.lock");
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        QLockFile competitor(path);
        QVERIFY(competitor.tryLock());
        EntryScreens screens;
        PickerController controller(&screens);
        QSignalSpy failures(&controller, &PickerController::openingFailed);
        QVERIFY(!controller.show(screens.primary()->name()));
        QCOMPARE(failures.size(), 1);
        QCOMPARE(failures.first().first().toString(), AppearanceStore::create(nullptr, nullptr)->error());
        QVERIFY(!failures.first().first().toString().isEmpty());
        QVERIFY(controller.openScreen().isEmpty());
        QVERIFY(!AppearanceStore::create(nullptr, nullptr)->editing());
        competitor.unlock();
        QVERIFY(controller.show(screens.primary()->name()));
        QCOMPARE(controller.openScreen(), screens.primary()->name());
        QVERIFY(AppearanceStore::create(nullptr, nullptr)->editing());
        controller.discard();
        QVERIFY(controller.openScreen().isEmpty());
    }
    void repeatedOpenAndOutputTransferKeepThePreviewTransaction()
    {
        EntryScreens screens;
        PickerController controller(&screens);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(controller.show(screens.outputs.first()->name()));
        const auto saved = store->values();
        const int changedRadius = saved.value(QStringLiteral("radius")).toInt() == 23 ? 24 : 23;
        QVERIFY(store->setValue(QStringLiteral("radius"), changedRadius));
        QVERIFY(controller.show(screens.outputs.first()->name()));
        QVERIFY(controller.toggle(screens.outputs.last()->name()));
        QCOMPARE(controller.openScreen(), screens.outputs.last()->name());
        QCOMPARE(store->values().value(QStringLiteral("radius")).toInt(), changedRadius);
        QVERIFY(controller.toggle(screens.outputs.last()->name()));
        QVERIFY(controller.closePending());
        controller.keepEditing();
        controller.discard();
        QCOMPARE(store->values(), saved);
        QVERIFY(!store->editing());
        QVERIFY(controller.openScreen().isEmpty());
    }
    void cleanStatusNavigationClosesPreviewBeforeOpeningThePanel()
    {
        EntryScreens screens;
        PickerController controller(&screens);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        const QString screenName = screens.outputs.last()->name();
        QVERIFY(controller.show(screenName));
        QVERIFY(controller.setProperty("desktopPreview", true));
        QSignalSpy navigation(&controller, &PickerController::panelRequested);
        bool closedBeforeNavigation = false;
        connect(&controller, &PickerController::panelRequested, this, [&] {
            closedBeforeNavigation = !store->editing() && controller.openScreen().isEmpty();
        });
        controller.requestPanel(QStringLiteral("status-icons"));
        QCOMPARE(navigation.size(), 1);
        QCOMPARE(navigation.first(), QVariantList({QStringLiteral("status-icons"), screenName}));
        QVERIFY(closedBeforeNavigation);
        QVERIFY(!controller.property("desktopPreview").toBool());
        QVERIFY(!controller.closePending());
    }
    void dirtyStatusNavigationWaitsForPreviewResolution_data()
    {
        QTest::addColumn<bool>("apply");
        QTest::newRow("apply") << true;
        QTest::newRow("discard") << false;
    }
    void dirtyStatusNavigationWaitsForPreviewResolution()
    {
        QFETCH(bool, apply);
        EntryScreens screens;
        PickerController controller(&screens);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        const QString screenName = screens.outputs.last()->name();
        QVERIFY(controller.show(screenName));
        const auto saved = store->values();
        const int radius = saved.value(QStringLiteral("radius")).toInt() == 23 ? 24 : 23;
        QVERIFY(store->setValue(QStringLiteral("radius"), radius));
        QSignalSpy navigation(&controller, &PickerController::panelRequested);
        controller.requestPanel(QStringLiteral("status-icons"));
        QCOMPARE(navigation.size(), 0);
        QVERIFY(controller.closePending());
        QVERIFY(store->editing());
        QCOMPARE(controller.openScreen(), screenName);
        if (apply)
            QVERIFY(controller.apply(true));
        else
            controller.discard();
        QCOMPARE(navigation.size(), 1);
        QCOMPARE(navigation.first(), QVariantList({QStringLiteral("status-icons"), screenName}));
        QCOMPARE(store->values().value(QStringLiteral("radius")).toInt(),
                 apply ? radius : saved.value(QStringLiteral("radius")).toInt());
        QVERIFY(!store->editing());
        QVERIFY(!controller.closePending());
        QVERIFY(controller.openScreen().isEmpty());
    }
    void keepEditingCancelsStatusNavigation()
    {
        EntryScreens screens;
        PickerController controller(&screens);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(controller.show());
        QVERIFY(store->setValue(QStringLiteral("radius"), 23));
        QSignalSpy navigation(&controller, &PickerController::panelRequested);
        controller.requestPanel(QStringLiteral("status-icons"));
        QVERIFY(controller.closePending());
        controller.keepEditing();
        QVERIFY(!controller.closePending());
        QVERIFY(store->editing());
        QVERIFY(store->dirty());
        QCOMPARE(store->values().value(QStringLiteral("radius")).toInt(), 23);
        QVERIFY(controller.apply(true));
        QCOMPARE(navigation.size(), 0);
        QVERIFY(!store->editing());
    }
    void invalidStatusNavigationLeavesThePreviewOpen()
    {
        EntryScreens screens;
        PickerController controller(&screens);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QSignalSpy navigation(&controller, &PickerController::panelRequested);
        controller.requestPanel(QStringLiteral("status-icons"));
        QCOMPARE(navigation.size(), 0);
        QVERIFY(controller.show());
        controller.requestPanel(QStringLiteral("unknown-panel"));
        QVERIFY(store->editing());
        QVERIFY(!controller.openScreen().isEmpty());
        QVERIFY(!controller.closePending());
        QCOMPARE(navigation.size(), 0);
        controller.discard();
        QCOMPARE(navigation.size(), 0);
    }
    // The status chip shows do not disturb when the bar has no bell, so the preview tells it where the
    // bell is, as the bar does.
    void thePreviewTellsThePlaceOfTheBell()
    {
        QQmlEngine engine;
        QQmlComponent registryComponent(&engine);
        registryComponent.setData(R"(
            import QtQuick
            QtObject {
                id: registry
                property Component status: Item {
                    objectName: "statusChip"
                    property string bell: "shown"
                    implicitWidth: 30
                    implicitHeight: 30
                }
                property Component other: Item { implicitWidth: 100; implicitHeight: 30 }
                function createPreviewWidget(id: string, parent: Item): Item {
                    return (id === "controlcenter" ? status : other).createObject(parent);
                }
            }
        )",
                                  QUrl());
        std::unique_ptr<QObject> registry(registryComponent.create());
        QVERIFY2(registry, qPrintable(registryComponent.errorString()));
        engine.rootContext()->setContextProperty(QStringLiteral("BarRegistry"), registry.get());
        auto* store = AppearanceStore::create(nullptr, nullptr);
        const auto setBar = [store](const QVariantList& left) {
            QVariantList status;
            status.append(QVariant(QVariantList{QStringLiteral("controlcenter")}));
            return store->setValue(QStringLiteral("barLayout"),
                                   QVariantMap{{QStringLiteral("left"), left},
                                               {QStringLiteral("center"), QVariantList{}},
                                               {QStringLiteral("right"), status}});
        };
        QVariantList bellGroups;
        bellGroups.append(QVariant(QVariantList{QStringLiteral("notification")}));
        QVERIFY(setBar(bellGroups));
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/AppearanceBarPreview.qml")));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* preview = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(preview);
        QQuickWindow window;
        window.resize(1000, 100);
        preview->setParentItem(window.contentItem());
        preview->setSize(QSizeF(1000, 40));
        window.show();
        const auto bell = [preview] {
            const auto* chip = itemNamed(preview, QStringLiteral("statusChip"));
            return chip ? chip->property("bell").toString() : QString();
        };
        QTRY_COMPARE(bell(), QStringLiteral("shown"));
        preview->setWidth(200);
        QTRY_COMPARE(bell(), QStringLiteral("crowded"));
        preview->setWidth(1000);
        QTRY_COMPARE(bell(), QStringLiteral("shown"));
        QVERIFY(setBar({}));
        QTRY_COMPARE(bell(), QStringLiteral("none"));
    }
    void overlayReleasesInputAndTracksTheVisibleMaterial()
    {
        EntryScreens screens;
        PhosphorShell::ScreenModel model(&screens);
        EntryShell shell;
        shell.screens = &model;
        PickerController controller(&screens);
        RecordedEffects effects;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("PhosphorShell"), &shell);
        engine.rootContext()->setContextProperty(QStringLiteral("PickerRegistry"), &controller);
        engine.rootContext()->setContextProperty(QStringLiteral("WindowGap"),
                                                 QVariantMap{{QStringLiteral("available"), true}});
        engine.rootContext()->setContextProperty(QStringLiteral("ColorMode"),
                                                 QVariantMap{{QStringLiteral("mode"), QStringLiteral("dark")},
                                                             {QStringLiteral("systemAvailable"), false},
                                                             {QStringLiteral("error"), QString()}});
        engine.rootContext()->setContextProperty(QStringLiteral("ShellEffects"), &effects);
        engine.rootContext()->setContextProperty(QStringLiteral("BarRegistry"),
                                                 QVariantMap{{QStringLiteral("factoryIds"), QStringList{}}});
        engine.rootContext()->setContextProperty(
            QStringLiteral("ShellChrome"),
            QVariantMap{{QStringLiteral("decorationComponent"), QVariant::fromValue<QObject*>(nullptr)}});
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/AppearanceSurfaces.qml")));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        const auto panels = object->findChildren<PhosphorShell::PanelWindow*>();
        QCOMPARE(panels.size(), 2);
        auto* surface = panels.first();
        for (auto* panel : panels)
            QCOMPARE(panel->keyboardFocus(), PhosphorShell::PanelWindow::None);
        QQuickWindow window;
        window.resize(1000, 800);
        surface->setParentItem(window.contentItem());
        surface->setPosition(QPointF(20, 30));
        surface->setSize(QSizeF(800, 600));
        window.show();
        QVERIFY(controller.show(surface->screen()->name()));
        QCOMPARE(surface->keyboardFocus(), PhosphorShell::PanelWindow::OnDemand);
        auto* workspace = surface->findChild<QQuickItem*>(QStringLiteral("appearanceWorkspaceHost"));
        auto* actions = surface->findChild<QQuickItem*>(QStringLiteral("appearancePreviewActions"));
        QVERIFY(workspace);
        QVERIFY(actions);
        const auto materialRect = [](QQuickItem* item) {
            return item->mapRectToItem(nullptr, QRectF(0, 0, item->width(), item->height())).toRect();
        };
        QTRY_COMPARE(effects.regions.value(surface), materialRect(workspace));
        QVERIFY(effects.regions.value(surface).width() < surface->width());
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(store->setValue(QStringLiteral("radius"), 27));
        QTRY_COMPARE(effects.radii.value(surface), 27.0);
        // The Bar page shows the bar of the shell.
        controller.setProperty("page", QStringLiteral("bar"));
        QTRY_VERIFY(itemNamed(workspace, QStringLiteral("previewLeft")));
        controller.setProperty("page", QStringLiteral("wallpaper"));
        controller.setProperty("desktopPreview", true);
        QTRY_COMPARE(effects.regions.value(surface), materialRect(actions));
        QVERIFY(effects.regions.value(surface).height() < 100);
        // The keyboard goes to the buttons of the preview, and back to the window.
        QTRY_VERIFY(window.activeFocusItem() && actions->isAncestorOf(window.activeFocusItem()));
        // Also after the lock screen, which takes the surface away.
        object->setProperty("locked", true);
        object->setProperty("locked", false);
        QTRY_VERIFY(itemNamed(workspace, QStringLiteral("appearanceNav")));
        QTest::qWait(50);
        QVERIFY(window.activeFocusItem() && actions->isAncestorOf(window.activeFocusItem()));
        // An apply turns its button off. The keyboard stays on the preview.
        auto* apply = itemNamed(actions, QStringLiteral("applyInPreview"));
        QVERIFY(apply);
        QTRY_VERIFY(apply->isEnabled());
        apply->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(&window, Qt::Key_Space);
        QTRY_VERIFY(!apply->isEnabled());
        QVERIFY(window.activeFocusItem() && actions->isAncestorOf(window.activeFocusItem()));
        controller.setProperty("desktopPreview", false);
        QTRY_VERIFY(window.activeFocusItem() && workspace->isAncestorOf(window.activeFocusItem()));
        surface->setWidth(900);
        QTRY_COMPARE(effects.regions.value(surface), materialRect(workspace));
        QVERIFY(store->setValue(QStringLiteral("material"), QStringLiteral("solid")));
        QTRY_VERIFY(effects.regions.value(surface).isEmpty());
        QVERIFY(store->setValue(QStringLiteral("material"), QStringLiteral("glass")));
        QTRY_COMPARE(effects.regions.value(surface), materialRect(workspace));
        object->setProperty("locked", true);
        QCOMPARE(surface->keyboardFocus(), PhosphorShell::PanelWindow::None);
        QTRY_VERIFY(effects.regions.value(surface).isEmpty());
        object->setProperty("locked", false);
        QCOMPARE(surface->keyboardFocus(), PhosphorShell::PanelWindow::OnDemand);
        controller.discard();
        QCOMPARE(surface->keyboardFocus(), PhosphorShell::PanelWindow::None);
        QTRY_VERIFY(effects.regions.value(surface).isEmpty());
        // A queued activation from show() must not revive a just-closed overlay.
        QVERIFY(controller.show(surface->screen()->name()));
        controller.hide();
        QCoreApplication::processEvents();
        QCOMPARE(surface->keyboardFocus(), PhosphorShell::PanelWindow::None);
        QVERIFY(effects.regions.value(surface).isEmpty());
        surface->setParentItem(nullptr);
    }
    // To open Appearance and to close it changes nothing: the desktop keeps
    // the wallpaper that the shell draws, and no file appears.
    void openingAppearanceChangesNoSetting()
    {
        EntryScreens screens;
        PickerController controller(&screens);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(store->setValue(QStringLiteral("wallpapers"), QVariantMap{}));
        const auto before = store->values();
        const QString file = AppearanceStore::singletonPath();
        QFile::remove(file);
        QVERIFY(controller.show());
        auto* library = PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr);
        // The Wallpaper page scans the pictures when it opens.
        library->rescan();
        QTRY_VERIFY(!library->busy());
        QVERIFY(!library->wallpapers().isEmpty());
        QVERIFY(!store->dirty());
        QCOMPARE(store->values(), before);
        controller.hide();
        QVERIFY(controller.openScreen().isEmpty());
        QCOMPARE(store->values(), before);
        QVERIFY(!QFile::exists(file));
    }
    // The map of the screens needs the place of each screen.
    void eachScreenHasItsPlace()
    {
        EntryScreens screens;
        PickerController controller(&screens);
        const auto entries = controller.screens();
        QCOMPARE(entries.size(), 2);
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto entry = entries.at(i).toMap();
            QCOMPARE(QRect(entry.value(QStringLiteral("x")).toInt(), entry.value(QStringLiteral("y")).toInt(),
                           entry.value(QStringLiteral("width")).toInt(), entry.value(QStringLiteral("height")).toInt()),
                     screens.outputs.at(i)->geometry());
        }
    }
    // The default wallpaper is a picture with nothing on it, for each palette.
    void theDefaultWallpaperIsAPictureForEachPalette()
    {
        auto* store = AppearanceStore::create(nullptr, nullptr);
        const auto before = store->values();
        const auto restore = qScopeGuard([store, before] {
            store->setValues(before);
        });
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/DefaultWallpaper.qml")));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* image = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(image);
        QVERIFY(image->childItems().isEmpty());
        const auto ready = [&] {
            return image->property("status").toInt() == 1; // Image.Ready
        };
        for (const auto& palette : {QStringLiteral("spectrum"), QStringLiteral("wallpaper"), QStringLiteral("ember")}) {
            QVERIFY(store->setValue(QStringLiteral("palette"), palette));
            QTRY_VERIFY2(ready(), qPrintable(palette));
        }
        QVERIFY(store->setLibraryPalette(QStringLiteral("Evening"),
                                         {{QStringLiteral("surface"), QStringLiteral("#181b29")},
                                          {QStringLiteral("primary"), QStringLiteral("#e6a361")}}));
        QTRY_VERIFY(ready());
    }
    // The `appearance.wallpaper` command of the shell socket sets the
    // wallpaper as the picker does, with the colors of the image. The old
    // command kept the colors of the previous wallpaper, so a shell that
    // follows the wallpaper took the wrong hue.
    void ipcWallpaperBringsTheColorsOfTheImage()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("red.png"));
        QImage red(64, 64, QImage::Format_RGB32);
        red.fill(QColor(0xc0, 0x30, 0x30));
        QVERIFY(red.save(path));
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(store->setValue(QStringLiteral("wallpaperColors"),
                                QVariantList{QStringLiteral("#41d4e8"), QStringLiteral("#6e9cfd"),
                                             QStringLiteral("#b68aee"), QStringLiteral("#f390b3")}));
        EntryScreens screens;
        PickerController controller(&screens);
        PublishedStub published;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("PickerRegistry"), &controller);
        engine.rootContext()->setContextProperty(QStringLiteral("PublishedAppearance"), &published);
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/AppearanceIpc.qml")));
        std::unique_ptr<QObject> target(component.create());
        QVERIFY2(target, qPrintable(component.errorString()));

        bool accepted = false;
        QVERIFY(
            QMetaObject::invokeMethod(target.get(), "wallpaper", Q_RETURN_ARG(bool, accepted), Q_ARG(QString, path)));
        QVERIFY(accepted);
        QTRY_COMPARE(store->values()
                         .value(QStringLiteral("wallpapers"))
                         .toMap()
                         .value(QString())
                         .toMap()
                         .value(QStringLiteral("path"))
                         .toString(),
                     path);
        const auto colors = store->values().value(QStringLiteral("wallpaperColors")).toList();
        QVERIFY(!colors.isEmpty());
        QCOMPARE(QColor(colors.first().toString()).hue(), QColor(0xc0, 0x30, 0x30).hue());

        // A file that is no image fails at once, and the wallpaper stays.
        QVERIFY(QMetaObject::invokeMethod(target.get(), "wallpaper", Q_RETURN_ARG(bool, accepted),
                                          Q_ARG(QString, dir.filePath(QStringLiteral("missing.png")))));
        QVERIFY(!accepted);
        // The reply of the command carries this error.
        QVERIFY(!PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr)->error().isEmpty());
        QTest::qWait(50);
        QCOMPARE(store->values()
                     .value(QStringLiteral("wallpapers"))
                     .toMap()
                     .value(QString())
                     .toMap()
                     .value(QStringLiteral("path"))
                     .toString(),
                 path);

        // In a preview, an apply before the wallpaper lands is refused: the
        // end of the preview would drop the wallpaper. After it lands, the
        // apply saves it.
        const QString second = dir.filePath(QStringLiteral("blue.png"));
        QImage blue(64, 64, QImage::Format_RGB32);
        blue.fill(QColor(0x30, 0x40, 0xc0));
        QVERIFY(blue.save(second));
        bool shown = false;
        QVERIFY(QMetaObject::invokeMethod(target.get(), "show", Q_RETURN_ARG(bool, shown)));
        QVERIFY(shown);
        QVERIFY(store->editing());
        QVERIFY(
            QMetaObject::invokeMethod(target.get(), "wallpaper", Q_RETURN_ARG(bool, accepted), Q_ARG(QString, second)));
        QVERIFY(accepted);
        bool applied = true;
        QVERIFY(QMetaObject::invokeMethod(target.get(), "apply", Q_RETURN_ARG(bool, applied)));
        QVERIFY(!applied);
        QVERIFY(store->editing());
        QTRY_VERIFY(!PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr)->busy());
        QVERIFY(QMetaObject::invokeMethod(target.get(), "apply", Q_RETURN_ARG(bool, applied)));
        QVERIFY(applied);
        QVERIFY(!store->editing());
        QCOMPARE(store->values()
                     .value(QStringLiteral("wallpapers"))
                     .toMap()
                     .value(QString())
                     .toMap()
                     .value(QStringLiteral("path"))
                     .toString(),
                 second);
    }
};

int main(int argc, char** argv)
{
    QTemporaryDir sandbox;
    if (!sandbox.isValid())
        return 1;
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(sandbox.filePath(QStringLiteral("config"))));
    qputenv("XDG_DATA_HOME", QFile::encodeName(sandbox.filePath(QStringLiteral("data"))));
    QGuiApplication app(argc, argv);
    TestShellAppearanceEntry test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_shell_appearance_entry.moc"
