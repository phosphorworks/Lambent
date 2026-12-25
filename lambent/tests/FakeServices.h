// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A media player and the light service of logind, on the private bus of a test.
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QStringList>
#include <QVariantMap>

#include <utility>

/// A player of MPRIS. It carries out what it is asked for, and tells it.
class FakePlayer final : public QDBusVirtualObject
{
public:
    explicit FakePlayer(const QString& id)
        : m_bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("player-") + id))
        , m_service(QStringLiteral("org.mpris.MediaPlayer2.") + id)
        , m_connection(m_bus.name())
    {
        QVariantMap metadata;
        metadata.insert(QStringLiteral("mpris:trackid"),
                        QVariant::fromValue(QDBusObjectPath(QStringLiteral("/track/1"))));
        metadata.insert(QStringLiteral("mpris:length"), qlonglong(200'000'000));
        metadata.insert(QStringLiteral("xesam:title"), QStringLiteral("Halcyon"));
        metadata.insert(QStringLiteral("xesam:artist"), QStringList{QStringLiteral("Orbital")});
        metadata.insert(QStringLiteral("xesam:album"), QStringLiteral("Sample"));
        metadata.insert(QStringLiteral("mpris:artUrl"), QStringLiteral("file:///sample/cover.png"));
        properties = {{QStringLiteral("PlaybackStatus"), QStringLiteral("Paused")},
                      {QStringLiteral("LoopStatus"), QStringLiteral("None")},
                      {QStringLiteral("Shuffle"), false},
                      {QStringLiteral("Volume"), 1.0},
                      {QStringLiteral("Position"), qlonglong(10'000'000)},
                      {QStringLiteral("Metadata"), metadata}};
        for (const char* can : {"CanControl", "CanPlay", "CanPause", "CanSeek", "CanGoNext", "CanGoPrevious"}) {
            properties.insert(QString::fromLatin1(can), true);
        }
        m_registered = m_bus.registerVirtualObject(QStringLiteral("/org/mpris/MediaPlayer2"), this)
            && m_bus.registerService(m_service);
    }
    ~FakePlayer() override
    {
        m_bus.unregisterService(m_service);
        m_bus.unregisterObject(QStringLiteral("/org/mpris/MediaPlayer2"));
        QDBusConnection::disconnectFromBus(m_connection);
    }
    [[nodiscard]] bool isRegistered() const
    {
        return m_registered;
    }
    /// The app of the player ends.
    bool leave()
    {
        return m_bus.unregisterService(m_service);
    }

    void change(const QString& name, const QVariant& value)
    {
        properties.insert(name, value);
        QDBusMessage signal = QDBusMessage::createSignal(QStringLiteral("/org/mpris/MediaPlayer2"),
                                                         QStringLiteral("org.freedesktop.DBus.Properties"),
                                                         QStringLiteral("PropertiesChanged"));
        signal << QStringLiteral("org.mpris.MediaPlayer2.Player") << QVariantMap{{name, value}} << QStringList();
        m_bus.send(signal);
    }

    [[nodiscard]] QString introspect(const QString&) const override
    {
        return {};
    }
    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        const QVariantList arguments = message.arguments();
        const QString member = message.member();
        if (member == QLatin1String("GetAll")) {
            const bool player = arguments.value(0).toString().endsWith(QLatin1String(".Player"));
            return connection.send(message.createReply(
                player ? properties : QVariantMap{{QStringLiteral("Identity"), QStringLiteral("Sample Player")}}));
        }
        if (member == QLatin1String("Get")) {
            return connection.send(message.createReply(
                QVariant::fromValue(QDBusVariant(properties.value(arguments.value(1).toString())))));
        }
        connection.send(message.createReply());
        if (member == QLatin1String("Set")) {
            const QString name = arguments.value(1).toString();
            const QVariant value = arguments.value(2).value<QDBusVariant>().variant();
            calls.append(name + u'=' + value.toString());
            change(name, value);
            return true;
        }
        QString call = member;
        for (const QVariant& argument : arguments) {
            call += u' '
                + (argument.canConvert<QDBusObjectPath>() ? argument.value<QDBusObjectPath>().path()
                                                          : argument.toString());
        }
        calls.append(call);
        const bool playing = properties.value(QStringLiteral("PlaybackStatus")) == QLatin1String("Playing");
        if (member == QLatin1String("Play") || (member == QLatin1String("PlayPause") && !playing)) {
            change(QStringLiteral("PlaybackStatus"), QStringLiteral("Playing"));
        } else if (member == QLatin1String("Pause") || member == QLatin1String("PlayPause")) {
            change(QStringLiteral("PlaybackStatus"), QStringLiteral("Paused"));
        } else if (member == QLatin1String("Stop")) {
            change(QStringLiteral("PlaybackStatus"), QStringLiteral("Stopped"));
        }
        return true;
    }

    QVariantMap properties;
    /// What it was asked for, as "member argument" or "property=value".
    QStringList calls;

