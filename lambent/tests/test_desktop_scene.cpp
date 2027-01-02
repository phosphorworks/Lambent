// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The QML of the desktop with the real parts behind it, in a home folder of its own: the cards above the windows, and
// what the layer of a monitor shows and asks.

#include "AppStarter.h"
#include "DesktopParts.h"
#include "DesktopSettings.h"
#include "FileTypesOnly.h"
#include "SettingsPages.h"

#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorServiceFiles/QmlRegistration.h>
#include <PhosphorShell/PanelWindow.h>
#include <PhosphorShell/QmlRegistration.h>
#include <PhosphorShell/ScreenModel.h>
#include <PhosphorShellDesktop/MonitorIconsModel.h>
#include <PhosphorShellLauncher/AppsProvider.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QScopeGuard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QLocale>
#include <QMetaEnum>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <chrono>
#include <cstdio>
#include <memory>
#include <optional>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::FileClipboard;
using PhosphorShell::PanelWindow;
using PhosphorShellApp::AppStarter;
using PhosphorShellApp::DesktopNewFiles;
using PhosphorShellApp::DesktopParts;
using PhosphorShellApp::DesktopSettings;
using PhosphorShellApp::SettingsPages;
using PhosphorShellApp::FileTaskValues::Transfer;
using PhosphorShellDesktop::MonitorIconsModel;
using PhosphorShellLauncher::AppsProvider;
using PhosphorTheme::AppearanceStore;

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
        return outputs.value(0);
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

/// What the cards read of the desktop of a monitor.
class TestLayer final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool hasKeyboard MEMBER hasKeyboard CONSTANT)

public:
    bool hasKeyboard = false;
};

/// No window of a test has a blur.
class TestEffects final : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE bool setBlurBehind(QQuickItem*, const QRect&, const QRect&, qreal)
    {
        return true;
    }
};

/// The launcher of the menu of an app link.
class TestCatalog final : public QObject
{
    Q_OBJECT

public:
    QStringList pinned;
    Q_INVOKABLE bool isPinned(const QString& id) const
    {
        return pinned.contains(id);
    }
    Q_INVOKABLE void togglePinned(const QString& id)
    {
        if (!pinned.removeOne(id)) {
            pinned.append(id);
        }
    }
};

/// The file picker of the shell, with an answer of the test.
class TestChooser final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active MEMBER active NOTIFY activeChanged)
    Q_PROPERTY(QString lastOutcome MEMBER lastOutcome NOTIFY outcomeChanged)
    Q_PROPERTY(QStringList lastResultPaths MEMBER lastResultPaths NOTIFY outcomeChanged)

public:
    bool active = false;
    QString lastOutcome = QStringLiteral("none");
    QStringList lastResultPaths;
    QStringList opened;
    bool refuses = false;

    Q_INVOKABLE bool openInteractive(const QString& mode, const QString& directory, const QString& title)
    {
        opened = {mode, directory, title};
        if (refuses) {
            return false;
        }
        active = true;
        Q_EMIT activeChanged();
        return true;
    }
    void finish(const QString& outcome, const QStringList& paths)
    {
        active = false;
        lastOutcome = outcome;
        lastResultPaths = paths;
        Q_EMIT outcomeChanged();
        Q_EMIT activeChanged();
    }
    /// The picker of an app takes the place of this one, as in FileChooserPortal.
    void takeForAnApp()
    {
        active = false;
        Q_EMIT activeChanged();
        active = true;
        Q_EMIT activeChanged();
    }

Q_SIGNALS:
    void activeChanged();
    void outcomeChanged();
};

/// What the cards read of a bar.
class TestBar final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QScreen* screen MEMBER screen CONSTANT)
    Q_PROPERTY(int thickness MEMBER thickness CONSTANT)
    Q_PROPERTY(QRectF drawerRect MEMBER drawerRect NOTIFY drawerRectChanged)

public:
    QScreen* screen = nullptr;
    int thickness = 40;
    QRectF drawerRect;

Q_SIGNALS:
    void drawerRectChanged();
};

class TestDesktopScene : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_home;
    std::unique_ptr<DesktopSettings> m_settings;
    std::unique_ptr<AppStarter> m_starter;
    std::unique_ptr<AppsProvider> m_apps;
    std::unique_ptr<DesktopParts> m_parts;
    std::unique_ptr<SettingsPages> m_pages;
    TestCatalog m_catalog;
    TestChooser m_chooser;
    TestScreens m_screens;
    std::unique_ptr<PhosphorShell::ScreenModel> m_screenModel;
    TestShell m_shell;
    TestEffects m_effects;
    TestBar m_bar;
    TestLayer m_layer;
    std::unique_ptr<QQmlEngine> m_engine;
    /// The root leaves it before it goes away.
    std::unique_ptr<QQuickWindow> m_window;
    std::unique_ptr<QObject> m_root;

    void write(const QString& path, const QByteArray& content = "x")
    {
        QFile file(m_home->filePath(path));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), content.size());
    }
    [[nodiscard]] QByteArray contentOf(const QString& path) const
    {
        QFile file(m_home->filePath(path));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("no file");
    }
    [[nodiscard]] QByteArray pathOf(const QString& name) const
    {
        return QFile::encodeName(m_home->filePath(name));
    }

    /// The parts never see the folders of the user.
    void makeParts()
    {
        m_settings = std::make_unique<DesktopSettings>(m_home->filePath(u"desktop.json"_s));
        m_starter = std::make_unique<AppStarter>([](const QString&) {
            return QtFuture::makeReadyValueFuture(u"token."_s);
        });
        m_apps = std::make_unique<AppsProvider>(QStringList{m_home->filePath(u"apps"_s)}, QString(), QStringList());
        m_parts = std::make_unique<DesktopParts>(*m_settings, *m_starter, *m_apps, m_home->filePath(u"state"_s));
        // One test has the home folder of the test as its desktop folder.
        const QString folder = QDir::cleanPath(m_parts->items.files().folder());
        QVERIFY(folder == m_home->path() || folder.startsWith(m_home->path() + u'/'));
        m_parts->tasks.setShowDelay(1h);
        m_pages = std::make_unique<SettingsPages>(*m_starter, *m_apps);
        m_engine = std::make_unique<QQmlEngine>();
        // A binding that fails must not pass as its default value.
        connect(m_engine.get(), &QQmlEngine::warnings, this, [](const QList<QQmlError>& errors) {
            for (const QQmlError& error : errors) {
                QFAIL(qPrintable(error.toString()));
            }
        });
        QQmlContext& context = *m_engine->rootContext();
        context.setContextProperty(u"PhosphorShell"_s, &m_shell);
        context.setContextProperty(u"ShellEffects"_s, &m_effects);
        context.setContextProperty(u"LauncherCatalog"_s, &m_catalog);
        context.setContextProperty(u"FileChooserRegistry"_s, &m_chooser);
        context.setContextProperty(u"DesktopSettings"_s, m_settings.get());
        context.setContextProperty(u"SettingsPages"_s, m_pages.get());
        m_parts->attach(context);
    }

    void makeCards()
    {
        makeParts();
        if (QTest::currentTestFailed()) {
            return;
        }
        QQmlComponent component(m_engine.get(), QUrl(u"qrc:/qt/qml/Lambent/Shell/DesktopCards.qml"_s));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        m_root.reset(component.createWithInitialProperties(
            {{u"bars"_s, QVariantList{QVariant::fromValue<QObject*>(&m_bar)}},
             {u"layers"_s, QVariantList{QVariant::fromValue<QObject*>(&m_layer)}}}));
        QVERIFY2(m_root, qPrintable(component.errorString()));
        const auto panels = m_root->findChildren<PanelWindow*>();
        QCOMPARE(panels.size(), 2);
        for (PanelWindow* const panel : panels) {
            QCOMPARE(panel->panelLayer(), PanelWindow::LayerOverlay);
            QCOMPARE(panel->thickness(), panel->screen()->size().height());
            QVERIFY(!panel->mapped());
            panel->setSize(panel->screen()->size());
        }
    }
    [[nodiscard]] PanelWindow* panelOn(const QString& monitor) const
    {
        for (PanelWindow* const panel : m_root->findChildren<PanelWindow*>()) {
            if (panel->screen()->name() == monitor) {
                return panel;
            }
        }
        return nullptr;
    }
    [[nodiscard]] static QRectF rectOf(const QQuickItem* item)
    {
        return {item->x(), item->y(), item->width(), item->height()};
    }
    [[nodiscard]] static QList<QRectF> regionOf(const PanelWindow* panel)
    {
        QList<QRectF> region;
        for (const QVariant& area : panel->inputRegion().toList()) {
            region.append(area.toRectF());
        }
        return region;
    }
    /// A Repeater gives its items a visual parent only.
    [[nodiscard]] static QQuickItem* itemWith(QQuickItem* parent, const char* property, const QVariant& value)
    {
        for (QQuickItem* const child : parent->childItems()) {
            if (child->property(property) == value) {
                return child;
            }
            if (QQuickItem* const found = itemWith(child, property, value)) {
                return found;
            }
        }
        return nullptr;
    }

    void makeLayer()
    {
        makeParts();
        if (QTest::currentTestFailed()) {
            return;
        }
        QQmlComponent component(m_engine.get());
        component.setData(R"(
            import QtQuick
            import Phosphor.Desktop
            import Lambent.Shell

            DesktopLayer {
                readonly property string problemName: {
                    switch (problem) {
                    case DesktopIcons.NoProblem:
                        return "none";
                    case DesktopIcons.Missing:
                        return "missing";
                    case DesktopIcons.NotAFolder:
                        return "not a folder";
                    case DesktopIcons.Unreadable:
                        return "unreadable";
                    }
                    return "unknown";
                }

                width: 1280
                height: 1024
            }
        )",
                          QUrl(u"qrc:/test-layer.qml"_s));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        m_root.reset(component.createWithInitialProperties(
            {{u"screen"_s, QVariant::fromValue(m_screens.outputs.at(1))}, {u"isPrimary"_s, true}}));
        QVERIFY2(m_root, qPrintable(component.errorString()));
    }
    /// The layer in a window with the keyboard, as on a wallpaper.
    void makeWindow()
    {
        makeLayer();
        if (QTest::currentTestFailed()) {
            return;
        }
        m_window = std::make_unique<QQuickWindow>();
        m_window->resize(1280, 1024);
        auto* const layer = qobject_cast<QQuickItem*>(m_root.get());
        layer->setParentItem(m_window->contentItem());
        m_window->show();
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QTRY_VERIFY(layer->property("hasKeyboard").toBool());
        QTRY_VERIFY(layer->property("columns").toInt() > 4 && layer->property("rows").toInt() > 4);
        QTRY_VERIFY(m_parts->items.isComplete());
        layer->forceActiveFocus();
    }
    [[nodiscard]] QPointF cellOf(const QByteArray& name)
    {
        const MonitorIconsModel* const icons = m_parts->places.iconsOn(u"TEST-1"_s);
        const QModelIndex index = icons->index(icons->rowOf(name));
        return index.isValid() ? QPointF(index.data(MonitorIconsModel::ColumnRole).toReal(),
                                         index.data(MonitorIconsModel::RowRole).toReal())
                               : QPointF(-1, -1);
    }
    /// A point in this cell of the layer.
    [[nodiscard]] QPointF pointIn(int column, int row) const
    {
        return {m_root->property("leftInset").toReal() + (column + 0.5) * m_root->property("cellWidth").toReal(),
                m_root->property("topInset").toReal() + (row + 0.5) * m_root->property("cellHeight").toReal()};
    }

