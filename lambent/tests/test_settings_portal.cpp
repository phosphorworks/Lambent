// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// PhosphorShellApp::SettingsPortal and PortalDesktopHost through real calls on a
// private dbus-daemon. FakeFrontend stands in for xdg-desktop-portal: its
// Read asks the backend first and then a second "system" backend, and it
// sends on SettingChanged of both without a check, as settings.c of
// xdg-desktop-portal 1.22 does.

#include "AppearanceFeed.h"
#include "AppearancePublisher.h"
#include "AppearanceSnapshot.h"
#include "ColorModeController.h"
#include "PortalDesktopHost.h"
#include "SettingsPortal.h"

#include <PhosphorTheme/AppearanceStore.h>

#include <QColor>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusContext>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <memory>
#include <optional>

using namespace PhosphorShellApp;
using PhosphorTheme::AppearanceStore;

namespace SettingsPortalTest {

struct Color
{
    double red = 0;
    double green = 0;
    double blue = 0;
};

QDBusArgument& operator<<(QDBusArgument& argument, const Color& color)
{
    argument.beginStructure();
    argument << color.red << color.green << color.blue;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, Color& color)
{
    argument.beginStructure();
    argument >> color.red >> color.green >> color.blue;
    argument.endStructure();
    return argument;
}

} // namespace SettingsPortalTest

Q_DECLARE_METATYPE(SettingsPortalTest::Color)

namespace {

using SettingsPortalTest::Color;

const QString BackendService = QStringLiteral("org.freedesktop.impl.portal.desktop.testlambent");
const QString FrontendService = QStringLiteral("org.phosphor_works.Test.PortalFrontend");
const QString DesktopPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString ImplInterface = QStringLiteral("org.freedesktop.impl.portal.Settings");
const QString Namespace = QStringLiteral("org.freedesktop.appearance");
const QString ColorScheme = QStringLiteral("color-scheme");
const QString AccentColor = QStringLiteral("accent-color");
const QString Contrast = QStringLiteral("contrast");
const QString ReducedMotion = QStringLiteral("reduced-motion");
const QString NotFound = QStringLiteral("org.freedesktop.portal.Error.NotFound");

QVariant unwrapped(QVariant value)
{
    while (value.metaType() == QMetaType::fromType<QDBusVariant>()) {
        value = value.value<QDBusVariant>().variant();
    }
    return value;
}

std::optional<Color> colorOf(const QVariant& value)
{
    const QVariant inner = unwrapped(value);
    if (inner.metaType() != QMetaType::fromType<QDBusArgument>()) {
        return std::nullopt;
    }
    const auto argument = inner.value<QDBusArgument>();
    if (argument.currentSignature() != QLatin1String("(ddd)")) {
        return std::nullopt;
    }
    Color color;
    argument >> color;
    return color;
}

AppearanceSnapshot snapshot(bool dark, const QColor& primary, bool followsSystem = false, bool highContrast = false,
                            bool reducedMotion = false)
{
    AppearanceSnapshot s;
    s.dark = dark;
    s.followsSystem = followsSystem;
    s.highContrast = highContrast;
    s.reducedMotion = reducedMotion;
    if (primary.isValid()) {
        s.roles.insert(QStringLiteral("primary"), primary);
    }
    s.roles.insert(QStringLiteral("background"), QColor(dark ? 0x101418 : 0xf7f9fc));
    return s;
}

} // namespace

// What one bus connection hears on SettingChanged.
class SignalLog : public QObject
{
    Q_OBJECT
public:
    struct Entry
    {
        QString group;
        QString key;
        QVariant value;
    };
    QList<Entry> entries;
    [[nodiscard]] int count(const QString& key) const
    {
        return int(std::count_if(entries.cbegin(), entries.cend(), [&key](const Entry& entry) {
            return entry.key == key;
        }));
    }
    [[nodiscard]] QVariant last(const QString& key) const
    {
        for (auto it = entries.crbegin(); it != entries.crend(); ++it) {
            if (it->key == key) {
                return it->value;
            }
        }
        return {};
    }
public Q_SLOTS:
    void settingChanged(const QString& group, const QString& key, const QDBusVariant& value)
    {
        entries.append({group, key, unwrapped(value.variant())});
    }
};

class FakeFrontend : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Settings")
public:
    explicit FakeFrontend(const QDBusConnection& bus)
        : m_bus(bus)
    {
        // Sends on what the backend announces, as the frontend does.
        m_bus.connect(BackendService, DesktopPath, ImplInterface, QStringLiteral("SettingChanged"), this,
                      SLOT(backendChanged(QString, QString, QDBusVariant)));
    }
    // The second backend of the session, after the shell's.
    std::optional<quint32> systemScheme;
    std::optional<Color> systemAccent;
    std::optional<quint32> systemContrast;
    std::optional<quint32> systemReducedMotion;
    bool rejectReadOne = false;
    int reads = 0;
    int readOneCalls = 0;
    int readCalls = 0;

    // The second backend announces a value. The frontend sends it on.
    void systemAnnounces(const QString& key, const QVariant& value)
    {
        Q_EMIT SettingChanged(Namespace, key, QDBusVariant(value));
    }
public Q_SLOTS:
    QDBusVariant ReadOne(const QString& group, const QString& key)
    {
        ++readOneCalls;
        if (rejectReadOne) {
            sendErrorReply(QDBusError::UnknownMethod, QStringLiteral("No such method ReadOne"));
            return {};
        }
        ++reads;
        forwardRead(group, key, /*doubleWrap=*/false);
        return {};
    }
    QDBusVariant Read(const QString& group, const QString& key)
    {
        ++readCalls;
        ++reads;
        forwardRead(group, key, /*doubleWrap=*/true);
        return {};
    }

private:
    void forwardRead(const QString& group, const QString& key, bool doubleWrap)
    {
        setDelayedReply(true);
        const QDBusMessage request = message();
        auto call = QDBusMessage::createMethodCall(BackendService, DesktopPath, ImplInterface, QStringLiteral("Read"));
        call << group << key;
        auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, 2000), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, request, group, key, doubleWrap](QDBusPendingCallWatcher* finished) {
                    finished->deleteLater();
                    const QDBusMessage reply = finished->reply();
                    std::optional<QVariant> value;
                    if (reply.type() == QDBusMessage::ReplyMessage && reply.arguments().size() == 1) {
                        value = reply.arguments().at(0); // the backend's variant
                    } else if (group == Namespace && key == ColorScheme && systemScheme) {
                        value = QVariant::fromValue(QDBusVariant(QVariant::fromValue(*systemScheme)));
                    } else if (group == Namespace && key == AccentColor && systemAccent) {
                        value = QVariant::fromValue(QDBusVariant(QVariant::fromValue(*systemAccent)));
                    } else if (group == Namespace && key == Contrast && systemContrast) {
                        value = QVariant::fromValue(QDBusVariant(QVariant::fromValue(*systemContrast)));
                    } else if (group == Namespace && key == ReducedMotion && systemReducedMotion) {
                        value = QVariant::fromValue(QDBusVariant(QVariant::fromValue(*systemReducedMotion)));
                    }
                    if (!value) {
                        m_bus.send(request.createErrorReply(NotFound, QStringLiteral("Requested setting not found")));
                        return;
                    }
                    if (doubleWrap) {
                        // The legacy Read wraps the backend's variant once more.
                        m_bus.send(request.createReply(QVariant::fromValue(QDBusVariant(*value))));
                    } else {
                        // ReadOne returns the backend's single-wrapped variant directly.
                        m_bus.send(request.createReply(*value));
                    }
                });
    }
