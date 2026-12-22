// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The shell publishes the desktop appearance and must never read its own
// appearance socket. turnDesktopFollowOff(), which main.cpp calls before any
// QML loads, turns the follow off for the whole process. This test is a
// program of its own, because the switch is a property of the application.

#include "DesktopFollow.h"

#include <PhosphorIpc/IpcRouter.h>

#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtQml/QQmlExtensionPlugin>

#include <memory>

Q_IMPORT_QML_PLUGIN(Phosphor_DesignPlugin)

namespace {

// A window that reads the theme, with the follow at its default (on), as a
// scene has it before any binding of the shell runs.
const QByteArray kScene = QByteArrayLiteral(R"(
import QtQuick
import Phosphor.Design

Window {
    width: 120
    height: 80
    color: Theme.surface
    readonly property bool followDesktop: Theme.followDesktop
    readonly property bool desktopActive: Theme.desktopActive
}
)");

class Appearance : public QObject
{
    Q_OBJECT
public:
    Q_INVOKABLE QJsonObject get()
    {
        return QJsonObject{
            {QStringLiteral("version"), 1},
            {QStringLiteral("mode"), QStringLiteral("light")},
            {QStringLiteral("roles"), QJsonObject{{QStringLiteral("primary"), QStringLiteral("#ff336699")}}},
            {QStringLiteral("focusStop"), -1},
        };
    }
Q_SIGNALS:
    void changed(const QJsonObject& appearance);
};

struct Scene
{
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;
    bool show()
    {
        QQmlComponent component(&engine);
        component.setData(kScene, QUrl(QStringLiteral("scene.qml")));
        window.reset(qobject_cast<QQuickWindow*>(component.create()));
        if (!window) {
            qWarning().noquote() << component.errorString();
            return false;
        }
        QSignalSpy frames(window.get(), &QQuickWindow::frameSwapped);
        window->show();
        // The first frame, and the turns of the event loop after it.
        if (frames.isEmpty() && !frames.wait(5000)) {
            return false;
        }
        QTest::qWait(250);
        return true;
    }
};

} // namespace

class TestShellDesktopFollow : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void theShellProcessNeverOpensItsAppearanceSocket()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("phosphor-appearance.sock"));
        // The socket of the test isolation comes back, also when a check fails.
        const bool hadSocket = qEnvironmentVariableIsSet("PHOSPHOR_APPEARANCE_SOCKET");
        const QByteArray isolated = qgetenv("PHOSPHOR_APPEARANCE_SOCKET");
        const auto restoreSocket = qScopeGuard([&] {
            if (hadSocket)
                qputenv("PHOSPHOR_APPEARANCE_SOCKET", isolated);
            else
                qunsetenv("PHOSPHOR_APPEARANCE_SOCKET");
        });
        qputenv("PHOSPHOR_APPEARANCE_SOCKET", path.toUtf8());
        // The appearance socket of the shell, as main.cpp serves it.
        Appearance target;
        PhosphorIpc::IpcRouter router;
        int connections = 0;
        connect(&router, &PhosphorIpc::IpcRouter::connectionOpened, this, [&connections] {
            ++connections;
        });
        QVERIFY(router.registerTarget(QStringLiteral("appearance"), &target));
        QVERIFY(router.start(path));

        // Without the switch, a scene with the follow at its default reads
        // the socket: this is what the test must be able to see.
        {
            Scene scene;
            QVERIFY(scene.show());
            QTRY_VERIFY(scene.window->property("desktopActive").toBool());
            QCOMPARE(connections, 1);
        }
        QTRY_COMPARE(router.connectionCount(), 0);

        // With it: no connection from the start of the scene to its first
        // frame and after, although the theme still says that it follows.
        PhosphorShellApp::turnDesktopFollowOff(*qApp);
        Scene scene;
        QVERIFY(scene.show());
        QVERIFY(scene.window->property("followDesktop").toBool());
        QVERIFY(!scene.window->property("desktopActive").toBool());
        QCOMPARE(connections, 1);
        QCOMPARE(router.connectionCount(), 0);
    }
};

QTEST_MAIN(TestShellDesktopFollow)
#include "test_shell_desktop_follow.moc"
