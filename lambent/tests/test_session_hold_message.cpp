// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// SessionHoldMessage.qml with a fake SessionEnd and a fake popout host.

#include <PhosphorPopout/PopoutRequest.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QScreen>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#include <memory>

class FakeEnd final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool asking MEMBER asking NOTIFY messageChanged)
    Q_PROPERTY(QString action MEMBER action NOTIFY messageChanged)
    Q_PROPERTY(QVariantList holders MEMBER holders NOTIFY messageChanged)

public:
    Q_INVOKABLE void ask(const QString& what)
    {
        calls.append(QStringLiteral("ask ") + what);
        action = what;
    }
    Q_INVOKABLE void goOn()
    {
        calls.append(QStringLiteral("goOn"));
        show(false);
    }
    Q_INVOKABLE void cancel()
    {
        calls.append(QStringLiteral("cancel"));
        show(false);
    }
    void show(bool now, const QString& name = QStringLiteral("Notes"))
    {
        asking = now;
        if (now) {
            holders = {QVariantMap{{QStringLiteral("name"), name}}};
        }
        Q_EMIT messageChanged();
    }

    bool asking = false;
    QString action;
    QVariantList holders;
    QStringList calls;

Q_SIGNALS:
    void messageChanged();
    void failed(const QString& action, const QString& reason);
};

class FakePopouts final : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE QString open(const QVariantMap& request)
    {
        requests.append(request);
        return refuses ? QString() : QStringLiteral("handle-%1").arg(requests.size());
    }
    Q_INVOKABLE void close(const QString& handle)
    {
        closed.append(handle);
    }

    bool refuses = false;
    QList<QVariantMap> requests;
    QStringList closed;

Q_SIGNALS:
    void popoutClosed(const QString& popoutId, const QString& handle);
};

