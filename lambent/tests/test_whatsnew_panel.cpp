// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "WhatsNewController.h"
#include "version.h"

#include <PhosphorIpc/IpcEngine.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorPaths/SuiteDirectories.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

using PhosphorShellApp::WhatsNewController;

namespace {

bool writeFile(const QString& path, const QByteArray& contents)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

QQuickItem* findTextItem(QQuickItem* root, const QString& text)
{
    if (!root) {
        return nullptr;
    }
    if (root->property("text").toString() == text) {
        return root;
    }
    for (QQuickItem* child : root->childItems()) {
        if (QQuickItem* found = findTextItem(child, text)) {
            return found;
        }
    }
    return nullptr;
}

QByteArray sampleReleasesJson()
{
    return QByteArrayLiteral(R"json({
    "releases": [
        {
            "version": "0.2.0",
            "date": "2026-12-23",
            "highlights": [
                "New: Release notes panel opens from the drawer (#42)",
                "Fixed: Update toast stays non-modal"
            ]
        },
        {
            "version": "0.1.0",
            "date": "2026-12-01",
            "highlights": [
                "New: First Lambent release"
            ]
        }
    ]
})json");
}

} // namespace

class TestWhatsNewPanel final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(Lambent::APP_DIRECTORY_NAME);
    }

    void rendersNarrowPanelAndFailedStateWithZeroWarnings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString releasePath = dir.filePath(QStringLiteral("releases.json"));
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QVERIFY(writeFile(releasePath, sampleReleasesJson()));
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.1.0"})json"));

        WhatsNewController controller(statePath, releasePath, QStringLiteral("0.2.0"));
        controller.prepareForOpen();

        QStringList qmlWarnings;
        QQmlEngine engine;
        connect(&engine, &QQmlEngine::warnings, this, [&qmlWarnings](const QList<QQmlError>& errors) {
            for (const QQmlError& error : errors) {
                qmlWarnings.append(error.toString());
            }
        });

        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/WhatsNewPanel.qml")));
        QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));

        std::unique_ptr<QObject> rootObj(component.createWithInitialProperties({
            {QStringLiteral("releases"), controller.releases()},
            {QStringLiteral("failed"), false},
        }));
        QVERIFY2(rootObj != nullptr, qPrintable(component.errorString()));

        auto* panel = qobject_cast<QQuickItem*>(rootObj.get());
        QVERIFY(panel != nullptr);
        QCOMPARE(panel->implicitWidth(), 340.0);
        QCOMPARE(panel->implicitHeight(), 420.0);
        // Standalone panel does not clip ShellSurface's outer shadow.
        QVERIFY(!panel->clip());

        // Inside the drawer, the root clips to the drawer bounds.
        QVERIFY(panel->setProperty("inDrawer", true));
        QVERIFY(panel->clip());
        QVERIFY(panel->setProperty("inDrawer", false));
        QVERIFY(!panel->clip());

        auto* header = panel->findChild<QQuickItem*>(QStringLiteral("whatsNewHeader"));
        QVERIFY(header != nullptr);
        QCOMPARE(header->property("text").toString(), QStringLiteral("What is new"));
        QCOMPARE(header->property("canGoBack").toBool(), false);

        auto* notes = panel->findChild<QQuickItem*>(QStringLiteral("whatsNewReleaseNotes"));
        QVERIFY(notes != nullptr);
        QCOMPARE(notes->property("filterVisible").toBool(), false);
        QCOMPARE(notes->property("failed").toBool(), false);
        QVERIFY(notes->clip());

        // Failed state uses compact height and sets ReleaseNotes.failed.
        QVERIFY(panel->setProperty("failed", true));
        QCOMPARE(notes->property("failed").toBool(), true);
        QVERIFY(panel->implicitHeight() < 420.0);
        QVERIFY(panel->implicitHeight() > 0.0);

        // Restoring non-failed state restores 420 height.
        QVERIFY(panel->setProperty("failed", false));
        QCOMPARE(panel->implicitHeight(), 420.0);

        rootObj.reset();
        QCoreApplication::processEvents();
        QVERIFY2(qmlWarnings.isEmpty(), qPrintable(qmlWarnings.join(QLatin1Char('\n'))));
    }

    void escapeAndCloseDismissButInsideClickDoesNot()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString releasePath = dir.filePath(QStringLiteral("releases.json"));
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QVERIFY(writeFile(releasePath, sampleReleasesJson()));
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.1.0"})json"));

        QList<QUrl> openedUrls;
        WhatsNewController controller(statePath, releasePath, QStringLiteral("0.2.0"));
        controller.setUrlOpener([&openedUrls](const QUrl& url) {
            openedUrls.append(url);
        });
        controller.prepareForOpen();

        QStringList qmlWarnings;
        QQmlEngine engine;
        connect(&engine, &QQmlEngine::warnings, this, [&qmlWarnings](const QList<QQmlError>& errors) {
            for (const QQmlError& error : errors) {
                qmlWarnings.append(error.toString());
            }
        });

        QQmlComponent component(&engine);
        engine.rootContext()->setContextProperty(QStringLiteral("WhatsNew"), &controller);
        component.setData(R"qml(
import Lambent.Shell

WhatsNewPanel {
    releases: WhatsNew.releases
    failed: WhatsNew.failed
    inDrawer: true
    onIssueActivated: number => WhatsNew.openIssue(number)
}
)qml",
                          QUrl(QStringLiteral("qrc:/whatsnew-panel-interactive-test.qml")));
        QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));

        std::unique_ptr<QObject> rootObj(component.create());
        QVERIFY2(rootObj != nullptr, qPrintable(component.errorString()));

        auto* panel = qobject_cast<QQuickItem*>(rootObj.get());
        QVERIFY(panel != nullptr);

        QQuickWindow window;
        window.resize(340, 420);
        panel->setParentItem(window.contentItem());
        panel->setSize(QSizeF(340, 420));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        QSignalSpy closedSpy(panel, SIGNAL(closeRequested()));

        // Clicking inside the panel body does not dismiss it.
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(40, 200));
        QCoreApplication::processEvents();
        QCOMPARE(closedSpy.count(), 0);

        // Activating the rendered #42 link invokes WhatsNewController::openIssue("42").
        QQuickItem* issueText = nullptr;
        QTRY_VERIFY((issueText = findTextItem(panel, QStringLiteral("#42"))) != nullptr);
        QQuickItem* issueButton = issueText->parentItem();
        QVERIFY(issueButton != nullptr);
        QVERIFY(QMetaObject::invokeMethod(issueButton, "clicked"));
        QCOMPARE(openedUrls.size(), 1);
        QCOMPARE(openedUrls.first(), QUrl(QStringLiteral("https://github.com/phosphorworks/Lambent/issues/42")));
        QCOMPARE(closedSpy.count(), 0);

        // Focus the #42 link, then flip failed: true (which hides the list).
        // Escape must still close the panel without manual panel->forceActiveFocus().
        issueButton->forceActiveFocus();
        QVERIFY(panel->setProperty("failed", true));
        QCoreApplication::processEvents();
        QTest::keyClick(&window, Qt::Key_Escape);
        QCOMPARE(closedSpy.count(), 1);

        // Restore non-failed state, focus #42 again, then replace releases (rebuilding delegates).
        // Escape must still close the panel without manual panel->forceActiveFocus().
        QVERIFY(panel->setProperty("failed", false));
        QCoreApplication::processEvents();
        issueText = nullptr;
        QTRY_VERIFY((issueText = findTextItem(panel, QStringLiteral("#42"))) != nullptr);
        issueButton = issueText->parentItem();
        QVERIFY(issueButton != nullptr);
        issueButton->forceActiveFocus();
        controller.reloadState();
        QCoreApplication::processEvents();
        QTest::keyClick(&window, Qt::Key_Escape);
        QCOMPARE(closedSpy.count(), 2);

        // The panel itself has the focus after it opens. The keys that scroll work there at once.
        QVariantList manyReleases;
        for (int i = 40; i > 0; --i) {
            manyReleases.append(
                QVariantMap{{QStringLiteral("version"), QStringLiteral("1.%1.0").arg(i)},
                            {QStringLiteral("date"), QStringLiteral("2026-01-01")},
                            {QStringLiteral("highlights"), QStringList{QStringLiteral("New: a test")}}});
        }
        QVERIFY(panel->setProperty("releases", manyReleases));
        auto* releaseList = panel->findChild<QQuickItem*>(QStringLiteral("releaseList"));
        QVERIFY(releaseList != nullptr);
        QTRY_VERIFY(releaseList->property("contentHeight").toReal() > releaseList->height());
        panel->forceActiveFocus();
        const qreal top = releaseList->property("contentY").toReal();
        QTest::keyClick(&window, Qt::Key_PageDown);
        QTRY_VERIFY(releaseList->property("contentY").toReal() > top);

        // Close button also closes the panel.
        auto* closeButton = panel->findChild<QQuickItem*>(QStringLiteral("whatsNewCloseButton"));
        QVERIFY(closeButton != nullptr);
        QVERIFY(QMetaObject::invokeMethod(closeButton, "clicked"));
        QCOMPARE(closedSpy.count(), 3);

        panel->setParentItem(nullptr);
        rootObj.reset();
        QCoreApplication::processEvents();
        QVERIFY2(qmlWarnings.isEmpty(), qPrintable(qmlWarnings.join(QLatin1Char('\n'))));
    }

    void shellWiringSupportsANonModalStartupToast()
    {
        // Confirm shell.qml wires the startup toast, guard, and drawer.
        const QString shellPath = QFINDTESTDATA("../shell/shell.qml");
        QVERIFY(!shellPath.isEmpty());
        QFile shellFile(shellPath);
        QVERIFY(shellFile.open(QIODevice::ReadOnly | QIODevice::Text));
        const QByteArray shellSource = shellFile.readAll();

        for (const QByteArray& needle :
             {QByteArray("WhatsNewPanel {"), QByteArray("root._whatsNew.prepareForOpen()"),
              QByteArray("root._whatsNew.takeStartupToast()"), QByteArray("\"Updated to \" + toastRoot.version"),
              QByteArray("actionText: \"What is new\""), QByteArray("root._openingWhatsNew = true")}) {
            QVERIFY2(shellSource.contains(needle), needle.constData());
        }

        // Exercise the exact startup toast deferral, atomic transition, IPC router
        // invocation of show, toggle and hide, already-open snapshot preservation, and close reload.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString releasePath = dir.filePath(QStringLiteral("releases.json"));
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QVERIFY(writeFile(releasePath, sampleReleasesJson()));
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.1.0"})json"));

        WhatsNewController controller(statePath, releasePath, QStringLiteral("0.2.0"));
        PhosphorIpc::IpcRouter router;

        QStringList qmlWarnings;
        QQmlEngine engine;
        connect(&engine, &QQmlEngine::warnings, this, [&qmlWarnings](const QList<QQmlError>& errors) {
            for (const QQmlError& error : errors) {
                qmlWarnings.append(error.toString());
            }
        });
        PhosphorIpc::IpcEngine::install(&engine, &router);
        engine.rootContext()->setContextProperty(QStringLiteral("WhatsNew"), &controller);

        QQmlComponent harness(&engine);
        harness.setData(R"qml(
import QtQuick
import Phosphor.Design as Design
import Phosphor.Ipc
import Lambent.Shell

Item {
    id: root
    property string drawerId: "launcher"
    property string previousDrawerId: "launcher"
    property var drawerHistory: []
    property bool sessionLocked: true
    property bool modalActive: false
    property bool overviewActive: false
    property bool barBodyOpen: false
    property bool whatsNewToastChecked: false
    property bool openingWhatsNew: false
    property string toastVersion: ""
    property bool panelOpen: drawerId === "whats-new"
    property bool toastOpen: drawerId === "whats-new-toast"

    onDrawerIdChanged: {
        root.drawerHistory = root.drawerHistory.concat([root.drawerId]);
        const prev = root.previousDrawerId;
        root.previousDrawerId = root.drawerId;
        if (prev === "whats-new" && root.drawerId !== "whats-new")
            WhatsNew.reloadState();
        if (root.drawerId === "" && !root.whatsNewToastChecked)
            Qt.callLater(root.checkStartupToast);
    }
    onSessionLockedChanged: if (!sessionLocked && !whatsNewToastChecked) Qt.callLater(root.checkStartupToast)
    onModalActiveChanged: if (!modalActive && !whatsNewToastChecked) Qt.callLater(root.checkStartupToast)
    onOverviewActiveChanged: if (!overviewActive && !whatsNewToastChecked) Qt.callLater(root.checkStartupToast)
    onBarBodyOpenChanged: if (!barBodyOpen && !whatsNewToastChecked) Qt.callLater(root.checkStartupToast)

    function checkStartupToast(): void {
        if (root.whatsNewToastChecked)
            return;
        if (root.modalActive || root.sessionLocked)
            return;
        if (root.drawerId !== "" || root.overviewActive || root.barBodyOpen)
            return;
        root.whatsNewToastChecked = true;
        const version = WhatsNew.takeStartupToast();
        if (version !== "") {
            root.toastVersion = version;
            root.drawerId = "whats-new-toast";
        }
    }

    function openWhatsNew(): void {
        if (root.modalActive || root.sessionLocked)
            return;
        if (root.drawerId !== "whats-new") {
            root.openingWhatsNew = true;
            try {
                WhatsNew.prepareForOpen();
            } finally {
                root.openingWhatsNew = false;
            }
        }
        root.drawerId = "whats-new";
    }
    function toggleWhatsNew(): void {
        if (root.drawerId === "whats-new")
            root.drawerId = "";
        else
            root.openWhatsNew();
    }
    function closeWhatsNew(): void {
        if (root.drawerId === "whats-new")
            root.drawerId = "";
    }

    Component.onCompleted: Qt.callLater(root.checkStartupToast)

    Connections {
        target: WhatsNew
        function onHasUnseenChanged(): void {
            if (!root.openingWhatsNew && !WhatsNew.hasUnseen && root.drawerId === "whats-new-toast")
                root.drawerId = "";
        }
    }

    Design.Toast {
        id: toast
        objectName: "startupToast"
        shown: root.toastOpen
        duration: 0
        text: "Updated to " + root.toastVersion
        actionText: "What is new"
        onAction: root.openWhatsNew()
    }

    WhatsNewPanel {
        id: panel
        objectName: "harnessWhatsNewPanel"
        visible: root.panelOpen
        inDrawer: true
        failed: WhatsNew.failed
        onCloseRequested: root.closeWhatsNew()

        Component.onCompleted: {
            panel.releases = WhatsNew.releases;
        }

        Connections {
            target: WhatsNew
            function onReleasesChanged(): void {
                if (root.drawerId === "whats-new")
                    panel.releases = WhatsNew.releases;
            }
        }
    }

    IpcTarget {
        target: "panels"
        function show(id: string): void { if (id === "whats-new") root.openWhatsNew(); }
        function toggle(id: string): void { if (id === "whats-new") root.toggleWhatsNew(); }
        function hide(id: string): void { if (id === "whats-new") root.closeWhatsNew(); }
    }
}
)qml",
                        QUrl(QStringLiteral("qrc:/whatsnew-shell-harness.qml")));
        QVERIFY2(harness.status() == QQmlComponent::Ready, qPrintable(harness.errorString()));

        std::unique_ptr<QObject> rootObj(harness.create());
        QVERIFY2(rootObj != nullptr, qPrintable(harness.errorString()));
        QCoreApplication::processEvents();

        // Locked + busy drawer: startup toast is deferred and NOT burned.
        QCOMPARE(rootObj->property("whatsNewToastChecked").toBool(), false);
        QCOMPARE(rootObj->property("toastOpen").toBool(), false);
        QCOMPARE(rootObj->property("panelOpen").toBool(), false);
        QVERIFY(controller.hasUnseen());

        // Unlock while drawer is still busy: still deferred.
        QVERIFY(rootObj->setProperty("sessionLocked", false));
        QCoreApplication::processEvents();
        QCOMPARE(rootObj->property("whatsNewToastChecked").toBool(), false);
        QCOMPARE(rootObj->property("toastOpen").toBool(), false);

        // Close busy drawer: startup toast shows now (non-modal, panel stays closed).
        QVERIFY(rootObj->setProperty("drawerId", QString()));
        QTRY_COMPARE(rootObj->property("toastOpen").toBool(), true);
        QCOMPARE(rootObj->property("panelOpen").toBool(), false);
        QCOMPARE(rootObj->property("toastVersion").toString(), QStringLiteral("0.2.0"));
        QVERIFY(controller.hasUnseen());

        // Clicking toast action transitions atomically from "whats-new-toast" to "whats-new"
        // without an intermediate empty drawerId bounce.
        QVERIFY(rootObj->setProperty("drawerHistory", QVariantList{}));
        auto* toastItem = rootObj->findChild<QQuickItem*>(QStringLiteral("startupToast"));
        QVERIFY(toastItem != nullptr);
        QVERIFY(QMetaObject::invokeMethod(toastItem, "action"));
        QCOMPARE(rootObj->property("panelOpen").toBool(), true);
        QCOMPARE(rootObj->property("toastOpen").toBool(), false);
        QCOMPARE(rootObj->property("drawerHistory").toList(), QVariantList{QStringLiteral("whats-new")});
        QVERIFY(!controller.hasUnseen());
        const QVariantList openedReleases = controller.releases();
        QVERIFY(!openedReleases.isEmpty());
        QCOMPARE(openedReleases.first().toMap().value(QStringLiteral("unseen")).toBool(), true);

        // Calling show while already open does NOT overwrite the snapshotted unseen markers.
        QVERIFY(router.listTargets().contains(QStringLiteral("panels")));
        const auto invokeVerb = [&router](const QString& verb) -> QString {
            PhosphorIpc::IpcRouter::InvokeOutcome outcome = PhosphorIpc::IpcRouter::InvokeOutcome::InvokeFailed;
            QString err;
            router.invoke(QStringLiteral("panels"), verb, {QStringLiteral("whats-new")}, &outcome, &err);
            return outcome == PhosphorIpc::IpcRouter::InvokeOutcome::Ok
                ? QString()
                : QStringLiteral("%1 failed: %2").arg(verb, err);
        };
        QString invokeErr = invokeVerb(QStringLiteral("show"));
        QVERIFY2(invokeErr.isEmpty(), qPrintable(invokeErr));
        QCOMPARE(rootObj->property("panelOpen").toBool(), true);
        const QVariantList afterOpen = controller.releases();
        QVERIFY(!afterOpen.isEmpty());
        QCOMPARE(afterOpen.first().toMap().value(QStringLiteral("unseen")).toBool(), true);

        // Closing via IPC `hide` triggers reloadState() and clears unseen markers in controller,
        // while the closing panel keeps its snapshotted unseen markers frozen during fade-out.
        auto* panelItem = rootObj->findChild<QQuickItem*>(QStringLiteral("harnessWhatsNewPanel"));
        QVERIFY(panelItem != nullptr);
        invokeErr = invokeVerb(QStringLiteral("hide"));
        QVERIFY2(invokeErr.isEmpty(), qPrintable(invokeErr));
        QCOMPARE(rootObj->property("panelOpen").toBool(), false);
        const QVariantList afterHide = controller.releases();
        QVERIFY(!afterHide.isEmpty());
        QCOMPARE(afterHide.first().toMap().value(QStringLiteral("unseen")).toBool(), false);
        const QVariantList frozenPanelReleases = panelItem->property("releases").toList();
        QVERIFY(!frozenPanelReleases.isEmpty());
        QCOMPARE(frozenPanelReleases.first().toMap().value(QStringLiteral("unseen")).toBool(), true);

        // Reset unseen state on disk and verify IPC `show`, `hide`, and `toggle`.
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.2.0"})json"));
        controller.reloadState();
        QVERIFY(controller.hasUnseen());

        invokeErr = invokeVerb(QStringLiteral("show"));
        QVERIFY2(invokeErr.isEmpty(), qPrintable(invokeErr));
        QCOMPARE(rootObj->property("panelOpen").toBool(), true);
        QVERIFY(!controller.hasUnseen());
        const QVariantList afterShow = controller.releases();
        QVERIFY(!afterShow.isEmpty());
        QCOMPARE(afterShow.first().toMap().value(QStringLiteral("unseen")).toBool(), true);

        invokeErr = invokeVerb(QStringLiteral("hide"));
        QVERIFY2(invokeErr.isEmpty(), qPrintable(invokeErr));
        QCOMPARE(rootObj->property("panelOpen").toBool(), false);

        invokeErr = invokeVerb(QStringLiteral("toggle"));
        QVERIFY2(invokeErr.isEmpty(), qPrintable(invokeErr));
        QCOMPARE(rootObj->property("panelOpen").toBool(), true);
        invokeErr = invokeVerb(QStringLiteral("toggle"));
        QVERIFY2(invokeErr.isEmpty(), qPrintable(invokeErr));
        QCOMPARE(rootObj->property("panelOpen").toBool(), false);

        // External mark-seen + reloadState() auto-dismisses an open startup toast.
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.1.0","lastNotifiedVersion":"0.2.0"})json"));
        controller.reloadState();
        QVERIFY(controller.hasUnseen());
        QVERIFY(rootObj->setProperty("drawerId", QStringLiteral("whats-new-toast")));
        QCOMPARE(rootObj->property("toastOpen").toBool(), true);
        QVERIFY(writeFile(statePath, R"json({"lastSeenVersion":"0.2.0","lastNotifiedVersion":"0.2.0"})json"));
        controller.reloadState();
        QVERIFY(!controller.hasUnseen());
        QCOMPARE(rootObj->property("toastOpen").toBool(), false);

        rootObj.reset();
        QCoreApplication::processEvents();
        QVERIFY2(qmlWarnings.isEmpty(), qPrintable(qmlWarnings.join(QLatin1Char('\n'))));
    }
};

QTEST_MAIN(TestWhatsNewPanel)

#include "test_whatsnew_panel.moc"
