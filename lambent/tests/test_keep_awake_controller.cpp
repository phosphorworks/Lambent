// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Keep awake against a Phosphor and a clock of the test.

#include "IdleController.h"
#include "IdleHolds.h"
#include "KeepAwakeController.h"

#include <QHash>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include <deque>
#include <memory>
#include <optional>

using namespace PhosphorShellApp;
using Done = std::expected<void, KeepAwakeController::Error>;

class TestKeepAwakeController : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_now = QDateTime(QDate(2026, 12, 23), QTime(10, 24), QTimeZone::UTC);
        m_connected = true;
        m_asked.clear();
        m_atPhosphor.clear();
        m_lastId = 0;
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_idle = std::make_unique<IdleController>(m_dir->filePath(QStringLiteral("idle.json")),
                                                  IdleController::PowerBackend{});
        m_holds = std::make_unique<IdleHolds>(m_idle.get(), QDBusConnection(QStringLiteral("no bus")),
                                              IdleHolds::Phosphor{.isCompositor =
                                                                      [] {
                                                                          return true;
                                                                      },
                                                                  .isConnected =
                                                                      [this] {
                                                                          return m_connected;
                                                                      },
                                                                  .inhibit =
                                                                      [this](const QString& reason, auto done) {
                                                                          m_asked.push_back({reason, std::move(done)});
                                                                      },
                                                                  .release =
                                                                      [this](const QString& id) {
                                                                          QVERIFY(m_atPhosphor.remove(id));
                                                                      }});
        m_awake = std::make_unique<KeepAwakeController>(*m_holds);
        m_awake->setClock([this] {
            return m_now;
        });
    }

    void cleanup()
    {
        m_awake.reset();
        m_holds.reset();
        m_idle.reset();
    }

    // Phosphor decides if the hold exists.
    void itIsOnOnlyAfterPhosphorConfirms()
    {
        QSignalSpy changed(m_awake.get(), &KeepAwakeController::changed);
        const auto done = turnOn(0);
        QVERIFY(!m_awake->isOn());
        QVERIFY(m_awake->isStarting());
        QVERIFY(!done->has_value());
        QCOMPARE(changed.count(), 0);

        confirm();
        QVERIFY(m_awake->isOn());
        QVERIFY(!m_awake->isStarting());
        QVERIFY(!m_awake->until().isValid());
        QVERIFY(done->has_value() && (*done)->has_value());
        QCOMPARE(changed.count(), 1);
        QVERIFY(m_idle->isInhibited());
        QCOMPARE(m_atPhosphor.size(), 1);

        m_awake->turnOff();
        QVERIFY(!m_awake->isOn());
        QCOMPARE(changed.count(), 2);
        nothingHolds();
    }

    void aRefusalLeavesItOff()
    {
        QSignalSpy changed(m_awake.get(), &KeepAwakeController::changed);
        QSignalSpy lost(m_awake.get(), &KeepAwakeController::lost);
        const auto done = turnOn(30);
        refuse();
        QVERIFY(done->has_value());
        QCOMPARE((*done)->error().text, QStringLiteral("There are 256 holds already."));
        QVERIFY(!(*done)->error().isCanceled);
        QVERIFY(!m_awake->isOn());
        QVERIFY(!m_awake->isStarting());
        QCOMPARE(changed.count(), 0);
        QCOMPARE(lost.count(), 0);
        nothingHolds();

        // The next try asks again.
        (void)turnOn(0);
        confirm();
        QVERIFY(m_awake->isOn());
    }

    void itEndsAtItsTime()
    {
        (void)turnOn(30);
        confirm();
        QCOMPARE(m_awake->until(), m_now.addSecs(1800));
        m_now = m_now.addSecs(1799);
        m_awake->check();
        QVERIFY(m_awake->isOn());
        m_now = m_now.addSecs(1);
        m_awake->check();
        QVERIFY(!m_awake->isOn());
        QVERIFY(!m_awake->until().isValid());
        nothingHolds();
    }

    // A new time changes the end, and the hold stays.
    void aNewTimeReplacesTheEnd()
    {
        (void)turnOn(30);
        confirm();
        const auto hold = m_atPhosphor;
        const auto done = turnOn(120);
        QVERIFY(done->has_value() && (*done)->has_value());
        QCOMPARE(m_awake->until(), m_now.addSecs(7200));
        (void)turnOn(0);
        QVERIFY(m_awake->isOn());
        QVERIFY(!m_awake->until().isValid());
        QVERIFY(m_asked.empty());
        QCOMPARE(m_atPhosphor, hold);
    }

    void theLastCallBeforeTheAnswerDecidesTheEnd()
    {
        const auto first = turnOn(30);
        const auto second = turnOn(60);
        QCOMPARE(m_asked.size(), 1U);
        confirm();
        QVERIFY(first->has_value() && (*first)->has_value());
        QVERIFY(second->has_value() && (*second)->has_value());
        QCOMPARE(m_awake->until(), m_now.addSecs(3600));
    }

    void anOffBeforeTheAnswerLeavesNoHold()
    {
        const auto done = turnOn(0);
        m_awake->turnOff();
        QVERIFY(done->has_value() && !(*done)->has_value());
        QVERIFY((*done)->error().isCanceled);
        QVERIFY(!m_awake->isStarting());
        // Phosphor confirms too late.
        confirm();
        QVERIFY(!m_awake->isOn());
        nothingHolds();
        // The next refusal is one of Phosphor again.
        const auto next = turnOn(0);
        refuse();
        QVERIFY(!(*next)->error().isCanceled);
    }

    // The computer sleeps while Phosphor answers.
    void anEndBeforeTheAnswerLeavesNoHold()
    {
        (void)turnOn(1);
        m_now = m_now.addSecs(3600);
        confirm();
        QVERIFY(!m_awake->isOn());
        nothingHolds();
    }

    void aNewConnectionAsksAgain()
    {
        QSignalSpy changed(m_awake.get(), &KeepAwakeController::changed);
        QSignalSpy lost(m_awake.get(), &KeepAwakeController::lost);
        (void)turnOn(30);
        confirm();
        const QDateTime until = m_awake->until();

        reconnect();
        confirm();
        QVERIFY(m_awake->isOn());
        QCOMPARE(m_awake->until(), until);
        QCOMPARE(m_atPhosphor.size(), 1);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(lost.count(), 0);

        // With no hold at Phosphor, the switch must not stay on.
        reconnect();
        refuse();
        QVERIFY(!m_awake->isOn());
        QCOMPARE(changed.count(), 2);
        QCOMPARE(lost.count(), 1);
        nothingHolds();
    }

    // An app and a command have holds of their own.
    void otherHoldsStay()
    {
        const QString app =
            m_holds->add({.app = QStringLiteral("app"), .reason = {}, .source = IdleHolds::Source::Portal});
        confirm();
        (void)turnOn(0);
        confirm();
        QCOMPARE(m_atPhosphor.size(), 2);
        m_awake->turnOff();
        QVERIFY(m_holds->contains(app));
        QVERIFY(m_idle->isInhibited());
        (void)turnOn(0);
        confirm();
        QVERIFY(m_holds->release(app));
        QVERIFY(m_awake->isOn());
        QVERIFY(m_idle->isInhibited());
    }

    void itsEndEndsTheHold()
    {
        (void)turnOn(0);
        confirm();
        m_awake.reset();
        nothingHolds();
    }