private:
    QDBusConnection m_bus;
    QString m_service;
    QString m_connection;
    bool m_registered = false;
};

/// The session object of logind, which writes the light into a folder that
/// looks like /sys.
class FakeLights final : public QDBusVirtualObject
{
public:
    static constexpr auto kPath = "/org/freedesktop/login1/session/_1";

    explicit FakeLights(const QString& root, bool hasPanel = true)
        : m_root(root)
    {
        if (hasPanel) {
            add(QStringLiteral("backlight/panel"), 40, 100);
        }
        add(QStringLiteral("leds/sample::kbd_backlight"), 1, 3);
        m_registered = m_bus.registerVirtualObject(QString::fromLatin1(kPath), this);
    }
    ~FakeLights() override
    {
        m_bus.unregisterObject(QString::fromLatin1(kPath));
    }
    [[nodiscard]] bool isRegistered() const
    {
        return m_registered;
    }
    [[nodiscard]] QString service() const
    {
        return m_bus.baseService();
    }

    /// Another program changes the light.
    void write(const QString& device, const QString& file, int value) const
    {
        QFile out(m_root + QStringLiteral("/class/") + device + u'/' + file);
        if (out.open(QIODevice::WriteOnly)) {
            out.write(QByteArray::number(value) + '\n');
        }
    }

    [[nodiscard]] QString introspect(const QString&) const override
    {
        return {};
    }
    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        if (message.member() != QLatin1String("SetBrightness")) {
            return false;
        }
        const QVariantList arguments = message.arguments();
        calls.append(arguments.value(1).toString() + u' ' + arguments.value(2).toString());
        if (refuses) {
            return connection.send(message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Refused")));
        }
        const QString device = arguments.value(0).toString() + u'/' + arguments.value(1).toString();
        if (waits) {
            m_waiting.append({device, arguments.value(2).toInt()});
        } else {
            write(device, QStringLiteral("brightness"), arguments.value(2).toInt());
        }
        return connection.send(message.createReply());
    }
    /// Carries out what it was asked for while `waits` was on.
    void carryOut()
    {
        waits = false;
        for (const auto& [device, value] : std::exchange(m_waiting, {})) {
            write(device, QStringLiteral("brightness"), value);
        }
    }

    bool refuses = false;
    bool waits = false;
    /// Each write, as "device value".
    QStringList calls;

private:
    void add(const QString& device, int brightness, int maxBrightness) const
    {
        QDir().mkpath(m_root + QStringLiteral("/class/") + device);
        write(device, QStringLiteral("max_brightness"), maxBrightness);
        write(device, QStringLiteral("brightness"), brightness);
    }

    QString m_root;
    QList<std::pair<QString, int>> m_waiting;
    QDBusConnection m_bus = QDBusConnection::sessionBus();
    bool m_registered = false;
};