private Q_SLOTS:
    void backendChanged(const QString& group, const QString& key, const QDBusVariant& value)
    {
        Q_EMIT SettingChanged(group, key, value);
    }
Q_SIGNALS:
    void SettingChanged(const QString& group, const QString& key, const QDBusVariant& value);

private:
    QDBusConnection m_bus;
};

class TestSettingsPortal : public QObject
{
    Q_OBJECT

    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_frontendBus;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<FakeFrontend> m_frontend;
    std::unique_ptr<AppearancePublisher> m_publisher;
    std::unique_ptr<PortalDesktopHost> m_host;
    std::unique_ptr<SettingsPortal> m_portal;
    // What a client of the backend hears, and what a client of the frontend hears.
    std::unique_ptr<SignalLog> m_backendLog;
    std::unique_ptr<SignalLog> m_appLog;

    QDBusMessage call(const QString& interface, const QString& member, const QVariantList& arguments)
    {
        auto message = QDBusMessage::createMethodCall(BackendService, DesktopPath, interface, member);
        message.setArguments(arguments);
        return m_client->call(message, QDBus::BlockWithGui, 2000);
    }
    QString introspection()
    {
        const QDBusMessage reply =
            call(QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"), {});
        return reply.type() == QDBusMessage::ReplyMessage ? reply.arguments().value(0).toString() : QString();
    }
    QDBusMessage read(const QString& group, const QString& key)
    {
        return call(ImplInterface, QStringLiteral("Read"), {group, key});
    }
    QMap<QString, QVariantMap> readAll(const QStringList& namespaces)
    {
        const QDBusMessage reply = call(ImplInterface, QStringLiteral("ReadAll"), {namespaces});
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().size() != 1) {
            return {{QStringLiteral("failed"), {}}};
        }
        QMap<QString, QVariantMap> result;
        reply.arguments().at(0).value<QDBusArgument>() >> result;
        return result;
    }
    // A read through the frontend is the sentinel of a whole chain: the
    // frontend asks the backend, so every signal that either sent before has
    // arrived at the client when the answer does. A second read covers what
    // the backend sent in answer to the first chain, and a third the answer
    // to that.
    void settle()
    {
        for (int i = 0; i < 3; ++i) {
            auto message = QDBusMessage::createMethodCall(FrontendService, DesktopPath,
                                                          QStringLiteral("org.freedesktop.portal.Settings"),
                                                          QStringLiteral("Read"));
            message.setArguments({Namespace, QStringLiteral("no-such-key")});
            m_client->call(message, QDBus::BlockWithGui, 2000);
        }
    }
    void start(const std::optional<AppearanceSnapshot>& first)
    {
        m_publisher->publish(first);
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_host->registerPortal());
    }