private:
    struct Asked
    {
        QString reason;
        std::function<void(std::expected<QString, QString>)> done;
    };

    std::shared_ptr<std::optional<Done>> turnOn(int minutes)
    {
        auto result = std::make_shared<std::optional<Done>>();
        m_awake->turnOnFor(minutes, [result](Done done) {
            *result = std::move(done);
        });
        return result;
    }
    Asked takeAsked()
    {
        Asked asked = std::move(m_asked.front());
        m_asked.pop_front();
        return asked;
    }
    void confirm()
    {
        QVERIFY(!m_asked.empty());
        const Asked asked = takeAsked();
        const QString id = QStringLiteral("phosphor-%1").arg(++m_lastId);
        m_atPhosphor.insert(id, asked.reason);
        asked.done(id);
    }
    void refuse()
    {
        QVERIFY(!m_asked.empty());
        takeAsked().done(std::unexpected(QStringLiteral("There are 256 holds already.")));
    }
    /// The holds of Phosphor end with the connection.
    void reconnect()
    {
        m_connected = false;
        m_atPhosphor.clear();
        m_holds->compositorChanged();
        QVERIFY(m_awake->isOn());
        m_connected = true;
        m_holds->compositorChanged();
    }
    void nothingHolds()
    {
        QVERIFY(m_atPhosphor.isEmpty());
        QVERIFY(m_holds->holds().isEmpty());
        QVERIFY(!m_idle->isInhibited());
    }

    QDateTime m_now;
    bool m_connected = true;
    int m_lastId = 0;
    std::deque<Asked> m_asked;
    /// The reasons of the holds of Phosphor by their ID.
    QHash<QString, QString> m_atPhosphor;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<IdleController> m_idle;
    std::unique_ptr<IdleHolds> m_holds;
    std::unique_ptr<KeepAwakeController> m_awake;
};

QTEST_GUILESS_MAIN(TestKeepAwakeController)
#include "test_keep_awake_controller.moc"
