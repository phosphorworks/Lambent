// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The QML of the desktop with the real parts behind it, in a home folder of its own: the cards above the windows, and
// what the layer of a monitor shows and asks.

#include "AppStarter.h"
#include "DesktopParts.h"
#include "DesktopSettings.h"

#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorServiceFiles/QmlRegistration.h>
#include <PhosphorShell/PanelWindow.h>
#include <PhosphorShell/QmlRegistration.h>
#include <PhosphorShell/ScreenModel.h>
#include <PhosphorShellLauncher/AppsProvider.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QLocale>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QScreen>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <chrono>
#include <cstdio>
#include <memory>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::FileClipboard;
using PhosphorShell::PanelWindow;
using PhosphorShellApp::AppStarter;
using PhosphorShellApp::DesktopParts;
using PhosphorShellApp::DesktopSettings;
using PhosphorShellApp::FileTaskValues::Transfer;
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
    TestScreens m_screens;
    std::unique_ptr<PhosphorShell::ScreenModel> m_screenModel;
    TestShell m_shell;
    TestEffects m_effects;
    TestBar m_bar;
    TestLayer m_layer;
    std::unique_ptr<QQmlEngine> m_engine;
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
        context.setContextProperty(u"DesktopSettings"_s, m_settings.get());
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
    }
    void cleanup()
    {
        m_root.reset();
        m_engine.reset();
        m_parts.reset();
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

QTEST_MAIN(TestDesktopScene)
#include "test_desktop_scene.moc"