private Q_SLOTS:
    void initTestCase()
    {
        qDBusRegisterMetaType<Color>();
        qDBusRegisterMetaType<QMap<QString, QVariantMap>>();
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        QVERIFY(!m_address.isEmpty());
    }

    void init()
    {
        m_service = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("settings-service")));
        m_frontendBus = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("settings-frontend")));
        m_client = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("settings-client")));
        QVERIFY(m_service->isConnected() && m_frontendBus->isConnected() && m_client->isConnected());

        m_frontend = std::make_unique<FakeFrontend>(*m_frontendBus);
        QVERIFY(m_frontendBus->registerObject(DesktopPath, m_frontend.get(),
                                              QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
        QVERIFY(m_frontendBus->registerService(FrontendService));

        m_backendLog = std::make_unique<SignalLog>();
        m_appLog = std::make_unique<SignalLog>();
        QVERIFY(m_client->connect(BackendService, DesktopPath, ImplInterface, QStringLiteral("SettingChanged"),
                                  m_backendLog.get(), SLOT(settingChanged(QString, QString, QDBusVariant))));
        QVERIFY(m_client->connect(FrontendService, DesktopPath, QStringLiteral("org.freedesktop.portal.Settings"),
                                  QStringLiteral("SettingChanged"), m_appLog.get(),
                                  SLOT(settingChanged(QString, QString, QDBusVariant))));

        m_publisher = std::make_unique<AppearancePublisher>();
        m_host = std::make_unique<PortalDesktopHost>(*m_service, BackendService);
        m_portal = std::make_unique<SettingsPortal>(m_host.get(), m_publisher.get(), FrontendService);
    }

    void cleanup()
    {
        m_portal.reset();
        m_host.reset();
        m_publisher.reset();
        m_backendLog.reset();
        m_appLog.reset();
        m_frontend.reset();
        m_client.reset();
        m_frontendBus.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("settings-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("settings-frontend"));
        QDBusConnection::disconnectFromBus(QStringLiteral("settings-service"));
    }

    void cleanupTestCase()
    {
        m_daemon.terminate();
        QVERIFY(m_daemon.waitForFinished());
    }

    void theNamespaceFilterMatchesAsThePortalSays()
    {
        const QString name = Namespace;
        QVERIFY(SettingsPortal::namespaceMatches({}, name));
        QVERIFY(SettingsPortal::namespaceMatches({QString()}, name));
        QVERIFY(SettingsPortal::namespaceMatches({QStringLiteral("org.gnome.x"), name}, name));
        QVERIFY(SettingsPortal::namespaceMatches({QStringLiteral("org.freedesktop.*")}, name));
        // A trailing `*` is a plain prefix, as the frontend matches it.
        QVERIFY(SettingsPortal::namespaceMatches({QStringLiteral("*")}, name));
        QVERIFY(SettingsPortal::namespaceMatches({QStringLiteral("org.free*")}, name));
        QVERIFY(SettingsPortal::namespaceMatches({QStringLiteral("org.freedesktop.appearance*")}, name));
        QVERIFY(!SettingsPortal::namespaceMatches({QStringLiteral("org.freedesktop.appearance.*")}, name));
        QVERIFY(!SettingsPortal::namespaceMatches({QStringLiteral("org.free.*")}, name));
        QVERIFY(!SettingsPortal::namespaceMatches({QStringLiteral("org.freedesktop.appear")}, name));
        QVERIFY(!SettingsPortal::namespaceMatches({QStringLiteral("org.gnome.*")}, name));
    }

    void readGivesTheColorSchemeAndTheAccent()
    {
        start(snapshot(true, QColor(51, 102, 153)));
        QDBusMessage reply = read(Namespace, ColorScheme);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.signature(), QStringLiteral("v"));
        const QVariant scheme = unwrapped(reply.arguments().at(0));
        QCOMPARE(scheme.metaType().id(), int(QMetaType::UInt));
        QCOMPARE(scheme.toUInt(), 1u);

        reply = read(Namespace, AccentColor);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        const auto accent = colorOf(reply.arguments().at(0));
        QVERIFY(accent);
        QCOMPARE(accent->red, 51 / 255.0);
        QCOMPARE(accent->green, 102 / 255.0);
        QCOMPARE(accent->blue, 153 / 255.0);

        m_publisher->publish(snapshot(false, QColor(51, 102, 153)));
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 2u);
    }

    void readOfWhatIsNotServedIsNotFound()
    {
        start(snapshot(true, QColor(51, 102, 153)));
        for (const auto& [group, key] :
             {std::pair{Namespace, QStringLiteral("unknown-key")},
              std::pair{QStringLiteral("org.gnome.desktop.interface"), ColorScheme}, std::pair{QString(), QString()}}) {
            const QDBusMessage reply = read(group, key);
            QCOMPARE(reply.type(), QDBusMessage::ErrorMessage);
            QCOMPARE(reply.errorName(), NotFound);
        }
        // Nothing published: no key.
        m_publisher->withdraw();
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);
        QCOMPARE(read(Namespace, AccentColor).errorName(), NotFound);
        QCOMPARE(read(Namespace, Contrast).errorName(), NotFound);
        QCOMPARE(read(Namespace, ReducedMotion).errorName(), NotFound);
        QVERIFY(readAll({}).isEmpty());
    }

    void readAllFiltersByNamespace()
    {
        start(snapshot(false, QColor(255, 0, 0)));
        for (const QStringList& matching : {QStringList{}, QStringList{QString()}, QStringList{Namespace},
                                            QStringList{QStringLiteral("org.freedesktop.*")},
                                            QStringList{QStringLiteral("org.gnome.*"), Namespace}}) {
            const auto all = readAll(matching);
            QCOMPARE(all.keys(), QStringList{Namespace});
            const QVariantMap appearance = all.value(Namespace);
            QCOMPARE(appearance.keys(), (QStringList{AccentColor, ColorScheme, Contrast, ReducedMotion}));
            QCOMPARE(appearance.value(ColorScheme).toUInt(), 2u);
            QCOMPARE(appearance.value(Contrast).toUInt(), 0u);
            QCOMPARE(appearance.value(ReducedMotion).toUInt(), 0u);
            const auto accent = colorOf(appearance.value(AccentColor));
            QVERIFY(accent);
            QCOMPARE(accent->red, 1.0);
            QCOMPARE(accent->green, 0.0);
        }
        QVERIFY(readAll({QStringLiteral("org.gnome.*")}).isEmpty());
        QVERIFY(readAll({QStringLiteral("org.freedesktop.appear")}).isEmpty());
    }

    void malformedCallsGetAnError()
    {
        start(snapshot(true, QColor(51, 102, 153)));
        QCOMPARE(call(ImplInterface, QStringLiteral("Read"), {Namespace}).errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));
        QCOMPARE(call(ImplInterface, QStringLiteral("Read"), {1, 2}).errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));
        QCOMPARE(call(ImplInterface, QStringLiteral("ReadAll"), {Namespace}).errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));
        QCOMPARE(call(ImplInterface, QStringLiteral("NoSuchMethod"), {}).type(), QDBusMessage::ErrorMessage);
        QCOMPARE(call(QStringLiteral("org.freedesktop.impl.portal.Print"), QStringLiteral("Print"), {}).type(),
                 QDBusMessage::ErrorMessage);
    }

    void theHostAnswersThePropertiesOfEachInterface()
    {
        start(snapshot(true, QColor(51, 102, 153)));
        const QString properties = QStringLiteral("org.freedesktop.DBus.Properties");
        QDBusMessage reply = call(properties, QStringLiteral("Get"), {ImplInterface, QStringLiteral("version")});
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        const QVariant version = unwrapped(reply.arguments().at(0));
        QCOMPARE(version.metaType().id(), int(QMetaType::UInt));
        QCOMPARE(version.toUInt(), 1u);

        // The frontend makes its proxy with GetAll.
        reply = call(properties, QStringLiteral("GetAll"), {ImplInterface});
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QVariantMap all;
        reply.arguments().at(0).value<QDBusArgument>() >> all;
        QCOMPARE(all.keys(), QStringList{QStringLiteral("version")});
        QCOMPARE(all.value(QStringLiteral("version")).toUInt(), 1u);

        QCOMPARE(call(properties, QStringLiteral("Get"), {ImplInterface, QStringLiteral("nope")}).errorName(),
                 QDBusError::errorString(QDBusError::UnknownProperty));
        QCOMPARE(call(properties, QStringLiteral("GetAll"), {QStringLiteral("org.example.Nope")}).errorName(),
                 QDBusError::errorString(QDBusError::UnknownInterface));
        QCOMPARE(call(properties, QStringLiteral("Set"),
                      {ImplInterface, QStringLiteral("version"), QVariant::fromValue(QDBusVariant(2u))})
                     .errorName(),
                 QDBusError::errorString(QDBusError::PropertyReadOnly));
        QCOMPARE(call(properties, QStringLiteral("Get"), {ImplInterface}).errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        reply = call(QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"), {});
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        const QString xml = reply.arguments().at(0).toString();
        QVERIFY2(xml.contains(QStringLiteral("interface name=\"org.freedesktop.impl.portal.Settings\"")),
                 qPrintable(xml));
        QVERIFY2(xml.contains(QStringLiteral("property name=\"version\"")), qPrintable(xml));
    }

    void theHostDispatchesByInterfaceAndRefusesASecondHost()
    {
        int calls = 0;
        const QString otherName = QStringLiteral("org.example.Other");
        const auto answer = [this](const QString& text) {
            return [this, text](const QDBusMessage& message) {
                if (message.member() != QLatin1String("Read")) {
                    return false;
                }
                m_service->send(message.createReply(text));
                return true;
            };
        };
        const auto handler = [&calls, other = answer(QStringLiteral("other"))](const QDBusMessage& message) {
            calls += message.member() == QLatin1String("Read") ? 1 : 0;
            return other(message);
        };
        // An interface with no name, or with no handler, is not added. A
        // call with no interface goes to each interface in the order of
        // their addition, so the first one would answer it.
        m_host->addInterface(QString(), QStringLiteral("<interface name=\"org.example.Empty\"/>"), nullptr,
                             answer(QStringLiteral("empty")));
        m_host->addInterface(QStringLiteral("org.example.None"),
                             QStringLiteral("<interface name=\"org.example.None\"/>"), nullptr, {});
        m_host->addInterface(
            otherName, QStringLiteral("<interface name=\"org.example.Other\"><method name=\"Read\"/></interface>"),
            nullptr, handler);
        QVERIFY(!m_host->emitSignal(ImplInterface, QStringLiteral("SettingChanged"), {}));
        start(snapshot(true, QColor(51, 102, 153)));
        QVERIFY(m_host->registerPortal()); // a second registration changes nothing
        QVERIFY(m_portal->registerPortal()); // and a second one of the portal
        const QString xml = introspection();
        QVERIFY2(xml.contains(QStringLiteral("interface name=\"org.example.Other\"")), qPrintable(xml));
        QVERIFY2(xml.contains(QStringLiteral("interface name=\"org.freedesktop.impl.portal.Settings\"")),
                 qPrintable(xml));
        QVERIFY2(!xml.contains(QStringLiteral("org.example.Empty")), qPrintable(xml));
        QVERIFY2(!xml.contains(QStringLiteral("org.example.None")), qPrintable(xml));
        QCOMPARE(call(QString(), QStringLiteral("Read"), {}).arguments().value(0).toString(), QStringLiteral("other"));
        QCOMPARE(calls, 1);
        calls = 0;

        // The same member name on two interfaces: each call reaches its own.
        QCOMPARE(call(otherName, QStringLiteral("Read"), {}).arguments().value(0).toString(), QStringLiteral("other"));
        QCOMPARE(calls, 1);
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 1u);
        QCOMPARE(calls, 1);

        // A second host cannot take the name, and leaves no object behind.
        const auto second = QDBusConnection::connectToBus(m_address, QStringLiteral("settings-second"));
        {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Could not register D-Bus service")));
            PortalDesktopHost rival(second, BackendService);
            QVERIFY(!rival.registerPortal());
            QVERIFY(!rival.isRegistered());
            QVERIFY(second.objectRegisteredAt(QString::fromLatin1(PortalDesktopHost::kDesktopObjectPath)) == nullptr);
        }
        QDBusConnection::disconnectFromBus(QStringLiteral("settings-second"));

        // A host whose object path is taken takes no name: a frontend would
        // otherwise call a backend that has no object.
        auto third = QDBusConnection::connectToBus(m_address, QStringLiteral("settings-third"));
        {
            QObject squatter;
            QVERIFY(third.registerObject(QString::fromLatin1(PortalDesktopHost::kDesktopObjectPath), &squatter));
            const QString thirdService = BackendService + QStringLiteral("third");
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Could not register D-Bus object")));
            PortalDesktopHost blocked(third, thirdService);
            QVERIFY(!blocked.registerPortal());
            QVERIFY(!blocked.isRegistered());
            QVERIFY(!m_client->interface()->isServiceRegistered(thirdService).value());
            QVERIFY(third.objectRegisteredAt(QString::fromLatin1(PortalDesktopHost::kDesktopObjectPath)) == &squatter);
        }
        QDBusConnection::disconnectFromBus(QStringLiteral("settings-third"));

        // unregisterPortal() takes the name off the bus.
        QSignalSpy registered(m_host.get(), &PortalDesktopHost::registeredChanged);
        m_host->unregisterPortal();
        QCOMPARE(registered.size(), 1);
        QCOMPARE(read(Namespace, ColorScheme).type(), QDBusMessage::ErrorMessage);
    }

    // At shutdown the shell takes FileChooser, Inhibit, GlobalShortcuts and Screenshot off the host, and
    // only Settings answers while the portal settles.
    void aRemovedInterfaceNoLongerAnswers()
    {
        int calls = 0;
        const QString otherName = QStringLiteral("org.example.Other");
        QObject owner;
        m_host->addInterface(
            otherName,
            QStringLiteral("<interface name=\"org.example.Other\"><method name=\"Open\"/>"
                           "<property name=\"version\" type=\"u\" access=\"read\"/></interface>"),
            &owner,
            [this, &calls](const QDBusMessage& message) {
                if (message.member() != QLatin1String("Open")) {
                    return false;
                }
                ++calls;
                m_service->send(message.createReply());
                return true;
            },
            [] {
                return QVariantMap{{QStringLiteral("version"), QVariant::fromValue(4u)}};
            });
        start(snapshot(true, QColor(51, 102, 153)));
        const QString properties = QStringLiteral("org.freedesktop.DBus.Properties");
        QCOMPARE(call(otherName, QStringLiteral("Open"), {}).type(), QDBusMessage::ReplyMessage);
        QCOMPARE(calls, 1);
        QCOMPARE(call(properties, QStringLiteral("Get"), {otherName, QStringLiteral("version")}).type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(introspection().contains(QStringLiteral("org.example.Other")));

        m_host->removeInterface(otherName);
        // No call reaches it: not by its name, and not with no interface.
        QCOMPARE(call(otherName, QStringLiteral("Open"), {}).type(), QDBusMessage::ErrorMessage);
        QCOMPARE(call(QString(), QStringLiteral("Open"), {}).type(), QDBusMessage::ErrorMessage);
        QCOMPARE(calls, 1);
        // Its properties and its introspection are gone.
        QCOMPARE(call(properties, QStringLiteral("Get"), {otherName, QStringLiteral("version")}).errorName(),
                 QDBusError::errorString(QDBusError::UnknownInterface));
        QCOMPARE(call(properties, QStringLiteral("GetAll"), {otherName}).errorName(),
                 QDBusError::errorString(QDBusError::UnknownInterface));
        QCOMPARE(call(properties, QStringLiteral("Get"), {QString(), QStringLiteral("version")})
                     .arguments()
                     .value(0)
                     .value<QDBusVariant>()
                     .variant()
                     .toUInt(),
                 1u);
        const QString xml = introspection();
        QVERIFY2(!xml.contains(QStringLiteral("org.example.Other")), qPrintable(xml));
        QVERIFY2(xml.contains(QStringLiteral("interface name=\"org.freedesktop.impl.portal.Settings\"")),
                 qPrintable(xml));
        // Settings still answers.
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 1u);
        QCOMPARE(call(ImplInterface, QStringLiteral("ReadAll"), {QStringList()}).type(), QDBusMessage::ReplyMessage);
    }

    void theFirstValuesAreAnnouncedWhenTheBackendStarts()
    {
        // A client that read before the shell started has the values of the
        // other backend, so the start is a change.
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), 1);
        QCOMPARE(m_backendLog->count(AccentColor), 1);
        QCOMPARE(m_backendLog->last(ColorScheme).toUInt(), 1u);
        QCOMPARE(m_backendLog->entries.at(0).group, Namespace);
        const auto accent = colorOf(m_backendLog->last(AccentColor));
        QVERIFY(accent);
        QCOMPARE(accent->red, 1.0);
    }

    void aSettingIsAnnouncedOnlyWhenItChanged()
    {
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_backendLog->entries.clear();

        // Another role changed: neither key did.
        auto same = snapshot(true, QColor(255, 0, 0));
        same.roles.insert(QStringLiteral("secondary"), QColor(Qt::blue));
        same.focusStop = 2;
        m_publisher->publish(same);
        settle();
        QVERIFY(m_backendLog->entries.isEmpty());

        // The accent alone.
        m_publisher->publish(snapshot(true, QColor(0, 255, 0)));
        settle();
        QCOMPARE(m_backendLog->count(AccentColor), 1);
        QCOMPARE(m_backendLog->count(ColorScheme), 0);
        QCOMPARE(colorOf(m_backendLog->last(AccentColor))->green, 1.0);

        // The mode alone.
        m_publisher->publish(snapshot(false, QColor(0, 255, 0)));
        settle();
        QCOMPARE(m_backendLog->count(AccentColor), 1);
        QCOMPARE(m_backendLog->count(ColorScheme), 1);
        QCOMPARE(m_backendLog->last(ColorScheme).toUInt(), 2u);
    }

    void whileTheShellFollowsTheSystemItServesNoColorScheme()
    {
        m_frontend->systemScheme = 1u;
        start(snapshot(true, QColor(255, 0, 0), true));
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);
        const QVariantMap appearance = readAll({}).value(Namespace);
        QCOMPARE(appearance.keys(), (QStringList{AccentColor, Contrast, ReducedMotion}));
        QCOMPARE(read(Namespace, AccentColor).type(), QDBusMessage::ReplyMessage);
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), 0);
        QCOMPARE(m_backendLog->count(AccentColor), 1);

        // The system changes while it is followed: the shell's own change of
        // mode is no announcement of this backend.
        m_publisher->publish(snapshot(false, QColor(255, 0, 0), true));
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), 0);
    }

    void aKeyThatStopsIsAnnouncedWithTheValueOfTheNextBackend()
    {
        m_frontend->systemScheme = 2u;
        m_frontend->systemAccent = Color{0.25, 0.5, 0.75};
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_backendLog->entries.clear();
        m_appLog->entries.clear();

        // The shell starts to follow the system, which is light: a client
        // of the frontend has the shell's dark, and no backend tells it.
        m_publisher->publish(snapshot(true, QColor(255, 0, 0), true));
        QTRY_COMPARE(m_appLog->count(ColorScheme), 1);
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);

        // The accent stops too (no primary role): the system's accent, a struct.
        m_publisher->publish(snapshot(true, QColor(), true));
        QTRY_COMPARE(m_appLog->count(AccentColor), 1);
        const auto accent = colorOf(m_appLog->last(AccentColor));
        QVERIFY(accent);
        QCOMPARE(accent->red, 0.25);
        QCOMPARE(accent->blue, 0.75);
    }

    void aKeyThatStopsWithTheSameValueBelowIsNotAnnounced()
    {
        m_frontend->systemScheme = 1u;
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_appLog->entries.clear();
        const int reads = m_frontend->reads;
        m_publisher->publish(snapshot(true, QColor(255, 0, 0), true));
        QTRY_COMPARE(m_frontend->reads, reads + 1); // it asked
        settle();
        QCOMPARE(m_appLog->count(ColorScheme), 0); // and the clients have that value
    }

    void aValueOfAnotherBackendIsAnsweredWithTheOwnValue()
    {
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_backendLog->entries.clear();

        // The frontend sends on this backend's own value: no answer.
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(1u));
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), 0);

        // The system backend announces light, and the frontend sends it on.
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(2u));
        QTRY_COMPARE(m_backendLog->count(ColorScheme), 1);
        QCOMPARE(m_backendLog->last(ColorScheme).toUInt(), 1u);
        // The echo of that answer comes back through the frontend and ends it.
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), 1);

        // The same for the accent.
        m_frontend->systemAnnounces(AccentColor, QVariant::fromValue(Color{0, 0, 1}));
        QTRY_COMPARE(m_backendLog->count(AccentColor), 1);
        QCOMPARE(colorOf(m_backendLog->last(AccentColor))->red, 1.0);
        settle();
        QCOMPARE(m_backendLog->count(AccentColor), 1);

        // Another namespace, and a key that is not served, get no answer.
        Q_EMIT m_frontend->SettingChanged(QStringLiteral("org.gnome.desktop.interface"), ColorScheme, QDBusVariant(2u));
        m_frontend->systemAnnounces(QStringLiteral("unknown-key"), QVariant::fromValue(1u));
        settle();
        QCOMPARE(m_backendLog->entries.size(), 2);
    }

    void aBackendThatAnswersBackDoesNotMakeAnEndlessExchange()
    {
        // A window that no burst of this test can outlast.
        m_portal->setReassertWindowForTest(60000);
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_backendLog->entries.clear();
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("Another settings backend keeps announcing")));
        for (int i = 0; i < SettingsPortal::kMaxReasserts + 4; ++i) {
            m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(2u));
        }
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), SettingsPortal::kMaxReasserts);
    }

    // The limit holds answers back, but the last word is the served value.
    void afterABurstTheLastWordIsTheServedValue()
    {
        m_portal->setReassertWindowForTest(1500);
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_appLog->entries.clear();
        m_backendLog->entries.clear();
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("Another settings backend keeps announcing")));
        // Each of these gets its answer.
        for (int i = 0; i < SettingsPortal::kMaxReasserts; ++i) {
            m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(2u));
            settle();
        }
        QCOMPARE(m_backendLog->count(ColorScheme), SettingsPortal::kMaxReasserts);
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 1u);
        // These are over the limit, and end inside the window: the clients
        // have the value of the other backend.
        for (int i = 0; i < 3; ++i) {
            m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(2u));
        }
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), SettingsPortal::kMaxReasserts);
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        QTRY_COMPARE_WITH_TIMEOUT(m_backendLog->count(ColorScheme), SettingsPortal::kMaxReasserts + 1, 4000);
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 1u);
        QCOMPARE(m_backendLog->count(ColorScheme), SettingsPortal::kMaxReasserts + 1);
    }

    // Two announcements in a row: the copy of the first that the frontend
    // sends back is no value of another backend.
    void theCopyOfAnEarlierAnnouncementIsNotAnswered()
    {
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_backendLog->entries.clear();
        m_publisher->publish(snapshot(false, QColor(255, 0, 0)));
        m_publisher->publish(snapshot(true, QColor(255, 0, 0)));
        settle();
        // Light, then dark, and no third one.
        QCOMPARE(m_backendLog->count(ColorScheme), 2);
        QCOMPARE(m_backendLog->last(ColorScheme).toUInt(), 1u);
    }

    // The copy of the last announcement ends the echo of the one before it:
    // a later value equal to that echo is the value of another backend, and
    // gets its answer.
    void aValueEqualToAnEchoThatEndedIsAnswered()
    {
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_publisher->publish(snapshot(false, QColor(255, 0, 0)));
        settle();
        m_backendLog->entries.clear();
        m_appLog->entries.clear();

        // The system backend announces dark, the mode before the last one.
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(1u));
        QTRY_COMPARE(m_backendLog->count(ColorScheme), 1);
        QCOMPARE(m_backendLog->last(ColorScheme).toUInt(), 2u);
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
    }

    // The same in a preview that drafts "follow system": the clients have
    // the value of the other backend, and a Discard tells them the saved mode.
    void aDiscardAfterAnEchoThatEndedAnnouncesTheSavedMode()
    {
        m_frontend->systemScheme = 1u;
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_publisher->publish(snapshot(false, QColor(255, 0, 0)));
        settle();
        m_backendLog->entries.clear();
        m_appLog->entries.clear();

        auto draft = snapshot(false, QColor(255, 0, 0), true);
        draft.followIsDraft = true;
        m_publisher->publish(draft);
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(1u));
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 1u);
        QCOMPARE(m_backendLog->count(ColorScheme), 0); // not served: no answer

        // Discard: the saved light again.
        m_publisher->publish(snapshot(false, QColor(255, 0, 0)));
        QTRY_COMPARE(m_backendLog->count(ColorScheme), 1);
        QCOMPARE(m_backendLog->last(ColorScheme).toUInt(), 2u);
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
    }

    // "Follow system" as a step of a preview: the shell's own read gets
    // NotFound at once, and the clients of the portal keep the saved mode
    // until Apply.
    void aFollowChangeInAPreviewIsNotAnnouncedUntilApply()
    {
        m_frontend->systemScheme = 2u;
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_appLog->entries.clear();

        auto draft = snapshot(true, QColor(255, 0, 0), true);
        draft.followIsDraft = true;
        const int reads = m_frontend->reads;
        m_publisher->publish(draft);
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);
        settle();
        QCOMPARE(m_appLog->count(ColorScheme), 0);
        QCOMPARE(m_frontend->reads, reads + 3); // only the reads of settle()

        // Discard: the saved mode is served again, and it never changed for the clients.
        m_publisher->publish(snapshot(true, QColor(255, 0, 0)));
        settle();
        QCOMPARE(m_appLog->count(ColorScheme), 0);
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 1u);

        // Again, and Apply: now the clients get the mode of the system.
        m_publisher->publish(draft);
        m_publisher->publish(snapshot(true, QColor(255, 0, 0), true));
        QTRY_COMPARE(m_appLog->count(ColorScheme), 1);
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
    }

    // Another backend announces the key during such a draft, and the
    // frontend sends it on: the clients have its value. A Discard tells them
    // the saved mode again.
    void aDiscardAfterAnotherBackendSpokeAnnouncesTheSavedMode()
    {
        m_frontend->systemScheme = 2u;
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_appLog->entries.clear();
        m_backendLog->entries.clear();

        auto draft = snapshot(true, QColor(255, 0, 0), true);
        draft.followIsDraft = true;
        m_publisher->publish(draft);
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(2u));
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        QCOMPARE(m_backendLog->count(ColorScheme), 0); // not served: no answer

        // Discard.
        m_publisher->publish(snapshot(true, QColor(255, 0, 0)));
        QTRY_COMPARE(m_backendLog->count(ColorScheme), 1);
        QCOMPARE(m_backendLog->last(ColorScheme).toUInt(), 1u);
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 1u);
    }

    // A clean shutdown: the appearance is withdrawn, and settle() runs the
    // loop until the clients have the values of the next backend.
    void aCleanStopLeavesTheClientsWithTheNextBackendsValues()
    {
        m_frontend->systemScheme = 2u;
        m_frontend->systemAccent = Color{0.25, 0.5, 0.75};
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_appLog->entries.clear();
        QVERIFY(m_portal->settle(0)); // nothing is pending

        QSignalSpy settled(m_portal.get(), &SettingsPortal::settled);
        m_publisher->withdraw();
        QVERIFY(m_portal->settle(2000));
        QCOMPARE(settled.size(), 1);
        // Both answers are out. One read through the frontend brings them here.
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        const auto accent = colorOf(m_appLog->last(AccentColor));
        QVERIFY(accent);
        QCOMPARE(accent->green, 0.5);
    }

    // The loop guard, with the real controller and an appearance store. The
    // shell reads color-scheme through the frontend, and the frontend asks
    // the shell's backend first.
    void theShellNeverFollowsItsOwnColorScheme()
    {
        AppearanceStore store{QString()};
        QVERIFY(store.setColorMode(QStringLiteral("dark"), true));
        m_frontend->systemScheme = 2u; // the system is light
        AppearanceFeed feed(&store, m_publisher.get());
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_host->registerPortal());
        ColorModeController controller(&store, *m_client, FrontendService);
        QTRY_VERIFY(controller.systemAvailable());

        // An own mode: the shell is dark, and says so.
        QCOMPARE(controller.mode(), QStringLiteral("dark"));
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 1u);

        // Follow the system. The value that the controller holds is the
        // shell's own dark. The system's light must win.
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);
        QTRY_VERIFY(!controller.effectiveDark());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QVERIFY(!controller.systemDark());
        // The shell became light by following: still no color-scheme of its own.
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);
        QVERIFY(!readAll({}).value(Namespace).contains(ColorScheme));

        // It is stable: no further read, no further change.
        settle();
        const int reads = m_frontend->reads;
        QTest::qWait(150);
        settle();
        QCOMPARE(m_frontend->reads, reads + 3); // only the reads of settle()
        QVERIFY(!controller.effectiveDark());

        // The system turns dark: the shell follows.
        m_frontend->systemScheme = 1u;
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(1u));
        QTRY_VERIFY(controller.effectiveDark());
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);

        // A preview that turns "follow system" off and on again is not
        // saved, but the guard is live.
        settle();
        const int announced = m_backendLog->count(ColorScheme);
        m_appLog->entries.clear();
        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QVERIFY(store.dirty());
        // The saved choice follows the system: the key still comes from the
        // next backend, and the draft is announced to no one.
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), announced);
        // The system changes during the draft: the clients get its value,
        // and the shell does not answer it with the saved mode.
        m_frontend->systemScheme = 2u;
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(2u));
        QTRY_COMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        settle();
        QCOMPARE(m_backendLog->count(ColorScheme), announced);
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QCOMPARE(read(Namespace, ColorScheme).errorName(), NotFound);
        store.revertPreview();
        store.endPreview();

        // An own mode again: the shell says light, and holds it against the
        // system's dark.
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 2u);
        m_appLog->entries.clear();
        m_frontend->systemAnnounces(ColorScheme, QVariant::fromValue(1u));
        QTRY_COMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        settle();
        QVERIFY(!controller.effectiveDark());
        QCOMPARE(controller.mode(), QStringLiteral("light"));
    }

    // "Follow system" chosen in a preview, while the shell has a mode of its
    // own: the value that the controller holds is the shell's own dark. The
    // draft must show the light mode of the system, and Apply must keep it.
    void theSystemChoiceInAPreviewShowsTheModeOfTheSystem()
    {
        AppearanceStore store{QString()};
        QVERIFY(store.setColorMode(QStringLiteral("dark"), true));
        m_frontend->systemScheme = 2u;
        AppearanceFeed feed(&store, m_publisher.get());
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_host->registerPortal());
        ColorModeController controller(&store, *m_client, FrontendService);
        QTRY_VERIFY(controller.systemAvailable());
        settle();
        m_appLog->entries.clear();

        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        // The draft takes the mode of the system, inside the preview.
        QTRY_VERIFY(!controller.effectiveDark());
        QVERIFY(store.editing());
        QVERIFY(store.dirty());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
        QCOMPARE(store.values().value(QStringLiteral("colorMode")).toString(), QStringLiteral("light"));
        // The clients of the portal still have the saved dark.
        settle();
        QCOMPARE(m_appLog->count(ColorScheme), 0);
        QVERIFY(m_publisher->snapshot()->dark);

        // Apply saves what was shown, and nothing flips after it.
        QVERIFY(store.applyPreview());
        store.endPreview();
        QVERIFY(!controller.effectiveDark());
        QVERIFY(!m_publisher->snapshot()->dark);
        QTRY_COMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        settle();
        QTest::qWait(100);
        QVERIFY(!controller.effectiveDark());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
    }

    // With no other backend that has the key, "follow system" has nothing
    // to follow. The shell's own answer made it look available. The choice
    // goes back to the mode before it, with the reason, and the shell serves
    // its color-scheme again.
    void followSystemWithNoSystemValueGoesBackToTheOwnMode()
    {
        AppearanceStore store{QString()};
        QVERIFY(store.setColorMode(QStringLiteral("dark"), true));
        AppearanceFeed feed(&store, m_publisher.get());
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_host->registerPortal());
        ColorModeController controller(&store, *m_client, FrontendService);
        QTRY_VERIFY(controller.systemAvailable()); // the shell's own value

        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_COMPARE(controller.mode(), QStringLiteral("dark"));
        QVERIFY(!controller.error().isEmpty());
        QVERIFY(controller.effectiveDark());
        QVERIFY(!store.values().value(QStringLiteral("followSystemColorScheme")).toBool());
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 1u);
        // The shell serves its dark again, and the frontend sends that on:
        // the shell's own value is no system preference, so the reason stays.
        const QString reason = controller.error();
        settle();
        QCOMPARE(controller.error(), reason);
        QVERIFY(!controller.systemKnown());
        QVERIFY(controller.systemAvailable());

        // The same from a light mode.
        QVERIFY(controller.setMode(QStringLiteral("light")));
        QVERIFY(controller.systemAvailable());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QTRY_COMPARE(controller.mode(), QStringLiteral("light"));
        QCOMPARE(unwrapped(read(Namespace, ColorScheme).arguments().at(0)).toUInt(), 2u);
        settle();
        QCOMPARE(controller.error(), reason);
    }

    // "Follow system" chosen in a preview and applied before the system
    // answers, with Appearance still open: the mode of the system is saved,
    // with no draft left to apply a second time.
    void aSystemChoiceAppliedBeforeItsAnswerIsSaved()
    {
        AppearanceStore store{QString()};
        QVERIFY(store.setColorMode(QStringLiteral("dark"), true));
        m_frontend->systemScheme = 2u;
        AppearanceFeed feed(&store, m_publisher.get());
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_host->registerPortal());
        ColorModeController controller(&store, *m_client, FrontendService);
        QTRY_VERIFY(controller.systemAvailable());
        settle();

        QVERIFY(store.beginPreview());
        QVERIFY(controller.setMode(QStringLiteral("system")));
        QVERIFY(store.applyPreview()); // before the answer: the loop has not run
        QTRY_VERIFY(!controller.effectiveDark());
        QVERIFY(store.editing());
        QVERIFY(!store.dirty());
        QVERIFY(!m_publisher->snapshot()->dark);
        QVERIFY(m_publisher->snapshot()->followsSystem);
        store.endPreview();
        QVERIFY(!controller.effectiveDark());
        QCOMPARE(controller.mode(), QStringLiteral("system"));
    }

    // No backend has the key when the shell stops serving it: the clients
    // get the values of a key that is not set.
    void aKeyThatNoBackendHasIsAnnouncedAsNotSet()
    {
        start(snapshot(true, QColor(255, 0, 0)));
        settle();
        m_appLog->entries.clear();
        m_publisher->publish(snapshot(true, QColor(), true));
        QTRY_COMPARE(m_appLog->count(ColorScheme), 1);
        QTRY_COMPARE(m_appLog->count(AccentColor), 1);
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 0u);
        const auto accent = colorOf(m_appLog->last(AccentColor));
        QVERIFY(accent);
        QVERIFY(accent->red < 0 && accent->green < 0 && accent->blue < 0);
        settle();
        QCOMPARE(m_appLog->count(ColorScheme), 1);
    }

    void contrastAndReducedMotionReadsDeduplicationAndFeed()
    {
        start(snapshot(true, QColor(51, 102, 153), /*followsSystem=*/false, /*highContrast=*/false,
                       /*reducedMotion=*/false));
        settle();

        // Initial Read values are uint32 0u (no preference).
        QDBusMessage contrastReply = read(Namespace, Contrast);
        QCOMPARE(contrastReply.type(), QDBusMessage::ReplyMessage);
        const QVariant contrastVal = unwrapped(contrastReply.arguments().at(0));
        QCOMPARE(contrastVal.metaType().id(), int(QMetaType::UInt));
        QCOMPARE(contrastVal.toUInt(), 0u);

        QDBusMessage motionReply = read(Namespace, ReducedMotion);
        QCOMPARE(motionReply.type(), QDBusMessage::ReplyMessage);
        const QVariant motionVal = unwrapped(motionReply.arguments().at(0));
        QCOMPARE(motionVal.metaType().id(), int(QMetaType::UInt));
        QCOMPARE(motionVal.toUInt(), 0u);

        QCOMPARE(m_backendLog->count(Contrast), 1);
        QCOMPARE(m_backendLog->count(ReducedMotion), 1);
        m_backendLog->entries.clear();

        // Unrelated appearance change emits neither contrast nor reduced-motion.
        auto sameAccessibility = snapshot(false, QColor(51, 102, 153), false, false, false);
        sameAccessibility.focusStop = 2;
        m_publisher->publish(sameAccessibility);
        settle();
        QCOMPARE(m_backendLog->count(Contrast), 0);
        QCOMPARE(m_backendLog->count(ReducedMotion), 0);
        QCOMPARE(m_backendLog->count(ColorScheme), 1);

        // Changing contrast alone emits SettingChanged once, and repeating it emits nothing.
        m_backendLog->entries.clear();
        m_publisher->publish(snapshot(false, QColor(51, 102, 153), false, /*highContrast=*/true, false));
        settle();
        QCOMPARE(m_backendLog->count(Contrast), 1);
        QCOMPARE(m_backendLog->count(ReducedMotion), 0);
        QCOMPARE(m_backendLog->last(Contrast).toUInt(), 1u);
        QCOMPARE(unwrapped(read(Namespace, Contrast).arguments().at(0)).toUInt(), 1u);

        // Re-publishing same contrast with another role changed does not re-emit contrast.
        auto sameContrast = snapshot(false, QColor(51, 102, 153), false, true, false);
        sameContrast.roles.insert(QStringLiteral("secondary"), QColor(Qt::cyan));
        m_publisher->publish(sameContrast);
        settle();
        QCOMPARE(m_backendLog->count(Contrast), 1);

        // Changing reduced-motion alone emits SettingChanged once.
        m_backendLog->entries.clear();
        m_publisher->publish(snapshot(false, QColor(51, 102, 153), false, true, /*reducedMotion=*/true));
        settle();
        QCOMPARE(m_backendLog->count(ReducedMotion), 1);
        QCOMPARE(m_backendLog->count(Contrast), 0);
        QCOMPARE(m_backendLog->last(ReducedMotion).toUInt(), 1u);
        const QVariantMap all = readAll({Namespace}).value(Namespace);
        QCOMPARE(all.value(Contrast).toUInt(), 1u);
        QCOMPARE(all.value(ReducedMotion).toUInt(), 1u);

        // Another backend announcing conflicting contrast or reduced-motion is re-asserted.
        m_backendLog->entries.clear();
        m_frontend->systemAnnounces(Contrast, QVariant::fromValue(0u));
        m_frontend->systemAnnounces(ReducedMotion, QVariant::fromValue(0u));
        QTRY_COMPARE(m_backendLog->count(Contrast), 1);
        QTRY_COMPARE(m_backendLog->count(ReducedMotion), 1);
        QCOMPARE(m_backendLog->last(Contrast).toUInt(), 1u);
        QCOMPARE(m_backendLog->last(ReducedMotion).toUInt(), 1u);
        settle();

        // AppearanceFeed maps AppearanceStore "motion" -> reduced-motion cleanly.
        AppearanceStore store{QString()};
        AppearanceFeed feed(&store, m_publisher.get());
        settle();
        QCOMPARE(unwrapped(read(Namespace, ReducedMotion).arguments().at(0)).toUInt(), 0u);
        m_backendLog->entries.clear();
        QVERIFY(store.setValue(QStringLiteral("motion"), false));
        settle();
        QCOMPARE(unwrapped(read(Namespace, ReducedMotion).arguments().at(0)).toUInt(), 1u);
        QCOMPARE(m_backendLog->count(ReducedMotion), 1);
        QCOMPARE(m_backendLog->last(ReducedMotion).toUInt(), 1u);
        QVERIFY(store.setValue(QStringLiteral("motion"), true));
        settle();
        QCOMPARE(unwrapped(read(Namespace, ReducedMotion).arguments().at(0)).toUInt(), 0u);
        QCOMPARE(m_backendLog->count(ReducedMotion), 2);
        QCOMPARE(m_backendLog->last(ReducedMotion).toUInt(), 0u);
    }

    void announceInheritedUsesReadOneAndFallsBackToReadOnV1Frontend()
    {
        // v2 frontend: SettingsPortal calls ReadOne and never deprecated Read.
        m_frontend->systemScheme = 2u;
        m_frontend->systemContrast = 1u;
        m_frontend->systemReducedMotion = 1u;
        start(snapshot(true, QColor(255, 0, 0), false, /*highContrast=*/false, /*reducedMotion=*/false));
        settle();
        m_appLog->entries.clear();
        m_frontend->readOneCalls = 0;
        m_frontend->readCalls = 0;

        m_publisher->withdraw();
        QVERIFY(m_portal->settle(2000));
        QVERIFY(m_frontend->readOneCalls >= 4);
        QCOMPARE(m_frontend->readCalls, 0);
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        QCOMPARE(m_appLog->last(Contrast).toUInt(), 1u);
        QCOMPARE(m_appLog->last(ReducedMotion).toUInt(), 1u);

        // v1 frontend (ReadOne returns UnknownMethod): falls back to deprecated Read.
        m_frontend->rejectReadOne = true;
        m_publisher->publish(snapshot(true, QColor(255, 0, 0), false, false, false));
        settle();
        m_appLog->entries.clear();
        m_frontend->readOneCalls = 0;
        m_frontend->readCalls = 0;

        m_publisher->withdraw();
        QVERIFY(m_portal->settle(2000));
        QVERIFY(m_frontend->readOneCalls >= 4);
        QVERIFY(m_frontend->readCalls >= 4);
        settle();
        QCOMPARE(m_appLog->last(ColorScheme).toUInt(), 2u);
        QCOMPARE(m_appLog->last(Contrast).toUInt(), 1u);
        QCOMPARE(m_appLog->last(ReducedMotion).toUInt(), 1u);
    }
};

QTEST_MAIN(TestSettingsPortal)
#include "test_settings_portal.moc"
