// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// When the launcher closes for an app that it starts, and when it drops the start.

#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;

/// The part of LauncherController that the component uses.
class FakeCatalog : public QObject
{
    Q_OBJECT

public:
    int cancels = 0;

    Q_INVOKABLE void cancelStart()
    {
        ++cancels;
    }

Q_SIGNALS:
    void appStarted();
};

class TestLauncherStart : public QObject
{
    Q_OBJECT

    static QVariant spec(const QString& id, int revision)
    {
        return QVariantMap{{u"id"_s, id}, {u"revision"_s, revision}};
    }

private Q_SLOTS:
    void theDrawerAndTheStart()
    {
        QQmlEngine engine;
        FakeCatalog catalog;
        QQmlComponent component(&engine, QUrl(u"qrc:/qt/qml/Lambent/Shell/LauncherStart.qml"_s));
        const std::unique_ptr<QObject> start(
            component.createWithInitialProperties({{u"drawerSpec"_s, QVariant::fromValue(nullptr)},
                                                   {u"catalog"_s, QVariant::fromValue<QObject*>(&catalog)}}));
        QVERIFY2(start, qPrintable(component.errorString()));
        QSignalSpy close(start.get(), SIGNAL(closeRequested()));
        const auto show = [&](const QVariant& next) {
            catalog.cancels = 0;
            start->setProperty("drawerSpec", next);
            return catalog.cancels;
        };

        // The dock starts an app, and no launcher is open.
        Q_EMIT catalog.appStarted();
        QCOMPARE(close.size(), 0);

        show(spec(u"launcher"_s, 1));
        catalog.cancels = 0;
        Q_EMIT catalog.appStarted();
        QCOMPARE(close.size(), 1);
        QCOMPARE(catalog.cancels, 0);

        // It opens again, such as on another monitor.
        QCOMPARE(show(spec(u"launcher"_s, 2)), 1);
        // Another panel takes its place.
        QCOMPARE(show(spec(u"calendar"_s, 3)), 1);
        Q_EMIT catalog.appStarted();
        QCOMPARE(close.size(), 1);
        show(spec(u"launcher"_s, 4));
        QCOMPARE(show(QVariant::fromValue(nullptr)), 1);
    }
};

QTEST_MAIN(TestLauncherStart)

#include "test_launcher_start.moc"
