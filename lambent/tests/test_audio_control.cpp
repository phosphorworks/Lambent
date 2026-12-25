// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PipeWireAudioControl against a PipeWire server of the test, which has two
// outputs and an input that make no sound. It never sees the sound of the user.

#include "AudioControl.h"

#include <PhosphorServicePipeWire/PipeWireConnection.h>
#include <PhosphorServicePipeWire/PipeWireHost.h>
#include <PhosphorServicePipeWire/PwNode.h>

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <csignal>

#include <sys/prctl.h>

using namespace PhosphorShellApp;
using Kind = AudioControl::Kind;
using PhosphorServicePipeWire::PipeWireHost;

namespace {

const QString kFirst = QStringLiteral("test_output_1");
const QString kSecond = QStringLiteral("test_output_2");
const QString kInput = QStringLiteral("test_input");
constexpr int kTimeoutMs = 10000;
// A request ends after 2 s.
constexpr int kBeforeTheDeadlineMs = 1500;

void stop(QProcess& process)
{
    if (process.state() != QProcess::NotRunning) {
        process.terminate();
        if (!process.waitForFinished(3000)) {
            process.kill();
            process.waitForFinished(3000);
        }
    }
}

} // namespace

class TestAudioControl : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        for (const char* program : {"pipewire", "wireplumber", "pw-cli"}) {
            if (QStandardPaths::findExecutable(QString::fromLatin1(program)).isEmpty()) {
                QSKIP("The test needs pipewire, wireplumber and pw-cli.");
            }
        }
        QVERIFY(m_dir.isValid());
        const QString config = m_dir.filePath(QStringLiteral("config"));
        QVERIFY(QDir().mkpath(config + QStringLiteral("/pipewire/pipewire.conf.d")));
        QFile fragment(config + QStringLiteral("/pipewire/pipewire.conf.d/99-test.conf"));
        QVERIFY(fragment.open(QIODevice::WriteOnly));
        fragment.write("context.properties = { module.x11.bell = false }\n");
        fragment.close();
        // For the server, its programs and the client in this process.
        qputenv("PIPEWIRE_RUNTIME_DIR", m_dir.path().toUtf8());
        qputenv("PIPEWIRE_REMOTE", "pipewire-0");
        qputenv("XDG_RUNTIME_DIR", m_dir.path().toUtf8());
        qputenv("XDG_CONFIG_HOME", config.toUtf8());
        qputenv("XDG_STATE_HOME", m_dir.filePath(QStringLiteral("state")).toUtf8());
        qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
        qunsetenv("DISPLAY");
        qunsetenv("PIPEWIRE_CONFIG_DIR");
        qunsetenv("PIPEWIRE_CONFIG_NAME");

        // They also end when this process crashes.
        for (QProcess* process : {&m_server, &m_policy}) {
            process->setProcessChannelMode(QProcess::MergedChannels);
            process->setChildProcessModifier([] {
                ::prctl(PR_SET_PDEATHSIG, SIGKILL);
            });
        }
        m_server.start(QStringLiteral("pipewire"));
        QVERIFY(m_server.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(m_dir.filePath(QStringLiteral("pipewire-0"))), kTimeoutMs);
        m_policy.start(QStringLiteral("wireplumber"), {QStringLiteral("--profile=policy")});
        QVERIFY(m_policy.waitForStarted());
        // Each package of PipeWire has the null device. Fedora builds no
        // audiotestsrc.
        QVERIFY(create(kFirst, QStringLiteral("Audio/Sink"), QStringLiteral("FL FR")));
        QVERIFY(create(kSecond, QStringLiteral("Audio/Sink"), QStringLiteral("FL FR")));
        QVERIFY(create(kInput, QStringLiteral("Audio/Source/Virtual"), QStringLiteral("MONO")));

        QVERIFY(!m_control.state().available);
        m_host = std::make_unique<PipeWireHost>();
        m_control.setHost(m_host.get());
        m_host->connectToDaemon();
        QTRY_COMPARE_WITH_TIMEOUT(m_control.state().outputs.size(), 2, kTimeoutMs);
        QTRY_COMPARE_WITH_TIMEOUT(m_control.state().inputs.size(), 1, kTimeoutMs);
        QTRY_VERIFY_WITH_TIMEOUT(!m_control.state().outputId.isEmpty() && m_control.state().inputId == kInput,
                                 kTimeoutMs);
        QVERIFY(m_control.state().available);
        m_ready = true;
    }

    void cleanupTestCase()
    {
        m_control.setHost(nullptr);
        m_host.reset();
        stop(m_policy);
        stop(m_server);
        // Only the programs can tell why the devices did not come.
        if (!m_ready) {
            qWarning().noquote() << "pipewire:\n" + m_server.readAll() + "\nwireplumber:\n" + m_policy.readAll()
                    + "\npw-cli:\n" + m_commands;
        }
    }

    void aVolumeReachesTheServer()
    {
        QSignalSpy changed(&m_control, &AudioControl::changed);
        m_control.setVolume(Kind::Output, kFirst, 40);
        // The state has it at once, and the event does not wait.
        QCOMPARE(device(kFirst).volume.value_or(-1), 40);
        QCOMPARE(changed.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(level(kFirst), 40, kTimeoutMs);
        // A step that comes before the server has answered counts too.
        m_control.setVolume(Kind::Output, kFirst, device(kFirst).volume.value_or(0) + 5);
        m_control.setVolume(Kind::Output, kFirst, device(kFirst).volume.value_or(0) + 5);
        QCOMPARE(device(kFirst).volume.value_or(-1), 50);
        QTRY_COMPARE_WITH_TIMEOUT(level(kFirst), 50, kTimeoutMs);
        QCOMPARE(device(kFirst).volume.value_or(-1), 50);

        m_control.setMuted(Kind::Output, kFirst, true);
        QVERIFY(device(kFirst).muted);
        QTRY_VERIFY_WITH_TIMEOUT(node(kFirst)->muted(), kTimeoutMs);
        QCOMPARE(device(kFirst).volume.value_or(-1), 50);
        m_control.setMuted(Kind::Output, kFirst, false);
        QTRY_VERIFY_WITH_TIMEOUT(!node(kFirst)->muted(), kTimeoutMs);

        m_control.setVolume(Kind::Input, kInput, 30);
        QTRY_COMPARE_WITH_TIMEOUT(level(kInput), 30, kTimeoutMs);
        QCOMPARE(m_control.state().inputs.constFirst().volume.value_or(-1), 30);
        // An input is no output, and an unknown ID is nothing.
        m_control.setVolume(Kind::Output, kInput, 90);
        m_control.setVolume(Kind::Output, QStringLiteral("none"), 90);
        QCOMPARE(m_control.state().inputs.constFirst().volume.value_or(-1), 30);
    }

    // Another program changes the sound, and the state follows it.
    void aChangeOfAnotherProgramArrives()
    {
        QSignalSpy changed(&m_control, &AudioControl::changed);
        QVERIFY(setProps(kSecond, QStringLiteral("{ mute: true, channelVolumes: [ 0.125, 0.125 ] }")));
        QTRY_VERIFY_WITH_TIMEOUT(device(kSecond).muted, kTimeoutMs);
        QTRY_COMPARE_WITH_TIMEOUT(device(kSecond).volume.value_or(-1), 50, kTimeoutMs);
        QVERIFY(changed.count() > 0);

        // A request for what is so already waits for nothing, and does not
        // hide the change that comes after it.
        m_control.setMuted(Kind::Output, kSecond, true);
        m_control.setVolume(Kind::Output, kSecond, 50);
        QVERIFY(setProps(kSecond, QStringLiteral("{ mute: false, channelVolumes: [ 0.001, 0.001 ] }")));
        QTRY_VERIFY_WITH_TIMEOUT(!device(kSecond).muted, kBeforeTheDeadlineMs);
        QTRY_COMPARE_WITH_TIMEOUT(device(kSecond).volume.value_or(-1), 10, kBeforeTheDeadlineMs);
    }

    // Steps up and down again: the answer to the first one is not the answer
    // to the last one, which has the same value.
    void anAnswerEndsItsOwnRequest()
    {
        m_control.setVolume(Kind::Output, kFirst, 40);
        QTRY_COMPARE_WITH_TIMEOUT(level(kFirst), 40, kTimeoutMs);
        QList<int> seen;
        QObject watcher;
        connect(&m_control, &AudioControl::changed, &watcher, [&] {
            seen.append(device(kFirst).volume.value_or(-1));
        });
        for (const int volume : {45, 50, 45}) {
            m_control.setVolume(Kind::Output, kFirst, volume);
        }
        // The server answers in the order of the requests.
        m_control.setVolume(Kind::Input, kInput, 35);
        QTRY_COMPARE_WITH_TIMEOUT(level(kInput), 35, kTimeoutMs);
        m_control.disconnect(&watcher);
        QCOMPARE(seen.first(3), (QList<int>{45, 50, 45}));
        QCOMPARE(QSet<int>(seen.cbegin() + 2, seen.cend()), QSet<int>{45});
        QCOMPARE(level(kFirst), 45);
    }

    // The answer to a volume comes while the old mute state is still there,
    // which is also the last one that was asked for.
    void anotherChangeIsNoAnswer()
    {
        QVERIFY(!device(kFirst).muted);
        QList<bool> seen;
        QObject watcher;
        connect(&m_control, &AudioControl::changed, &watcher, [&] {
            seen.append(device(kFirst).muted);
        });
        m_control.setVolume(Kind::Output, kFirst, 55);
        m_control.setMuted(Kind::Output, kFirst, true);
        m_control.setMuted(Kind::Output, kFirst, false);
        m_control.setVolume(Kind::Input, kInput, 25);
        QTRY_COMPARE_WITH_TIMEOUT(level(kInput), 25, kTimeoutMs);
        m_control.disconnect(&watcher);
        QCOMPARE(seen.first(3), (QList<bool>{false, true, false}));
        QVERIFY(!seen.mid(3).contains(true));
        QVERIFY(!node(kFirst)->muted());
        QCOMPARE(level(kFirst), 55);
    }

    void aRequestWithNoAnswerEnds()
    {
        const int before = level(kFirst);
        QCOMPARE(::kill(pid_t(m_server.processId()), SIGSTOP), 0);
        m_control.setVolume(Kind::Output, kFirst, 80);
        const int asked = device(kFirst).volume.value_or(-1);
        // A request for another device does not make this one wait longer.
        QTest::qWait(1000);
        const int waiting = device(kFirst).volume.value_or(-1);
        m_control.setVolume(Kind::Input, kInput, 90);
        const bool ended = QTest::qWaitFor(
            [&] {
                return device(kFirst).volume == before;
            },
            kBeforeTheDeadlineMs);
        // The same request again starts the time again: the first one ends 1 s
        // from here.
        m_control.setVolume(Kind::Input, kInput, 90);
        QTest::qWait(1300);
        const int other = m_control.state().inputs.constFirst().volume.value_or(-1);
        QCOMPARE(::kill(pid_t(m_server.processId()), SIGCONT), 0);
        QCOMPARE(asked, 80);
        QCOMPARE(waiting, 80);
        QVERIFY(ended);
        QCOMPARE(other, 90);
        // The server carries it out late, and the state follows.
        QTRY_COMPARE_WITH_TIMEOUT(device(kFirst).volume.value_or(-1), 80, kTimeoutMs);
    }

    void theDefaultMoves()
    {
        for (const QString& id : {kSecond, kFirst}) {
            m_control.setDefault(Kind::Output, id);
            QCOMPARE(m_control.state().outputId, id);
            QTRY_COMPARE_WITH_TIMEOUT(m_host->defaultSinkName(), id, kTimeoutMs);
            QCOMPARE(m_control.state().outputId, id);
        }
    }

    // The chosen output goes away before it is the default one.
    void aDefaultThatGoesIsNotWaitedFor()
    {
        QCOMPARE(m_control.state().outputId, kFirst);
        // The policy lets each new program in, so this one connects before it.
        QProcess cli;
        cli.start(QStringLiteral("pw-cli"), {});
        QVERIFY(cli.waitForStarted());
        const QByteArray id = QByteArray::number(node(kSecond)->id());
        const bool muted = node(kSecond)->muted();
        // It drops a command for a node that it does not know yet.
        const QByteArray mute = "set-param " + id + " Props { mute: " + (muted ? "false" : "true") + " }\n";
        QTRY_VERIFY_WITH_TIMEOUT((cli.write(mute), node(kSecond)->muted() != muted), kTimeoutMs);
        QCOMPARE(::kill(pid_t(m_policy.processId()), SIGSTOP), 0);
        m_control.setDefault(Kind::Output, kSecond);
        const QString asked = m_control.state().outputId;
        cli.write("destroy " + id + '\n');
        const bool destroyed = QTest::qWaitFor(
            [this] {
                return !node(kSecond);
            },
            kBeforeTheDeadlineMs);
        const QString after = m_control.state().outputId;
        QCOMPARE(::kill(pid_t(m_policy.processId()), SIGCONT), 0);
        QCOMPARE(asked, kSecond);
        QVERIFY(destroyed);
        QCOMPARE(after, kFirst);
        stop(cli);
    }

    // This is the last test, because it ends the server.
    void aServerThatEndsForgetsTheRequests()
    {
        QVERIFY(create(kSecond, QStringLiteral("Audio/Sink"), QStringLiteral("FL FR")));
        QTRY_VERIFY_WITH_TIMEOUT(!device(kSecond).id.isEmpty(), kTimeoutMs);
        // The request waits when the server ends.
        ::kill(pid_t(m_server.processId()), SIGSTOP);
        const QString other = m_control.state().outputId == kFirst ? kSecond : kFirst;
        m_control.setDefault(Kind::Output, other);
        QCOMPARE(m_control.state().outputId, other);
        QVERIFY(m_host->defaultSinkName() != other);
        m_server.kill();
        QVERIFY(m_server.waitForFinished());
        stop(m_policy);
        QTRY_VERIFY_WITH_TIMEOUT(!m_control.state().available, kTimeoutMs);

        // The next server has no output, and knows nothing of the request.
        m_server.start(QStringLiteral("pipewire"));
        QVERIFY(m_server.waitForStarted());
        m_policy.start(QStringLiteral("wireplumber"), {QStringLiteral("--profile=policy")});
        QVERIFY(m_policy.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT((m_host->connectToDaemon(), m_control.state().available), kTimeoutMs);
        QCOMPARE(m_control.state().outputId, QString());
        m_host.reset();
        QVERIFY(!m_control.state().available);
    }

private:
    bool create(const QString& name, const QString& mediaClass, const QString& channels)
    {
        return run({QStringLiteral("create-node"), QStringLiteral("adapter"),
                    QStringLiteral("{ factory.name=support.null-audio-sink node.name=%1 "
                                   "node.description=\"Output %1\" media.class=%2 audio.position=[%3] "
                                   "object.linger=true monitor.channel-volumes=true }")
                        .arg(name, mediaClass, channels)});
    }
    bool setProps(const QString& name, const QString& properties)
    {
        return run(
            {QStringLiteral("set-param"), QString::number(node(name)->id()), QStringLiteral("Props"), properties});
    }
    bool run(const QStringList& arguments)
    {
        QProcess cli;
        cli.setProcessChannelMode(QProcess::MergedChannels);
        cli.start(QStringLiteral("pw-cli"), arguments);
        const bool done = cli.waitForFinished() && cli.exitCode() == 0;
        // pw-cli also ends with 0 when the server refuses the command.
        m_commands += arguments.join(u' ').toUtf8() + '\n' + cli.readAll();
        return done;
    }
    PhosphorServicePipeWire::PwNode* node(const QString& name) const
    {
        const auto nodes = m_host->connection()->nodes();
        const auto found = std::ranges::find_if(nodes, [&name](const auto* node) {
            return node->name() == name;
        });
        return found == nodes.cend() ? nullptr : *found;
    }
    /// What the server says, without the requests of the control.
    int level(const QString& name) const
    {
        return qRound(node(name)->volumeLevel() * 100);
    }
    AudioDevice device(const QString& id) const
    {
        const auto outputs = m_control.state().outputs;
        const auto found = std::ranges::find(outputs, id, &AudioDevice::id);
        return found == outputs.cend() ? AudioDevice() : *found;
    }

    QTemporaryDir m_dir;
    QProcess m_server;
    QProcess m_policy;
    QByteArray m_commands;
    bool m_ready = false;
    std::unique_ptr<PipeWireHost> m_host;
    PipeWireAudioControl m_control;
};

QTEST_GUILESS_MAIN(TestAudioControl)
#include "test_audio_control.moc"