class TestSessionHoldMessage : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_config.isValid());
        PhosphorTheme::AppearanceStore::setSingletonPath(m_config.filePath(QStringLiteral("appearance.json")));
    }
    void init()
    {
        m_end = std::make_unique<FakeEnd>();
        m_popouts = std::make_unique<FakePopouts>();
        m_engine = std::make_unique<QQmlEngine>();
        m_warnings.clear();
        connect(m_engine.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError>& errors) {
            for (const QQmlError& error : errors) {
                m_warnings.append(error.toString());
            }
        });
        QQmlComponent component(m_engine.get(),
                                QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/SessionHoldMessage.qml")));
        const QJSValue screenNamed = m_engine->evaluate(QStringLiteral("(name => ({ screen: name }))"));
        m_message.reset(component.createWithInitialProperties(
            {{QStringLiteral("sessionEnd"), QVariant::fromValue<QObject*>(m_end.get())},
             {QStringLiteral("popouts"), QVariant::fromValue<QObject*>(m_popouts.get())},
             {QStringLiteral("screenNamed"), QVariant::fromValue(screenNamed)}}));
        QVERIFY2(m_message, qPrintable(component.errorString()));
    }
    void cleanup()
    {
        m_message.reset();
        m_engine.reset();
        QCOMPARE(m_warnings, QStringList{});
    }

    // One message, on the monitor of the menu, as long as something holds the action.
    void theMessageFollowsTheEndOfTheSession()
    {
        const QSignalSpy opening(m_message.get(), SIGNAL(opening()));
        ask(QStringLiteral("reboot"), QStringLiteral("DP-2"));
        QCOMPARE(m_end->calls, QStringList{QStringLiteral("ask reboot")});
        QCOMPARE(m_popouts->requests.size(), 0);

        m_end->show(true);
        QCOMPARE(m_popouts->requests.size(), 1);
        QCOMPARE(opening.size(), 1);
        const QVariantMap request = m_popouts->requests.first();
        QCOMPARE(request.value(QStringLiteral("targetScreen")).toMap().value(QStringLiteral("screen")).toString(),
                 QStringLiteral("DP-2"));
        QCOMPARE(request.value(QStringLiteral("anchor")).toInt(), int(PhosphorPopout::Anchor::ScreenCenter));
        QCOMPARE(request.value(QStringLiteral("exclusive")).toInt(), int(PhosphorPopout::ExclusiveMode::Modal));
        const std::unique_ptr<QObject> surface = content();
        QVERIFY(surface);
        QCOMPARE(surface->property("action").toString(), QStringLiteral("reboot"));
        QCOMPARE(surface->property("holders").toList(), m_end->holders);

        // Another holder changes the message that shows.
        m_end->show(true, QStringLiteral("Mail"));
        QCOMPARE(m_popouts->requests.size(), 1);
        QCOMPARE(surface->property("holders").toList(), m_end->holders);

        // The last one lets go.
        m_end->show(false);
        QCOMPARE(m_popouts->closed, QStringList{QStringLiteral("handle-1")});
        QCOMPARE(m_end->calls.size(), 1);
    }

    void theMessageHasTheTextSizeOfTheUser()
    {
        // The shell holds one, which gives the text size of the user to the design.
        QQmlComponent component(m_engine.get());
        component.setData("import Phosphor.Widgets\nThemeSync {}", QUrl());
        const std::unique_ptr<QObject> sync(component.create());
        QVERIFY2(sync, qPrintable(component.errorString()));
        auto* const store = PhosphorTheme::AppearanceStore::create(nullptr, nullptr);
        m_end->show(true);
        const std::unique_ptr<QObject> surface = content();
        QVERIFY(surface);
        QVERIFY(store->setValue(QStringLiteral("textScale"), 115));
        QCOMPARE(surface->property("textScale").toDouble(), 1.15);
        QVERIFY(store->setValue(QStringLiteral("textScale"), 100));
        QCOMPARE(surface->property("textScale").toDouble(), 1.0);
    }

    void theAnswersReachTheEndOfTheSession_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QString>("call");
        QTest::newRow("anyway") << QByteArray("accepted") << QStringLiteral("goOn");
        QTest::newRow("cancel") << QByteArray("rejected") << QStringLiteral("cancel");
    }
    void theAnswersReachTheEndOfTheSession()
    {
        QFETCH(const QByteArray, answer);
        QFETCH(const QString, call);
        m_end->show(true);
        const std::unique_ptr<QObject> surface = content();
        QVERIFY(surface);
        QVERIFY(QMetaObject::invokeMethod(surface.get(), answer.constData()));
        QCOMPARE(m_end->calls, QStringList{call});
        QCOMPARE(m_popouts->closed, QStringList{QStringLiteral("handle-1")});
        // The host tells it after the message is gone. That is no second answer.
        Q_EMIT m_popouts->popoutClosed(QStringLiteral("session-hold"), QStringLiteral("handle-1"));
        QCOMPARE(m_end->calls.size(), 1);
    }

    // Something else closes the message. A late word about the message before does not close the new one.
    void theHostClosesTheMessage()
    {
        m_end->show(true);
        m_end->show(false);
        m_end->show(true);
        QCOMPARE(m_popouts->requests.size(), 2);
        Q_EMIT m_popouts->popoutClosed(QStringLiteral("session-hold"), QStringLiteral("handle-1"));
        Q_EMIT m_popouts->popoutClosed(QStringLiteral("polkit"), QStringLiteral("handle-9"));
        QVERIFY(m_end->calls.isEmpty());
        Q_EMIT m_popouts->popoutClosed(QStringLiteral("session-hold"), QStringLiteral("handle-2"));
        QCOMPARE(m_end->calls, QStringList{QStringLiteral("cancel")});
    }

    // The menu never fails without a word.
    void theMessageCannotOpen()
    {
        const QSignalSpy failed(m_message.get(), SIGNAL(failed(QString, QString)));
        m_popouts->refuses = true;
        ask(QStringLiteral("poweroff"), QString());
        m_end->show(true);
        QVERIFY(m_popouts->requests.first().value(QStringLiteral("targetScreen")).isNull());
        QCOMPARE(m_end->calls, (QStringList{QStringLiteral("ask poweroff"), QStringLiteral("cancel")}));
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed.first(),
                 (QVariantList{QStringLiteral("Could not shut down"), QStringLiteral("A program is blocking it.")}));
    }

    void aFailureHasTheNameOfTheAction_data()
    {
        QTest::addColumn<QString>("title");
        QTest::newRow("logout") << QStringLiteral("Could not log out");
        QTest::newRow("reboot") << QStringLiteral("Could not restart");
        QTest::newRow("poweroff") << QStringLiteral("Could not shut down");
        QTest::newRow("suspend") << QStringLiteral("Could not sleep");
        QTest::newRow("hibernate") << QStringLiteral("Could not hibernate");
    }
    void aFailureHasTheNameOfTheAction()
    {
        QFETCH(const QString, title);
        const QSignalSpy failed(m_message.get(), SIGNAL(failed(QString, QString)));
        Q_EMIT m_end->failed(QString::fromLatin1(QTest::currentDataTag()), QStringLiteral("No answer"));
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed.first(), (QVariantList{title, QStringLiteral("No answer")}));
    }

private:
    void ask(const QString& action, const QString& screen)
    {
        QVERIFY(QMetaObject::invokeMethod(m_message.get(), "ask", Q_ARG(QString, action), Q_ARG(QString, screen)));
    }
    /// What the last request shows, made as LayerPopoutTransport makes it: in the root context of the engine.
    std::unique_ptr<QObject> content()
    {
        const QVariantMap request = m_popouts->requests.last();
        auto* const component = request.value(QStringLiteral("content")).value<QQmlComponent*>();
        return std::unique_ptr<QObject>(
            component ? component->createWithInitialProperties(request.value(QStringLiteral("props")).toMap(),
                                                               m_engine->rootContext())
                      : nullptr);
    }

    QTemporaryDir m_config;
    std::unique_ptr<FakeEnd> m_end;
    std::unique_ptr<FakePopouts> m_popouts;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QObject> m_message;
    QStringList m_warnings;
};

QTEST_MAIN(TestSessionHoldMessage)
#include "test_session_hold_message.moc"