private Q_SLOTS:
    void initTestCase()
    {
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        PhosphorShell::registerQmlTypes();
        PhosphorServiceFiles::registerQmlTypes();
        QCOMPARE(m_screens.outputs.size(), 2);
        m_screenModel = std::make_unique<PhosphorShell::ScreenModel>(&m_screens);
        m_shell.screens = m_screenModel.get();
        m_bar.screen = m_screens.outputs.at(0);
    }
    void init()
    {
        m_home = std::make_unique<QTemporaryDir>();
        m_bar.drawerRect = {};
        m_layer.hasKeyboard = false;
        for (const char* const folder : {"Desktop", "other", "config", "data", "cache", "state"}) {
            QVERIFY(QDir(m_home->path()).mkdir(QString::fromLatin1(folder)));
        }
        write(u"config/user-dirs.dirs"_s, "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n");
        qputenv("HOME", QFile::encodeName(m_home->path()));
        qputenv("XDG_CONFIG_HOME", pathOf(u"config"_s));
        qputenv("XDG_DATA_HOME", pathOf(u"data"_s));
        qputenv("XDG_CACHE_HOME", pathOf(u"cache"_s));
        qputenv("XDG_STATE_HOME", pathOf(u"state"_s));
        // The library looks for no trash on the real disks, and stops the test at a path outside of this folder.
        write(u"mountinfo"_s, "");
        qputenv("PHOSPHOR_SERVICE_FILES_TEST_ROOT", QFile::encodeName(m_home->path()));
    }
    void cleanup()
    {
        m_root.reset();
        m_window.reset();
        m_engine.reset();
        m_parts.reset();
        m_pages.reset();
        m_apps.reset();
        m_starter.reset();
        m_settings.reset();
        QFile::setPermissions(m_home->filePath(u"Desktop"_s), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    // --- The cards ---

    void theTasksAreOnThePrimaryMonitor()
    {
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        auto* const store = m_engine->singletonInstance<AppearanceStore*>(u"Phosphor.Theme"_s, u"AppearanceStore"_s);
        QVERIFY(store);
        QVERIFY(store->setValue(u"edge"_s, u"top"_s));
        PanelWindow* const primary = panelOn(u"TEST-0"_s);
        PanelWindow* const other = panelOn(u"TEST-1"_s);
        QVERIFY(primary && other);
        m_parts->opener.open({"gone.txt"});
        QTRY_VERIFY(primary->mapped());
        QVERIFY(!other->mapped());
        // The card takes no keyboard, and each click beside it goes to the windows below.
        QCOMPARE(primary->keyboardFocus(), PanelWindow::None);
        auto* const card = primary->findChild<QQuickItem*>(u"fileTasks"_s);
        QVERIFY(card);
        QCOMPARE(regionOf(primary), QList<QRectF>{rectOf(card)});
        QCOMPARE(card->y(), 40 + 16);
        QCOMPARE(card->x() + card->width(), 1920 - 16);

        // A notification opens below the bar, at the same place.
        m_bar.drawerRect = QRectF(1500, 48, 400, 120);
        Q_EMIT m_bar.drawerRectChanged();
        QCOMPARE(card->x() + card->width(), 1500 - 16);
        QCOMPARE(regionOf(primary), QList<QRectF>{rectOf(card)});
        m_bar.drawerRect = QRectF(20, 48, 400, 120);
        Q_EMIT m_bar.drawerRectChanged();
        QCOMPARE(card->x() + card->width(), 1920 - 16);

        QVERIFY(store->setValue(u"edge"_s, u"bottom"_s));
        QCOMPARE(card->y() + card->height(), 1080 - 40 - 16);
        QVERIFY(store->setValue(u"edge"_s, u"top"_s));

        QVERIFY(m_root->setProperty("locked", true));
        QVERIFY(!primary->mapped());
        QVERIFY(m_root->setProperty("locked", false));
        QVERIFY(primary->mapped());
        const QVariant id = m_parts->tasks.tasks().constFirst().toMap().value(u"id"_s);
        QVERIFY(QMetaObject::invokeMethod(card, "dismissed", Q_ARG(QVariant, id)));
        QVERIFY(!primary->mapped());
        QVERIFY(regionOf(primary).isEmpty());
    }

    /// The names of the files go through QML as exact bytes.
    void tryAgain()
    {
        const QByteArray source = pathOf(u"other"_s) + "/caf\xe9.txt";
        const QByteArray target = pathOf(u"Desktop"_s) + "/caf\xe9.txt";
        FILE* const file = ::fopen(source.constData(), "w");
        QVERIFY(file);
        QCOMPARE(::fclose(file), 0);
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        // A fault that root gets too, and that goes away.
        QVERIFY(QDir(m_home->path()).rmdir(u"Desktop"_s));
        QVERIFY(m_parts->tasks.start({.kind = Transfer::Kind::CopyHere, .entries = {source}}) > 0);
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        QVERIFY(QDir(m_home->path()).mkdir(u"Desktop"_s));
        auto* const card = panelOn(u"TEST-0"_s)->findChild<QQuickItem*>(u"fileTasks"_s);
        QQuickItem* const row = itemWith(card, "actionText", u"Try again"_s);
        QVERIFY(row);
        // The buttons of a new row wait for the time of a double click.
        QTRY_VERIFY(card->property("_isCalm").toBool());
        QVERIFY(QMetaObject::invokeMethod(row, "actionClicked"));
        QVERIFY(m_parts->tasks.tasks().isEmpty());
        QTRY_COMPARE(::access(target.constData(), F_OK), 0);
    }

    void aQuestion_data()
    {
        QTest::addColumn<QString>("monitor");
        QTest::addColumn<QString>("shownOn");
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QByteArray>("first");
        QTest::addColumn<QByteArray>("second");
        QTest::newRow("skip") << u"TEST-1"_s << u"TEST-1"_s << QByteArray("skipRequested") << QByteArray("old")
                              << QByteArray("no file");
        QTest::newRow("keep both") << u"TEST-0"_s << u"TEST-0"_s << QByteArray("keepBothRequested") << QByteArray("old")
                                   << QByteArray("new");
        // A monitor that is gone.
        QTest::newRow("replace") << u"DP-9"_s << u"TEST-0"_s << QByteArray("replaceRequested") << QByteArray("new")
                                 << QByteArray("no file");
    }
    void aQuestion()
    {
        QFETCH(const QString, monitor);
        QFETCH(const QString, shownOn);
        QFETCH(const QByteArray, answer);
        QFETCH(const QByteArray, first);
        QFETCH(const QByteArray, second);
        write(u"other/a.txt"_s, "new");
        write(u"Desktop/a.txt"_s, "old");
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        m_parts->tasks.start(
            {.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}, .monitor = monitor});
        PanelWindow* const panel = panelOn(shownOn);
        QTRY_VERIFY(panel->mapped());
        for (const PanelWindow* const each : m_root->findChildren<PanelWindow*>()) {
            QCOMPARE(each->mapped(), each == panel);
        }
        auto* const dialog = panel->findChild<QQuickItem*>(u"nameConflict"_s);
        QVERIFY(dialog);
        QCOMPARE(panel->keyboardFocus(), PanelWindow::OnDemand);
        QCOMPARE(regionOf(panel), QList<QRectF>{rectOf(dialog)});
        QVERIFY(qAbs(rectOf(dialog).center().x() - panel->width() / 2) <= 1);
        QVERIFY(qAbs(rectOf(dialog).center().y() - panel->height() / 2) <= 1);
        QCOMPARE(dialog->property("title").toString(), u"a.txt is already on the desktop"_s);
        QCOMPARE(dialog->property("canReplace").toBool(), true);

        // The lock hides the question, and it comes back.
        QVERIFY(m_root->setProperty("locked", true));
        QVERIFY(!panel->mapped());
        QVERIFY(m_root->setProperty("locked", false));
        QVERIFY(panel->mapped());
        const double number = double(m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>().question);
        QVERIFY(QMetaObject::invokeMethod(dialog, answer.constData(), Q_ARG(double, number), Q_ARG(bool, false)));
        QVERIFY(!panel->mapped());
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(contentOf(u"Desktop/a.txt"_s), first);
        QCOMPARE(contentOf(u"Desktop/a 2.txt"_s), second);
    }

    /// The keyboard stays with the question until the last one has its answer, or the Return for the second one would
    /// go to the window below.
    void twoQuestions()
    {
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s}) {
            write(u"other/"_s + name, "new");
            write(u"Desktop/"_s + name, "old");
        }
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        m_layer.hasKeyboard = true;
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        m_parts->tasks.start({.kind = Transfer::Kind::CopyHere,
                              .entries = {pathOf(u"other/a.txt"_s), pathOf(u"other/b.txt"_s)},
                              .monitor = u"TEST-1"_s});
        QTRY_VERIFY(panel->mapped());
        QCOMPARE(panel->keyboardFocus(), PanelWindow::Exclusive);
        // The question has the keyboard now, and the desktop does not. It has it again after the lock.
        m_layer.hasKeyboard = false;
        QVERIFY(m_root->setProperty("locked", true));
        QCOMPARE(panel->keyboardFocus(), PanelWindow::None);
        QVERIFY(m_root->setProperty("locked", false));
        QCOMPARE(panel->keyboardFocus(), PanelWindow::Exclusive);
        auto* const dialog = panel->findChild<QQuickItem*>(u"nameConflict"_s);
        const auto answer = [&] {
            const auto number = double(m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>().question);
            return QMetaObject::invokeMethod(dialog, "skipRequested", Q_ARG(double, number), Q_ARG(bool, false));
        };
        QCOMPARE(dialog->property("title").toString(), u"a.txt is already on the desktop"_s);
        QSignalSpy mapped(panel, &PanelWindow::mappedChanged);
        QSignalSpy keyboard(panel, &PanelWindow::keyboardFocusChanged);
        QVERIFY(answer());
        QTRY_COMPARE(dialog->property("title").toString(), u"b.txt is already on the desktop"_s);
        QCOMPARE(mapped.size(), 0);
        QCOMPARE(keyboard.size(), 0);
        QVERIFY(answer());
        QVERIFY(!panel->mapped());
        QCOMPARE(panel->keyboardFocus(), PanelWindow::None);
    }

    /// The name of the next one is free by then, so no question comes, and nothing may keep the keyboard.
    void noSecondQuestion()
    {
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s}) {
            write(u"other/"_s + name, "new");
            write(u"Desktop/"_s + name, "old");
        }
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        m_layer.hasKeyboard = true;
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        m_parts->tasks.start({.kind = Transfer::Kind::CopyHere,
                              .entries = {pathOf(u"other/a.txt"_s), pathOf(u"other/b.txt"_s)},
                              .monitor = u"TEST-1"_s});
        QTRY_VERIFY(panel->mapped());
        QVERIFY(QFile::remove(m_home->filePath(u"Desktop/b.txt"_s)));
        auto* const dialog = panel->findChild<QQuickItem*>(u"nameConflict"_s);
        const auto question = m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>();
        QCOMPARE(question.others, 1);
        QVERIFY(QMetaObject::invokeMethod(dialog, "skipRequested", Q_ARG(double, double(question.question)),
                                          Q_ARG(bool, false)));
        // No click is lost during the wait.
        QVERIFY(panel->mapped());
        QVERIFY(regionOf(panel).isEmpty());
        QTRY_VERIFY(!panel->mapped());
        QCOMPARE(panel->keyboardFocus(), PanelWindow::None);
        QTRY_COMPARE(contentOf(u"Desktop/b.txt"_s), "new");
    }

    /// The questions of the desktop, one after the other on the monitor of each, and before the one about a name.
    void theDialogs()
    {
        write(u"other/a.txt"_s, "new");
        write(u"Desktop/a.txt"_s, "old");
        write(u"Desktop/App.desktop"_s, "[Desktop Entry]\nType=Application\nName=App\nExec=true\n");
        // A file in the place of the trash.
        write(u"data/Trash"_s, "x");
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(m_parts->items.isComplete());
        m_layer.hasKeyboard = true;
        PanelWindow* const primary = panelOn(u"TEST-0"_s);
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        m_parts->opener.open({"App.desktop"}, {}, u"TEST-1"_s);
        QTRY_VERIFY(panel->mapped());
        QVERIFY(!primary->mapped());
        QCOMPARE(panel->keyboardFocus(), PanelWindow::Exclusive);
        auto* const place = panel->findChild<QQuickItem*>(u"desktopDialog"_s);
        QVERIFY(place);
        auto* const allow = itemWith(place, "objectName", u"allowLaunch"_s);
        QVERIFY(allow);
        QVERIFY(allow->isVisible());
        QCOMPARE(regionOf(panel), QList<QRectF>{rectOf(place)});
        QVERIFY(place->height() > 100);
        QVERIFY(qAbs(rectOf(place).center().x() - panel->width() / 2) <= 1);
        QVERIFY(allow->property("title").toString().contains(u"App"_s));
        QCOMPARE(allow->property("storeUsable").toBool(), true);

        // The next ones wait.
        const auto& files = m_parts->items.files();
        const QString id =
            files.index(files.rowOf("a.txt")).data(PhosphorServiceFiles::DesktopFolderModel::FileIdRole).toString();
        QSignalSpy asked(&m_parts->actions, &FileActions::conflict);
        m_parts->tasks.moveToTrash({"a.txt"}, {id}, u"TEST-0"_s);
        m_parts->tasks.start(
            {.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}, .monitor = u"TEST-1"_s});
        QTRY_COMPARE(asked.size(), 1);
        QVERIFY(!primary->mapped());
        auto* const conflict = panel->findChild<QQuickItem*>(u"nameConflict"_s);
        QVERIFY(conflict && !conflict->isVisible());
        QVERIFY(QMetaObject::invokeMethod(allow, "rejected"));
        QVERIFY(primary->mapped());
        QVERIFY(!panel->mapped());
        auto* const noTrash = itemWith(primary->findChild<QQuickItem*>(u"desktopDialog"_s), "objectName", u"noTrash"_s);
        QVERIFY(noTrash);
        QCOMPARE(noTrash->property("title").toString(), u"a.txt cannot go to the trash"_s);
        QVERIFY(QMetaObject::invokeMethod(noTrash, "accepted"));
        QVERIFY(!primary->mapped());
        QVERIFY(panel->mapped());
        QVERIFY(conflict->isVisible());
        QCOMPARE(regionOf(panel), QList<QRectF>{rectOf(conflict)});
        QCOMPARE(contentOf(u"Desktop/a.txt"_s), "old");

        // No app has this id, so the card tells it.
        m_parts->appChoice.ask("a.txt", u"TEST-1"_s);
        QTRY_COMPARE(m_parts->dialogs.kind(), u"OpenWith"_s);
        QVERIFY(!conflict->isVisible());
        auto* const openWith = itemWith(place, "objectName", u"openWith"_s);
        QVERIFY(openWith);
        QCOMPARE(openWith->property("title").toString(), u"Open a.txt with"_s);
        QVERIFY(QMetaObject::invokeMethod(openWith, "picked", Q_ARG(QString, u"none.desktop"_s), Q_ARG(bool, false)));
        QCOMPARE(m_parts->dialogs.number(), 0);
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);

        // The file in the place of the trash goes away, and the trash gets an item.
        QVERIFY(QFile::remove(m_home->filePath(u"data/Trash"_s)));
        QVERIFY(QDir(m_home->path()).mkpath(u"data/Trash/files"_s));
        write(u"data/Trash/files/b.txt"_s, "123");
        QTRY_VERIFY(!m_parts->trash.isEmpty());
        m_parts->trash.askToEmpty(u"TEST-1"_s);
        QTRY_COMPARE(m_parts->dialogs.kind(), u"EmptyTrash"_s);
        auto* const emptyTrash = itemWith(place, "objectName", u"emptyTrash"_s);
        QVERIFY(emptyTrash);
        QVERIFY(emptyTrash->property("text").toString().contains(u"1 item (3 "_s));
        QTRY_VERIFY(emptyTrash->property("_isCalm").toBool());
        QVERIFY(QMetaObject::invokeMethod(emptyTrash, "accepted"));
        QCOMPARE(m_parts->dialogs.number(), 0);
        QTRY_VERIFY(!QFile::exists(m_home->filePath(u"data/Trash/files/b.txt"_s)));
        QTRY_VERIFY(m_parts->trash.isEmpty());

        // The question about the name of the copy still waits, and it comes before the properties.
        m_parts->properties.show({"a.txt"}, u"TEST-1"_s);
        QCOMPARE(m_parts->dialogs.kind(), u"Properties"_s);
        QVERIFY(conflict->isVisible());
        QCOMPARE(regionOf(panel), QList<QRectF>{rectOf(conflict)});
        QSignalSpy mapped(panel, &PanelWindow::mappedChanged);
        QSignalSpy keyboard(panel, &PanelWindow::keyboardFocusChanged);
        const auto question = m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>();
        m_parts->tasks.answer(question.question, PhosphorServiceFiles::FileConflictAnswer::Skip, false);
        QVERIFY(!conflict->isVisible());
        QCOMPARE(mapped.size(), 0);
        QCOMPARE(keyboard.size(), 0);
        auto* const properties = itemWith(place, "objectName", u"properties"_s);
        QVERIFY(properties && properties->isVisible());
        QCOMPARE(properties->property("title").toString(), u"a.txt"_s);
        QCOMPARE(regionOf(panel), QList<QRectF>{rectOf(place)});
        QTRY_COMPARE(properties->property("facts").toMap().value(u"size"_s).toInt(), 3);
        QVERIFY(QMetaObject::invokeMethod(properties, "accepted"));
        QCOMPARE(m_parts->dialogs.number(), 0);

        // The switch asks, and the properties come back after the answer.
        m_parts->properties.show({"App.desktop"}, u"TEST-1"_s);
        const quint64 facts = m_parts->dialogs.number();
        auto* const link = itemWith(place, "objectName", u"properties"_s);
        QVERIFY(link);
        QVERIFY(QMetaObject::invokeMethod(link, "launchingRequested", Q_ARG(bool, true)));
        QTRY_COMPARE(m_parts->dialogs.kind(), u"AllowLaunch"_s);
        QCOMPARE(m_parts->dialogs.monitor(), u"TEST-1"_s);
        auto* const asks = itemWith(place, "objectName", u"allowLaunch"_s);
        QVERIFY(asks);
        QVERIFY(QMetaObject::invokeMethod(asks, "rejected"));
        QCOMPARE(m_parts->dialogs.number(), facts);
        auto* const back = itemWith(place, "objectName", u"properties"_s);
        QVERIFY(back && back->isVisible());
        m_parts->dialogs.close(facts);

        // The token of the question comes back as it is.
        m_parts->approvals.ask("App.desktop", {}, u"TEST-1"_s);
        QTRY_COMPARE(m_parts->dialogs.kind(), u"AllowLaunch"_s);
        auto* const second = itemWith(place, "objectName", u"allowLaunch"_s);
        QVERIFY(second);
        QSignalSpy allowed(&m_parts->opener.links(), &PhosphorServiceFiles::AppLinks::finished);
        // The button waits for the time of a double click.
        QTRY_VERIFY(second->property("_isCalm").toBool());
        QVERIFY(QMetaObject::invokeMethod(second, "accepted"));
        QTRY_VERIFY(!allowed.isEmpty());
        QVERIFY(allowed.at(0).at(0).value<PhosphorServiceFiles::AppLinkResult>().isAllowed);
    }

    /// A dialog that the user starts on the desktop gets the keyboard, and so does the next question of its answer.
    void theKeyboardOfTheDialogs()
    {
        using Kind = PhosphorShellApp::DesktopDialogs::Kind;
        write(u"other/a.txt"_s, "new");
        write(u"Desktop/a.txt"_s, "old");
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        auto& dialogs = m_parts->dialogs;
        const QVariantMap values{{u"label"_s, u"a.txt"_s}, {u"count"_s, 1}};
        PanelWindow* const primary = panelOn(u"TEST-0"_s);
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        // The user works in a window while this question comes.
        m_parts->tasks.start(
            {.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}, .monitor = u"TEST-1"_s});
        QTRY_VERIFY(panel->mapped());
        QCOMPARE(panel->keyboardFocus(), PanelWindow::OnDemand);
        m_layer.hasKeyboard = true;
        const quint64 first = dialogs.show(Kind::NoTrash, u"TEST-1"_s, values);
        QCOMPARE(panel->keyboardFocus(), PanelWindow::Exclusive);
        auto* const place = panel->findChild<QQuickItem*>(u"desktopDialog"_s);
        QVERIFY(place);
        auto* const card = itemWith(place, "objectName", u"noTrash"_s);
        QVERIFY(card);
        QTRY_VERIFY(card->hasFocus());
        m_layer.hasKeyboard = false;
        dialogs.close(first);
        const auto question = m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>();
        auto* const conflict = panel->findChild<QQuickItem*>(u"nameConflict"_s);
        QVERIFY(QMetaObject::invokeMethod(conflict, "skipRequested", Q_ARG(double, double(question.question)),
                                          Q_ARG(bool, false)));
        QVERIFY(!panel->mapped());

        // The answer gives another question a moment later, and a window has the keyboard by then.
        const quint64 second = dialogs.show(Kind::NoTrash, {}, values);
        QVERIFY(primary->mapped() && !panel->mapped());
        QCOMPARE(primary->keyboardFocus(), PanelWindow::Exclusive);
        QVERIFY(m_root->setProperty("locked", true));
        QVERIFY(!primary->mapped());
        QVERIFY(m_root->setProperty("locked", false));
        QVERIFY(primary->mapped());
        auto* const other = itemWith(primary->findChild<QQuickItem*>(u"desktopDialog"_s), "objectName", u"noTrash"_s);
        QVERIFY(other);
        QTRY_VERIFY(other->hasFocus());
        dialogs.close(second);

        // A question that comes much later does not take the keyboard. Its monitor is gone.
        QTest::qWait(1200);
        dialogs.show(Kind::NoTrash, u"DP-9"_s, values);
        QVERIFY(primary->mapped());
        QCOMPARE(primary->keyboardFocus(), PanelWindow::OnDemand);
        // The user starts another one on the desktop, and it waits behind this one.
        m_layer.hasKeyboard = true;
        dialogs.show(Kind::NoTrash, {}, values);
        QCOMPARE(primary->keyboardFocus(), PanelWindow::Exclusive);
        m_layer.hasKeyboard = false;
        // A dialog with no answer that asks again keeps no keyboard for a later question.
        dialogs.closeAll();
        dialogs.show(Kind::NoTrash, {}, values);
        QCOMPARE(primary->keyboardFocus(), PanelWindow::OnDemand);
    }

    void theDialogsOfNewLinks()
    {
        QVERIFY(QDir(m_home->path()).mkpath(u"apps"_s));
        write(u"apps/org.one.desktop"_s, "[Desktop Entry]\nType=Application\nName=One\nExec=true\n");
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(m_parts->items.isComplete());
        auto& dialogs = m_parts->dialogs;
        m_layer.hasKeyboard = true;
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        auto* const place = panel->findChild<QQuickItem*>(u"desktopDialog"_s);
        QVERIFY(place);
        m_parts->newLinks.askForLocation(u"TEST-1"_s, {1, 1});
        m_layer.hasKeyboard = false;
        const auto card = [&] {
            return itemWith(place, "objectName", u"linkToLocation"_s);
        };
        QVERIFY(card());
        QVERIFY(card()->setProperty("name", u"Work"_s));
        QVERIFY(card()->setProperty("address", u"ftp://x"_s));
        // The lock makes a new card, and the texts stay.
        QVERIFY(m_root->setProperty("locked", true));
        QVERIFY(m_root->setProperty("locked", false));
        QVERIFY(card());
        QCOMPARE(card()->property("name").toString(), u"Work"_s);
        QCOMPARE(card()->property("address").toString(), u"ftp://x"_s);

        // The picker is another surface with the keyboard, so the card goes away until it ends.
        QVERIFY(QMetaObject::invokeMethod(card(), "folderRequested"));
        QCOMPARE(m_chooser.opened, (QStringList{u"folder"_s, {}, u"Select a folder"_s}));
        QVERIFY(!panel->mapped());
        m_chooser.finish(u"canceled"_s, {});
        QTRY_VERIFY(panel->mapped());
        QCOMPARE(panel->keyboardFocus(), PanelWindow::Exclusive);
        QCOMPARE(card()->property("address").toString(), u"ftp://x"_s);

        // The answer of the disk goes to the field.
        const auto add = [&] {
            return QMetaObject::invokeMethod(card(), "accepted");
        };
        QVERIFY(add());
        QCOMPARE(card()->property("_waits").toBool(), true);
        QTRY_COMPARE(card()->property("_waits").toBool(), false);
        auto* const field = itemWith(card(), "objectName", u"address"_s);
        QVERIFY(field && !field->property("errorText").toString().isEmpty());

        QVERIFY(QMetaObject::invokeMethod(card(), "folderRequested"));
        m_chooser.finish(u"accepted"_s, {m_home->filePath(u"other"_s)});
        QTRY_VERIFY(card());
        QCOMPARE(card()->property("name").toString(), u"Work"_s);
        QCOMPARE(card()->property("address").toString(), m_home->filePath(u"other"_s));
        QVERIFY(add());
        QTRY_COMPARE(dialogs.number(), 0);
        QVERIFY(contentOf(u"Desktop/Work.desktop"_s).contains("Type=Link"));

        m_parts->newLinks.askForApp(u"TEST-1"_s, {1, 1});
        auto* const apps = itemWith(place, "objectName", u"linkToApp"_s);
        QVERIFY(apps);
        QVERIFY(QMetaObject::invokeMethod(apps, "picked", Q_ARG(QString, u"org.one"_s), Q_ARG(bool, false)));
        QTRY_COMPARE(dialogs.number(), 0);
        QVERIFY(contentOf(u"Desktop/One.desktop"_s).contains("Name=One"));
    }

    /// The ends of the file picker that bring no folder.
    void thePickerThatBringsNoFolder()
    {
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        const auto reset = qScopeGuard([this] {
            m_chooser.refuses = false;
            m_chooser.active = false;
        });
        QTRY_VERIFY(m_parts->items.isComplete());
        auto& dialogs = m_parts->dialogs;
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        auto* const place = panel->findChild<QQuickItem*>(u"desktopDialog"_s);
        QVERIFY(place);
        const auto pick = [&] {
            auto* const card = itemWith(place, "objectName", u"linkToLocation"_s);
            return card && QMetaObject::invokeMethod(card, "folderRequested");
        };
        m_parts->newLinks.askForLocation(u"TEST-1"_s, {1, 1});
        m_chooser.refuses = true;
        QVERIFY(pick());
        QVERIFY(panel->mapped());
        m_chooser.refuses = false;

        // The question waits while an app has the picker, and the folder of the app is not for it.
        QVERIFY(pick());
        m_chooser.takeForAnApp();
        QCoreApplication::processEvents();
        QVERIFY(!panel->mapped());
        m_chooser.finish(u"accepted"_s, {u"/of/the/app"_s});
        QTRY_VERIFY(panel->mapped());
        QCOMPARE(panel->keyboardFocus(), PanelWindow::Exclusive);
        QCOMPARE(dialogs.values().value(u"address"_s).toString(), QString());

        // Another dialog has the place of the first one, and gets nothing of it.
        QVERIFY(pick());
        m_parts->newLinks.askForLocation(u"TEST-1"_s, {2, 2});
        QVERIFY(!panel->mapped());
        m_chooser.finish(u"accepted"_s, {u"/of/the/first"_s});
        QTRY_VERIFY(panel->mapped());
        QCOMPARE(dialogs.values().value(u"address"_s).toString(), QString());

        // The lock ends the picker.
        QVERIFY(pick());
        QVERIFY(m_root->setProperty("locked", true));
        m_chooser.finish(u"closed"_s, {});
        QCoreApplication::processEvents();
        QVERIFY(!panel->mapped());
        QVERIFY(m_root->setProperty("locked", false));
        QVERIFY(panel->mapped());
    }

    /// The menu of a field is larger than the card, so the surface takes each click while it is open.
    void theMenuOfAField()
    {
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(m_parts->items.isComplete());
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        auto* const place = panel->findChild<QQuickItem*>(u"desktopDialog"_s);
        QVERIFY(place);
        m_parts->newLinks.askForLocation(u"TEST-1"_s, {1, 1});
        const auto window = std::make_unique<QQuickWindow>();
        QQuickItem* const before = panel->parentItem();
        const auto restore = qScopeGuard([&] {
            panel->setParentItem(before);
        });
        window->resize(panel->size().toSize());
        panel->setParentItem(window->contentItem());
        window->show();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window.get()));
        auto* const field = itemWith(place, "objectName", u"address"_s);
        QVERIFY(field);
        field->forceActiveFocus();
        QTRY_VERIFY(field->hasActiveFocus());
        QTRY_COMPARE(regionOf(panel), QList<QRectF>{rectOf(place)});
        const QPoint point = field->mapToScene(QPointF(20, field->height() / 2)).toPoint();
        QTest::mouseClick(window.get(), Qt::RightButton, {}, point);
        QTRY_COMPARE(regionOf(panel), (QList<QRectF>{{QPointF(), panel->size()}}));
        QTest::keyClick(window.get(), Qt::Key_Escape);
        QTRY_COMPARE(regionOf(panel), QList<QRectF>{rectOf(place)});
    }

    /// The properties ask nothing, so they do not come between two questions about a name.
    void thePropertiesAfterTwoQuestions()
    {
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s}) {
            write(u"other/"_s + name, "new");
            write(u"Desktop/"_s + name, "old");
        }
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(m_parts->items.isComplete());
        m_layer.hasKeyboard = true;
        PanelWindow* const panel = panelOn(u"TEST-1"_s);
        m_parts->tasks.start({.kind = Transfer::Kind::CopyHere,
                              .entries = {pathOf(u"other/a.txt"_s), pathOf(u"other/b.txt"_s)},
                              .monitor = u"TEST-1"_s});
        QTRY_VERIFY(panel->mapped());
        m_layer.hasKeyboard = false;
        m_parts->properties.show({"a.txt"}, u"TEST-1"_s);
        auto* const conflict = panel->findChild<QQuickItem*>(u"nameConflict"_s);
        auto* const place = panel->findChild<QQuickItem*>(u"desktopDialog"_s);
        QVERIFY(conflict && place);
        QSignalSpy mapped(panel, &PanelWindow::mappedChanged);
        QSignalSpy keyboard(panel, &PanelWindow::keyboardFocusChanged);
        const auto answer = [&] {
            const auto number = double(m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>().question);
            return QMetaObject::invokeMethod(conflict, "skipRequested", Q_ARG(double, number), Q_ARG(bool, false));
        };
        QVERIFY(answer());
        QVERIFY(!itemWith(place, "objectName", u"properties"_s));
        QTRY_COMPARE(conflict->property("title").toString(), u"b.txt is already on the desktop"_s);
        QVERIFY(conflict->isVisible());
        QVERIFY(answer());
        QVERIFY(!conflict->isVisible());
        QVERIFY(itemWith(place, "objectName", u"properties"_s));
        QCOMPARE(mapped.size(), 0);
        QCOMPARE(keyboard.size(), 0);
    }

    void stopOfACopy()
    {
        write(u"other/a.txt"_s, "new");
        write(u"Desktop/a.txt"_s, "old");
        makeCards();
        if (QTest::currentTestFailed()) {
            return;
        }
        m_parts->tasks.setShowDelay(0ms);
        const quint64 id = m_parts->tasks.start(
            {.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}, .monitor = u"TEST-0"_s});
        PanelWindow* const panel = panelOn(u"TEST-0"_s);
        QTRY_COMPARE(regionOf(panel).size(), 2);
        auto* const card = panel->findChild<QQuickItem*>(u"fileTasks"_s);
        QVERIFY(QMetaObject::invokeMethod(card, "stopped", Q_ARG(QVariant, QVariant::fromValue(id))));
        QTRY_VERIFY(!panel->mapped());
        QCOMPARE(contentOf(u"Desktop/a.txt"_s), "old");
    }

    // --- The layer of a monitor ---

    void theStateOfTheFolder_data()
    {
        QTest::addColumn<QByteArray>("state");
        QTest::addColumn<QString>("problem");
        QTest::addColumn<bool>("iconsShown");
        QTest::newRow("ready") << QByteArray("ready") << u"none"_s << true;
        QTest::newRow("missing") << QByteArray("missing") << u"missing"_s << true;
        QTest::newRow("a file") << QByteArray("file") << u"not a folder"_s << true;
        QTest::newRow("unreadable") << QByteArray("unreadable") << u"unreadable"_s << true;
        QTest::newRow("the home folder") << QByteArray("home") << u"none"_s << false;
    }
    void theStateOfTheFolder()
    {
        QFETCH(const QByteArray, state);
        QFETCH(const QString, problem);
        QFETCH(const bool, iconsShown);
        QDir home(m_home->path());
        if (state == "missing" || state == "file") {
            QVERIFY(home.rmdir(u"Desktop"_s));
        }
        if (state == "file") {
            write(u"Desktop"_s);
        } else if (state == "unreadable") {
            if (::geteuid() == 0) {
                QSKIP("root can read each folder");
            }
            QVERIFY(QFile::setPermissions(m_home->filePath(u"Desktop"_s), QFile::Permissions()));
        } else if (state == "home") {
            write(u"config/user-dirs.dirs"_s, "XDG_DESKTOP_DIR=\"$HOME/\"\n");
        }
        makeLayer();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(m_parts->items.state() != PhosphorServiceFiles::FolderState::Loading);
        QCOMPARE(m_root->property("problemName").toString(), problem);
        QCOMPARE(m_root->property("iconsShown").toBool(), iconsShown);
        if (state == "missing") {
            QVERIFY(QMetaObject::invokeMethod(m_root.get(), "folderRequested"));
            QTRY_COMPARE(m_root->property("problemName").toString(), u"none"_s);
            QVERIFY(home.exists(u"Desktop"_s));
        }
    }

    void cutCopyAndPaste()
    {
        write(u"Desktop/a.txt"_s, "1");
        makeLayer();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(m_parts->items.files().rowOf("a.txt") >= 0);
        FileClipboard& files = *m_parts->clipboard.files();
        quint64 number = 0;
        const auto give = [&](const QVariantMap& contents) {
            files.setContents(++number, {});
            files.setContents(number, contents);
        };
        // The session gives the contents back.
        connect(&files, &FileClipboard::offered, &files, give);
        const auto& model = m_parts->items.files();
        const QString id =
            model.index(model.rowOf("a.txt")).data(PhosphorServiceFiles::DesktopFolderModel::FileIdRole).toString();
        const QVariantList names{QByteArray("a.txt")};
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "cutRequested", Q_ARG(QVariantList, names),
                                          Q_ARG(QStringList, QStringList{id})));
        QCOMPARE(files.cutNames(), QByteArrayList{"a.txt"});
        QCOMPARE(m_root->property("cutNames").toList().size(), 1);
        QCOMPARE(m_root->property("cutIds").toStringList(), QStringList{id});

        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "copyRequested", Q_ARG(QVariantList, names)));
        QVERIFY(files.cutNames().isEmpty());
        QVERIFY(files.canPaste());
        // The question comes on the monitor of this layer.
        write(u"other/a.txt"_s, "new");
        give({{u"text/uri-list"_s, QUrl::fromLocalFile(m_home->filePath(u"other/a.txt"_s)).toEncoded()}});
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "pasteRequested"));
        QTRY_COMPARE(m_parts->tasks.conflictMonitor(), u"TEST-1"_s);
    }

    void moveToTheTrash()
    {
        write(u"Desktop/a.txt"_s, "1");
        makeLayer();
        if (QTest::currentTestFailed()) {
            return;
        }
        const auto& model = m_parts->items.files();
        QTRY_VERIFY(model.rowOf("a.txt") >= 0);
        const QString id =
            model.index(model.rowOf("a.txt")).data(PhosphorServiceFiles::DesktopFolderModel::FileIdRole).toString();
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "trashRequested",
                                          Q_ARG(QVariantList, QVariantList{QByteArray("a.txt")}),
                                          Q_ARG(QStringList, QStringList{id})));
        QTRY_COMPARE(contentOf(u"Desktop/a.txt"_s), "no file");
        QTRY_COMPARE(contentOf(u"data/Trash/files/a.txt"_s), "1");
    }

    void newFilesOfTheMenu()
    {
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        auto* const menu = m_root->findChild<QObject*>(u"desktopMenu"_s);
        QVERIFY(menu);
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "menuRequested", Q_ARG(QPointF, pointIn(2, 1)),
                                          Q_ARG(bool, false)));
        QTRY_VERIFY(menu->property("shown").toBool());
        // The lock and the overview close it, and nothing opens over them.
        QVERIFY(m_root->setProperty("isCovered", true));
        QTRY_VERIFY(!menu->property("shown").toBool());
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "menuRequested", Q_ARG(QPointF, pointIn(0, 0)),
                                          Q_ARG(bool, false)));
        QVERIFY(!menu->property("shown").toBool());
        QVERIFY(m_root->setProperty("isCovered", false));

        // The new folder is where the menu opened, and its name can change at once.
        QVERIFY(QMetaObject::invokeMethod(menu, "newFolderRequested"));
        QTRY_COMPARE(cellOf("New folder"), QPointF(2, 1));
        QTRY_VERIFY(m_root->property("isRenaming").toBool());
        QCOMPARE(m_parts->selection.names(), QByteArrayList{"New folder"});

        // A second one does not take the field away.
        QSignalSpy made(&m_parts->newFiles, &DesktopNewFiles::made);
        QVERIFY(QMetaObject::invokeMethod(menu, "newTextFileRequested"));
        QTRY_COMPARE(made.size(), 1);
        QTRY_VERIFY(cellOf("New text file.txt") != QPointF(-1, -1));
        QCOMPARE(m_parts->selection.names(), QByteArrayList{"New folder"});
        QVERIFY(m_root->property("isRenaming").toBool());
    }

    void theKeysOfTheMenu()
    {
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTest::keyClick(m_window.get(), Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(cellOf("New folder") != QPointF(-1, -1));
        QTRY_VERIFY(m_root->property("isRenaming").toBool());
        // The field has the keys now.
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        QTest::keyClick(m_window.get(), Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::keyClick(m_window.get(), Qt::Key_Z, Qt::ControlModifier);
        QTest::qWait(200);
        QCOMPARE(finished.size(), 0);
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "focusIcons"));
        QVERIFY(!m_root->property("isRenaming").toBool());
        auto* const menu = m_root->findChild<QObject*>(u"desktopMenu"_s);
        QCOMPARE(menu->property("undo").toString(), u"newFolder"_s);
        // An open menu has them too.
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "menuRequested", Q_ARG(QPointF, pointIn(2, 1)),
                                          Q_ARG(bool, false)));
        QTRY_VERIFY(menu->property("shown").toBool());
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QTest::keyClick(m_window.get(), Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::keyClick(m_window.get(), Qt::Key_Z, Qt::ControlModifier);
        QTest::qWait(200);
        QCOMPARE(finished.size(), 0);
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("shown").toBool());
        m_window->requestActivate();
        QTRY_VERIFY(m_root->property("hasKeyboard").toBool());
        QTest::keyClick(m_window.get(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(!QDir(m_home->filePath(u"Desktop/New folder"_s)).exists());
        QTRY_COMPARE(menu->property("undo").toString(), QString());
    }

    /// The file is made, and its icon comes later.
    void aLateIcon()
    {
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        Q_EMIT m_parts->newFiles.made("a.txt", u"TEST-1"_s);
        QVERIFY(!m_root->property("isRenaming").toBool());
        // A name field opened on another monitor.
        Q_EMIT m_parts->selection.renameStarted(nullptr);
        write(u"Desktop/a.txt"_s);
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1));
        QTest::qWait(100);
        QVERIFY(!m_root->property("isRenaming").toBool());

        Q_EMIT m_parts->newFiles.made("b.txt", u"TEST-0"_s); // this is another monitor
        Q_EMIT m_parts->newFiles.made("c.txt", u"TEST-1"_s);
        write(u"Desktop/b.txt"_s);
        QTRY_VERIFY(cellOf("b.txt") != QPointF(-1, -1));
        QVERIFY(!m_root->property("isRenaming").toBool());
        write(u"Desktop/c.txt"_s);
        QTRY_VERIFY(m_root->property("isRenaming").toBool());
        QCOMPARE(m_parts->selection.names(), QByteArrayList{"c.txt"});
    }

    void theMenuOfTheIcons()
    {
        write(u"Desktop/a.txt"_s, "1");
        write(u"Desktop/b.tar.gz"_s, "2");
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        m_settings->setTrashShown(false);
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1) && cellOf("b.tar.gz") != QPointF(-1, -1));
        QVERIFY(m_parts->places.move({QByteArray("a.txt")}, u"TEST-1"_s, 3, 1));
        QVERIFY(m_parts->places.move({QByteArray("b.tar.gz")}, u"TEST-1"_s, 1, 3));
        auto* const menu = m_root->findChild<QObject*>(u"iconMenu"_s);
        auto* const other = m_root->findChild<QObject*>(u"desktopMenu"_s);
        QVERIFY(menu && other);
        const auto open = [&](bool onIcons) {
            QVERIFY(QMetaObject::invokeMethod(m_root.get(), "menuRequested", Q_ARG(QPointF, pointIn(3, 1)),
                                              Q_ARG(bool, onIcons)));
        };
        const auto ask = [&](const char* signal) {
            QVERIFY(QMetaObject::invokeMethod(menu, signal));
        };
        m_parts->selection.select({QByteArray("a.txt")});
        open(false);
        QTRY_VERIFY(other->property("shown").toBool());
        open(true);
        QTRY_VERIFY(menu->property("shown").toBool());
        QTRY_VERIFY(!other->property("shown").toBool());
        QVERIFY(m_root->setProperty("isCovered", true));
        QTRY_VERIFY(!menu->property("shown").toBool());
        QVERIFY(m_root->setProperty("isCovered", false));

        // Each new file is near its original.
        ask("duplicateRequested");
        QTRY_COMPARE(contentOf(u"Desktop/a 2.txt"_s), "1");
        QTRY_VERIFY(cellOf("a 2.txt") != QPointF(-1, -1));
        QCOMPARE((cellOf("a 2.txt") - cellOf("a.txt")).manhattanLength(), 1.0);
        m_parts->selection.select({QByteArray("a.txt"), QByteArray("b.tar.gz")});
        ask("duplicateRequested");
        QTRY_VERIFY(cellOf("b 2.tar.gz") != QPointF(-1, -1) && cellOf("a 3.txt") != QPointF(-1, -1));
        QCOMPARE((cellOf("b 2.tar.gz") - cellOf("b.tar.gz")).manhattanLength(), 1.0);
        QCOMPARE((cellOf("a 3.txt") - cellOf("a.txt")).manhattanLength(), 1.0);

        m_parts->selection.select({QByteArray("b.tar.gz")});
        ask("archiveRequested");
        QTRY_VERIFY(cellOf("b.zip") != QPointF(-1, -1));
        QCOMPARE((cellOf("b.zip") - cellOf("b.tar.gz")).manhattanLength(), 1.0);

        ask("renameRequested");
        QTRY_VERIFY(m_root->property("isRenaming").toBool());
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "focusIcons"));
        QVERIFY(!m_root->property("isRenaming").toBool());
        ask("trashRequested");
        QTRY_COMPARE(contentOf(u"data/Trash/files/b.tar.gz"_s), "2");
        QCOMPARE(contentOf(u"Desktop/a.txt"_s), "1");
    }

    /// The entries work on the selection, so the menu is only for the icons that it opened for.
    void anotherSelectionUnderTheMenu()
    {
        write(u"Desktop/a.txt"_s, "1");
        write(u"Desktop/b.txt"_s, "2");
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1) && cellOf("b.txt") != QPointF(-1, -1));
        auto* const menu = m_root->findChild<QObject*>(u"iconMenu"_s);
        QVERIFY(menu);
        QObject* const owner = menu->parent();
        QSignalSpy ready(&m_parts->entryApps, &PhosphorShellApp::DesktopEntryApps::ready);
        const auto open = [&] {
            m_parts->selection.select({QByteArray("a.txt")});
            QVERIFY(QMetaObject::invokeMethod(m_root.get(), "menuRequested", Q_ARG(QPointF, pointIn(3, 1)),
                                              Q_ARG(bool, true)));
        };
        QVERIFY(owner->setProperty("waitLimit", 60000));
        // While it waits.
        open();
        m_parts->selection.select({QByteArray("b.txt")});
        QTRY_COMPARE(ready.size(), 1);
        QTest::qWait(50);
        QVERIFY(!menu->property("shown").toBool());
        // Another monitor looks for the same icon.
        open();
        QVERIFY(m_parts->entryApps.look("a.txt"));
        QTRY_COMPARE(ready.size(), 2);
        QTest::qWait(50);
        QVERIFY(!menu->property("shown").toBool());
        // While it shows.
        open();
        QTRY_VERIFY(menu->property("shown").toBool());
        m_parts->selection.select({QByteArray("b.txt")});
        QTRY_VERIFY(!menu->property("shown").toBool());

        // The icon of a new file comes, and its name field would select it.
        Q_EMIT m_parts->newFiles.made("c.txt", u"TEST-1"_s);
        open();
        QTRY_VERIFY(menu->property("shown").toBool());
        write(u"Desktop/c.txt"_s);
        QTRY_VERIFY(cellOf("c.txt") != QPointF(-1, -1));
        QTest::qWait(50);
        QVERIFY(menu->property("shown").toBool());
        QVERIFY(!m_root->property("isRenaming").toBool());
        QCOMPARE(m_parts->selection.names(), QByteArrayList{"a.txt"});
    }

    /// The view asks for what a drop does, and the menu for the same with a paste and with a new folder.
    void theDropsAndTheFolders()
    {
        QVERIFY(QDir(m_home->path()).mkdir(u"Desktop/Work"_s));
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s, u"c.txt"_s}) {
            write(u"Desktop/"_s + name, "1");
        }
        write(u"other/new.txt"_s, "1");
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        QVERIFY(m_root->property("acceptsFiles").toBool());
        QVERIFY(m_root->property("fileShare").value<QObject*>() == m_parts->drops.share());
        QTRY_COMPARE(m_root->property("sameDiskFolders").toList().size(), 1);
        const auto& files = m_parts->items.files();
        const auto idOf = [&files](const QByteArray& name) {
            return PhosphorServiceFiles::toText(files.entries()[size_t(files.rowOf(name))].id);
        };
        const auto exists = [this](const QString& path) {
            return QFile::exists(m_home->filePath(u"Desktop/"_s + path));
        };
        const auto ask = [this](const char* signal, const auto&... values) {
            return QMetaObject::invokeMethod(m_root.get(), signal, values...);
        };
        const QVariant work(QByteArray("Work"));
        const QVariantList paths{pathOf(u"other/new.txt"_s)};
        QVERIFY(ask("filesDropped", paths, false, 3.0, 2.0));
        QTRY_COMPARE(cellOf("new.txt"), QPointF(3, 2));
        QVERIFY(ask("filesDroppedInto", paths, false, work, idOf("Work")));
        QTRY_VERIFY(exists(u"Work/new.txt"_s));
        QVERIFY(ask("copyHereRequested", QVariantList{QByteArray("a.txt")}, 4.0, 1.0));
        QTRY_COMPARE(cellOf("a 2.txt"), QPointF(4, 1));
        QVERIFY(ask("copyIntoRequested", QVariantList{QByteArray("a.txt")}, work, idOf("Work")));
        QTRY_VERIFY(exists(u"Work/a.txt"_s));
        QVERIFY(ask("moveIntoRequested", QVariantList{QByteArray("a 2.txt")}, QStringList{idOf("a 2.txt")}, work,
                    idOf("Work")));
        QTRY_VERIFY(exists(u"Work/a 2.txt"_s) && !exists(u"a 2.txt"_s));

        auto* const menu = m_root->findChild<QObject*>(u"iconMenu"_s);
        QVERIFY(menu);
        QVERIFY(!menu->property("canPaste").toBool());
        m_parts->clipboard.files()->setContents(
            1, {{u"text/uri-list"_s, QUrl::fromLocalFile(m_home->filePath(u"Desktop/b.txt"_s)).toEncoded()}});
        QTRY_VERIFY(menu->property("canPaste").toBool());
        m_parts->selection.select({QByteArray("Work")});
        QVERIFY(QMetaObject::invokeMethod(menu, "pasteRequested"));
        QTRY_VERIFY(exists(u"Work/b.txt"_s));
        QVERIFY(exists(u"b.txt"_s));

        m_parts->selection.select({QByteArray("b.txt"), QByteArray("c.txt")});
        QVERIFY(QMetaObject::invokeMethod(menu, "newFolderRequested"));
        QTRY_VERIFY(exists(u"New folder/b.txt"_s) && exists(u"New folder/c.txt"_s));
        QTRY_VERIFY(m_root->property("isRenaming").toBool());
    }

    /// Nothing of the computer can start, so each entry gives a card with the name of what it was for.
    void theEntriesWithNoApp()
    {
        QHash<QByteArray, std::optional<QByteArray>> environment;
        for (const char* const name : {"XDG_DATA_DIRS", "XDG_CONFIG_DIRS", "PATH", "TERMINAL"}) {
            environment[name] = qEnvironmentVariableIsSet(name) ? std::optional(qgetenv(name)) : std::nullopt;
        }
        const auto restore = qScopeGuard([environment] {
            for (const auto& [name, value] : environment.asKeyValueRange()) {
                value ? qputenv(name.constData(), *value) : qunsetenv(name.constData());
            }
        });
        qputenv("XDG_DATA_DIRS", fileTypesOnly(m_home->filePath(u"none"_s)));
        for (const char* const name : {"XDG_CONFIG_DIRS", "PATH"}) {
            qputenv(name, pathOf(u"none"_s));
        }
        qputenv("TERMINAL", "");
        QVERIFY(QDir(m_home->path()).mkdir(u"Desktop/Work"_s));
        write(u"other/b.txt"_s, "1");
        QVERIFY(QFile::link(m_home->filePath(u"other/b.txt"_s), m_home->filePath(u"Desktop/link"_s)));
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(cellOf("link") != QPointF(-1, -1) && cellOf("Work") != QPointF(-1, -1));
        auto* const menu = m_root->findChild<QObject*>(u"iconMenu"_s);
        QVERIFY(menu);
        const auto labelAfter = [&](const QByteArray& name, const char* signal) {
            const qsizetype before = m_parts->tasks.tasks().size();
            m_parts->selection.select({name});
            QMetaObject::invokeMethod(menu, signal);
            (void)QTest::qWaitFor([&] {
                return m_parts->tasks.tasks().size() > before;
            });
            const QVariantList tasks = m_parts->tasks.tasks();
            return tasks.size() == before + 1 ? tasks.constLast().toMap().value(u"label"_s).toString() : u"none"_s;
        };
        QCOMPARE(labelAfter("link", "showInFilesRequested"), u"Desktop"_s);
        QCOMPARE(labelAfter("link", "showOriginalRequested"), u"other"_s);
        QCOMPARE(labelAfter("Work", "terminalRequested"), u"Work"_s);
        m_parts->selection.select({QByteArray("link")});
        const qsizetype before = m_parts->tasks.tasks().size();
        QVERIFY(QMetaObject::invokeMethod(menu, "openWithRequested", Q_ARG(QString, u"none.desktop"_s)));
        QTRY_COMPARE(m_parts->tasks.tasks().size(), before + 1);
        QCOMPARE(m_parts->tasks.tasks().constLast().toMap().value(u"label"_s).toString(), u"link"_s);
    }

    /// The menu waits for the actions of the app.
    void theMenuOfAnAppLink()
    {
        const QByteArray app =
            "[Desktop Entry]\nType=Application\nName=Edit\nActions=new;\nExec=true\n"
            "[Desktop Action new]\nName=New window\nExec=true --new\n";
        for (const QString& folder : {u"apps"_s, u"data/applications"_s}) {
            QVERIFY(QDir(m_home->path()).mkpath(folder));
            write(folder + u"/org.edit.desktop"_s, app);
        }
        write(u"Desktop/Edit.desktop"_s, app);
        write(u"Desktop/a.txt"_s, "1");
        m_catalog.pinned = {u"org.edit"_s};
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(cellOf("Edit.desktop") != QPointF(-1, -1) && cellOf("a.txt") != QPointF(-1, -1));
        auto* const menu = m_root->findChild<QObject*>(u"iconMenu"_s);
        QVERIFY(menu);
        // So long that only the answer can open it.
        QVERIFY(menu->parent()->setProperty("waitLimit", 60000));
        const auto open = [&](const QByteArray& name) {
            m_parts->selection.select({name});
            QVERIFY(QMetaObject::invokeMethod(m_root.get(), "menuRequested", Q_ARG(QPointF, pointIn(3, 1)),
                                              Q_ARG(bool, true)));
        };
        open("Edit.desktop");
        QVERIFY(!menu->property("shown").toBool());
        QTRY_VERIFY(menu->property("shown").toBool());
        QCOMPARE(menu->property("appActions").toList().size(), 1);
        QCOMPARE(menu->property("canPin").toBool(), true);
        QCOMPARE(menu->property("pinned").toBool(), true);
        QVERIFY(QMetaObject::invokeMethod(menu, "pinRequested", Q_ARG(bool, false)));
        QCOMPARE(m_catalog.pinned, QStringList());
        open("a.txt");
        QTRY_VERIFY(menu->property("shown").toBool());
        QCOMPARE(menu->property("appActions").toList().size(), 0);
        QCOMPARE(menu->property("canPin").toBool(), false);

        QSignalSpy offered(&m_parts->clipboard, &PhosphorShellApp::DesktopClipboard::textOffered);
        QVERIFY(QMetaObject::invokeMethod(menu, "copyPathRequested"));
        QCOMPARE(offered.size(), 1);
        QVERIFY(offered.at(0).at(0).toMap().value(u"text/plain"_s).toByteArray().endsWith("/Desktop/a.txt"));

        // The entries with a dialog ask on the monitor of the menu.
        auto& dialogs = m_parts->dialogs;
        QVERIFY(QMetaObject::invokeMethod(menu, "otherAppRequested"));
        QTRY_COMPARE(dialogs.kind(), u"OpenWith"_s);
        QCOMPARE(dialogs.monitor(), u"TEST-1"_s);
        dialogs.close(dialogs.number());
        QCOMPARE(menu->property("trashIsEmpty").toBool(), true);
        QVERIFY(QDir(m_home->path()).mkpath(u"data/Trash/files"_s));
        write(u"data/Trash/files/x"_s);
        QTRY_COMPARE(menu->property("trashIsEmpty").toBool(), false);
        QVERIFY(QMetaObject::invokeMethod(menu, "emptyTrashRequested"));
        QTRY_COMPARE(dialogs.kind(), u"EmptyTrash"_s);
        QCOMPARE(dialogs.monitor(), u"TEST-1"_s);
        dialogs.close(dialogs.number());
        QVERIFY(QMetaObject::invokeMethod(menu, "propertiesRequested"));
        QCOMPARE(dialogs.kind(), u"Properties"_s);
        QCOMPARE(dialogs.monitor(), u"TEST-1"_s);
        dialogs.close(dialogs.number());
        QVERIFY(QMetaObject::invokeMethod(menu, "linkRequested"));
        QTRY_COMPARE(contentOf(u"Desktop/Link to a.txt"_s), "1");
        m_parts->selection.select({QByteArray("Edit.desktop")});
        QVERIFY(QMetaObject::invokeMethod(menu, "launchingRequested", Q_ARG(bool, true)));
        QTRY_COMPARE(dialogs.kind(), u"AllowLaunch"_s);
        QCOMPARE(dialogs.monitor(), u"TEST-1"_s);
        // Without the dialog, so nothing starts.
        const auto info = dialogs.values().value(u"info"_s).value<PhosphorServiceFiles::AppLinkInfo>();
        dialogs.close(dialogs.number());
        m_parts->opener.links().allow("Edit.desktop", info.token);
        const auto mayLaunch = [this] {
            const auto& files = m_parts->items.files();
            return files.index(files.rowOf("Edit.desktop"))
                .data(PhosphorServiceFiles::DesktopFolderModel::MayLaunchRole)
                .toBool();
        };
        QTRY_VERIFY(mayLaunch());
        QVERIFY(QMetaObject::invokeMethod(menu, "launchingRequested", Q_ARG(bool, false)));
        QTRY_VERIFY(!mayLaunch());
        QCOMPARE(dialogs.number(), 0);

        // It does not wait without an end.
        QVERIFY(menu->parent()->setProperty("waitLimit", 0));
        open("Edit.desktop");
        QTRY_VERIFY(menu->property("shown").toBool());
        // The lock comes while the menu waits.
        open("Edit.desktop");
        QVERIFY(m_root->setProperty("isCovered", true));
        QTest::qWait(300);
        QVERIFY(!menu->property("shown").toBool());
        QVERIFY(m_root->setProperty("isCovered", false));
        m_parts->selection.select({QByteArray("a.txt")});
        m_window->requestActivate();
        QTRY_VERIFY(m_root->property("hasKeyboard").toBool());
        QTest::keyClick(m_window.get(), Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(offered.size(), 2);
        QTest::keyClick(m_window.get(), Qt::Key_Return, Qt::AltModifier);
        QCOMPARE(dialogs.kind(), u"Properties"_s);
    }

    void theKeysOfTheIcons()
    {
        write(u"Desktop/a.txt"_s, "1");
        write(u"Desktop/b.txt"_s, "2");
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1) && cellOf("b.txt") != QPointF(-1, -1));
        QTRY_VERIFY(cellOf(".") != QPointF(-1, -1)); // the trash
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        const auto pressBoth = [&] {
            QTest::keyClick(m_window.get(), Qt::Key_D, Qt::ControlModifier);
            QTest::keyClick(m_window.get(), Qt::Key_Delete);
            QTest::qWait(200);
        };
        // Nothing for the trash, for a name that is open, and for icons that the user does not see.
        m_parts->selection.select({QByteArray("a.txt"), QByteArray(".")});
        pressBoth();
        m_parts->selection.select({QByteArray("a.txt")});
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "renameSelected"));
        pressBoth();
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "focusIcons"));
        m_settings->setIconsShown(false);
        QTRY_VERIFY(m_parts->selection.names().isEmpty());
        m_parts->selection.select({QByteArray("a.txt")});
        QCOMPARE(m_parts->selection.names(), QByteArrayList{"a.txt"});
        pressBoth();
        // The field of another monitor is open.
        m_settings->setIconsShown(true);
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1));
        QVERIFY(m_root->setProperty("isNaming", true));
        m_parts->selection.select({QByteArray("a.txt")});
        pressBoth();
        QVERIFY(m_root->setProperty("isNaming", false));
        QCOMPARE(finished.size(), 0);
        QCOMPARE(contentOf(u"Desktop/a.txt"_s), "1");

        m_parts->selection.select({QByteArray("a.txt")});
        QTest::keyClick(m_window.get(), Qt::Key_D, Qt::ControlModifier);
        QTRY_COMPARE(contentOf(u"Desktop/a 2.txt"_s), "1");
        QTest::keyClick(m_window.get(), Qt::Key_Delete);
        QTRY_COMPARE(contentOf(u"data/Trash/files/a.txt"_s), "1");
        QCOMPARE(contentOf(u"Desktop/b.txt"_s), "2");
    }

    void aSortThatIsNotSaved()
    {
        write(u"Desktop/a.txt"_s, "12345");
        write(u"Desktop/b.txt"_s, "1");
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1));
        QVERIFY(m_parts->places.move({QByteArray("a.txt")}, u"TEST-1"_s, 2, 2));
        write(u"desktop.json"_s, "{ broken");
        auto* const menu = m_root->findChild<QObject*>(u"desktopMenu"_s);
        const QMetaEnum keys = menu->metaObject()->enumerator(menu->metaObject()->indexOfEnumerator("SortKey"));
        QVERIFY(QMetaObject::invokeMethod(menu, "sortRequested", Q_ARG(int, keys.keyToValue("Size"))));
        QCOMPARE(m_settings->sortKey(), DesktopSettings::SortKey::Name);
        QCOMPARE(cellOf("a.txt"), QPointF(2, 2));
        QCOMPARE(contentOf(u"desktop.json"_s), "{ broken");
    }

    void theSettingsOfTheMenu()
    {
        write(u"Desktop/a.txt"_s, "12345");
        write(u"Desktop/b.txt"_s, "1");
        QVERIFY(QDir(m_home->path()).mkdir(u"apps"_s));
        write(u"apps/org.phosphor_works.Facet.desktop"_s, "[Desktop Entry]\nType=Application\nName=Facet\nExec=true\n");
        makeWindow();
        if (QTest::currentTestFailed()) {
            return;
        }
        m_settings->setTrashShown(false);
        auto* const menu = m_root->findChild<QObject*>(u"desktopMenu"_s);
        const QMetaEnum keys = menu->metaObject()->enumerator(menu->metaObject()->indexOfEnumerator("SortKey"));
        QVERIFY(keys.isValid());
        const auto keyOf = [&](const char* name) {
            return keys.keyToValue(name);
        };
        const auto open = [&] {
            QVERIFY(QMetaObject::invokeMethod(m_root.get(), "menuRequested", Q_ARG(QPointF, pointIn(3, 3)),
                                              Q_ARG(bool, false)));
        };
        QTRY_COMPARE(cellOf("a.txt"), QPointF(0, 0));
        QTRY_COMPARE(cellOf("b.txt"), QPointF(0, 1));
        open();
        QCOMPARE(menu->property("sortKey").toInt(), keyOf("Name"));
        // The user moved an icon, so no order has the mark.
        QVERIFY(m_parts->places.move({QByteArray("a.txt")}, u"TEST-1"_s, 2, 2));
        open();
        QCOMPARE(menu->property("sortKey").toInt(), keyOf("NoSort"));

        const std::pair<const char*, DesktopSettings::SortKey> sorts[] = {{"Type", DesktopSettings::SortKey::Type},
                                                                          {"Date", DesktopSettings::SortKey::Date},
                                                                          {"Name", DesktopSettings::SortKey::Name},
                                                                          {"Size", DesktopSettings::SortKey::Size}};
        for (const auto& [name, key] : sorts) {
            QVERIFY(QMetaObject::invokeMethod(menu, "sortRequested", Q_ARG(int, keyOf(name))));
            QCOMPARE(m_settings->sortKey(), key);
            QCOMPARE(menu->property("sortKey").toInt(), keyOf(name));
        }
        QCOMPARE(cellOf("b.txt"), QPointF(0, 0)); // the smaller one
        QCOMPARE(cellOf("a.txt"), QPointF(0, 1));
        QVERIFY(QMetaObject::invokeMethod(menu, "reverseOrderRequested", Q_ARG(bool, true)));
        QCOMPARE(cellOf("a.txt"), QPointF(0, 0));

        const std::pair<const char*, const char*> switches[] = {
            {"arrangeAutomaticallyRequested", "arrangeAutomatically"},
            {"alignToGridRequested", "alignToGrid"},
            {"lockPlacesRequested", "lockPlaces"},
            {"previewsRequested", "previews"},
            {"trashShownRequested", "trashShown"},
            {"iconsShownRequested", "iconsShown"},
            {"foldersFirstRequested", "foldersFirst"}};
        for (const auto& [signal, property] : switches) {
            const bool on = !m_settings->property(property).toBool();
            QVERIFY(QMetaObject::invokeMethod(menu, signal, Q_ARG(bool, on)));
            QCOMPARE(m_settings->property(property).toBool(), on);
            QCOMPARE(menu->property(property).toBool(), on);
        }
        // The icons are hidden now, so the keys must get none of them.
        QVERIFY(!m_settings->iconsShown());
        QVERIFY(QMetaObject::invokeMethod(menu, "selectAllRequested"));
        QCOMPARE(m_parts->selection.names(), QByteArrayList());
        m_settings->setIconsShown(true);
        QTRY_COMPARE(m_parts->places.iconNames().size(), 3);
        QVERIFY(QMetaObject::invokeMethod(menu, "selectAllRequested"));
        QCOMPARE(m_parts->selection.names().size(), 3); // with the trash
        QVERIFY(QMetaObject::invokeMethod(menu, "iconSizeRequested", Q_ARG(int, 2)));
        QCOMPARE(m_settings->iconSize(), DesktopSettings::IconSize::Large);
        QCOMPARE(menu->property("iconSize").toInt(), 2);

        QSignalSpy wallpaper(m_root.get(), SIGNAL(wallpaperRequested()));
        QVERIFY(QMetaObject::invokeMethod(menu, "wallpaperRequested"));
        QCOMPARE(wallpaper.size(), 1);
        QCOMPARE(menu->property("hasDisplays").toBool(), true);
        QCOMPARE(menu->property("hasAppearance").toBool(), true);
    }

    /// No field is open for these, so the card tells the error.
    void aRenameWithNoField()
    {
        makeLayer();
        if (QTest::currentTestFailed()) {
            return;
        }
        QTRY_VERIFY(m_parts->items.isComplete());
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "renameRequested",
                                          Q_ARG(QVariant, QVariant(QByteArray("gone.txt"))),
                                          Q_ARG(QString, u"b.txt"_s)));
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"isRename"_s).toBool(), true);
        QCOMPARE(task.value(u"label"_s).toString(), u"gone.txt"_s);
        const QVariantList names{QByteArray("gone 1"), QByteArray("gone 2")};
        const QStringList ids{u"1:1"_s, u"1:2"_s};
        QVERIFY(QMetaObject::invokeMethod(m_root.get(), "renameAllRequested", Q_ARG(QVariantList, names),
                                          Q_ARG(QStringList, ids), Q_ARG(QString, u"b"_s)));
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 2);
        task = m_parts->tasks.tasks().constLast().toMap();
        QCOMPARE(task.value(u"count"_s).toInt(), 2);
        QCOMPARE(task.value(u"done"_s).toInt(), 0);
    }
};

int main(int argc, char** argv)
{
    // No test may reach the session of the user. Qt keeps the first connection, and a platform theme can make it.
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent");
    qputenv("QT_QPA_PLATFORMTHEME", "");
    QGuiApplication application(argc, argv);
    QTEST_SET_MAIN_SOURCE_PATH
    TestDesktopScene test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_desktop_scene.moc"
