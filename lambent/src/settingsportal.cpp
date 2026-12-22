// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SettingsPortal.h"

#include "AppearancePublisher.h"
#include "PortalColor.h"
#include "PortalDesktopHost.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QEventLoop>
#include <QLoggingCategory>
#include <QMap>
#include <QRgba64>
#include <QTimer>
#include <QVariantMap>

#include <mutex>
#include <utility>

Q_LOGGING_CATEGORY(lcSettingsPortal, "phosphorshell.settingsportal")

namespace PhosphorShellApp {

using PortalSettings = QMap<QString, QVariantMap>;

namespace {

const QString FrontendService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString FrontendInterface = QStringLiteral("org.freedesktop.portal.Settings");
const QString SettingChanged = QStringLiteral("SettingChanged");
constexpr int ReadTimeoutMs = 5000;

QString settingsIntrospectionXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Settings\">"
        "  <method name=\"ReadAll\">"
        "    <arg type=\"as\" name=\"namespaces\" direction=\"in\"/>"
        "    <arg type=\"a{sa{sv}}\" name=\"value\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"Read\">"
        "    <arg type=\"s\" name=\"namespace\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"key\" direction=\"in\"/>"
        "    <arg type=\"v\" name=\"value\" direction=\"out\"/>"
        "  </method>"
        "  <signal name=\"SettingChanged\">"
        "    <arg type=\"s\" name=\"namespace\"/>"
        "    <arg type=\"s\" name=\"key\"/>"
        "    <arg type=\"v\" name=\"value\"/>"
        "  </signal>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

// A value as it came over the bus, without the variant wrappers that the
// legacy `Read` of the frontend adds.
QVariant unwrapped(QVariant value)
{
    for (int i = 0; i < 3 && value.metaType() == QMetaType::fromType<QDBusVariant>(); ++i) {
        value = value.value<QDBusVariant>().variant();
    }
    return value;
}

// True when `value`, from the bus, is the same setting as `own`.
bool sameValue(const QVariant& value, const QVariant& own)
{
    if (own.metaType() == QMetaType::fromType<PortalColor>()) {
        if (value.metaType() != QMetaType::fromType<QDBusArgument>()) {
            return false;
        }
        const auto argument = value.value<QDBusArgument>();
        if (argument.currentSignature() != QLatin1String("(ddd)")) {
            return false;
        }
        PortalColor color;
        argument >> color;
        const auto mine = own.value<PortalColor>();
        return color.red == mine.red && color.green == mine.green && color.blue == mine.blue;
    }
    return value.metaType().id() == QMetaType::UInt && value.toUInt() == own.toUInt();
}

// True when two values of this portal are the same setting.
bool sameOwnValue(const QVariant& a, const QVariant& b)
{
    if (a.metaType() != b.metaType()) {
        return false;
    }
    if (a.metaType() == QMetaType::fromType<PortalColor>()) {
        const auto x = a.value<PortalColor>();
        const auto y = b.value<PortalColor>();
        return x.red == y.red && x.green == y.green && x.blue == y.blue;
    }
    return a.toUInt() == b.toUInt();
}

} // namespace

void SettingsPortal::registerDBusTypes()
{
    static std::once_flag once;
    std::call_once(once, [] {
        qDBusRegisterMetaType<PortalColor>();
        qDBusRegisterMetaType<PortalSettings>();
    });
}

SettingsPortal::Values SettingsPortal::valuesOf(const std::optional<AppearanceSnapshot>& snapshot)
{
    Values values;
    if (!snapshot) {
        return values;
    }
    // While the shell follows the system, and while a preview drafts the
    // other choice, color-scheme comes from the next backend: the shell
    // reads it there. A draft announces nothing (update()).
    if (!snapshot->followsSystem && !snapshot->followIsDraft) {
        values.colorScheme = snapshot->dark ? 1u : 2u;
    }
    const auto primary = snapshot->roles.constFind(QStringLiteral("primary"));
    if (primary != snapshot->roles.constEnd() && primary->isValid()) {
        // From the 16 bits of each channel, in double: QColor::redF() is a float.
        const QRgba64 color = primary->toRgb().rgba64();
        constexpr double full = 65535.0;
        values.accentColor = std::array<double, 3>{color.red() / full, color.green() / full, color.blue() / full};
    }
    values.contrast = snapshot->highContrast ? 1u : 0u;
    values.reducedMotion = snapshot->reducedMotion ? 1u : 0u;
    return values;
}

bool SettingsPortal::namespaceMatches(const QStringList& patterns, const QString& name)
{
    if (patterns.isEmpty()) {
        return true;
    }
    for (const QString& pattern : patterns) {
        if (pattern.isEmpty() || pattern == name) {
            return true;
        }
        // A trailing `*` is a plain prefix, as the frontend matches it: `*`
        // matches every name, and `a.b.*` does not match `a.b`.
        if (pattern.endsWith(QLatin1Char('*')) && name.startsWith(QStringView(pattern).chopped(1))) {
            return true;
        }
    }
    return false;
}

SettingsPortal::SettingsPortal(PortalDesktopHost* host, AppearancePublisher* publisher, QObject* parent)
    : SettingsPortal(host, publisher, FrontendService, parent)
{
}

SettingsPortal::SettingsPortal(PortalDesktopHost* host, AppearancePublisher* publisher, QString frontendService,
                               QObject* parent)
    : QObject(parent)
    , m_host(host)
    , m_publisher(publisher)
    , m_frontendService(std::move(frontendService))
{
    registerDBusTypes();
    if (publisher) {
        connect(publisher, &AppearancePublisher::changed, this, &SettingsPortal::update);
    }
    if (host) {
        connect(host, &PortalDesktopHost::registeredChanged, this, &SettingsPortal::update);
    }
}

SettingsPortal::~SettingsPortal()
{
    if (m_attached && m_host) {
        m_host->connection().disconnect(m_frontendService, QString::fromLatin1(PortalDesktopHost::kDesktopObjectPath),
                                        FrontendInterface, SettingChanged, this,
                                        SLOT(frontendSettingChanged(QString, QString, QDBusVariant)));
        m_host->removeInterface(QString::fromLatin1(kSettingsInterface));
    }
}

bool SettingsPortal::registerPortal()
{
    if (m_attached) {
        return true;
    }
    if (!m_host) {
        qCWarning(lcSettingsPortal) << "No portal host. Settings portal stays inert.";
        return false;
    }
    m_host->addInterface(
        QString::fromLatin1(kSettingsInterface), settingsIntrospectionXml(), this,
        [this](const QDBusMessage& message) {
            return handleCall(message);
        },
        [] {
            return QVariantMap{{QStringLiteral("version"), QVariant::fromValue(kVersion)}};
        });
    m_attached = true;
    // What the frontend sends on, from this backend and from the others.
    m_host->connection().connect(m_frontendService, QString::fromLatin1(PortalDesktopHost::kDesktopObjectPath),
                                 FrontendInterface, SettingChanged, this,
                                 SLOT(frontendSettingChanged(QString, QString, QDBusVariant)));
    update();
    return true;
}

SettingsPortal::Values SettingsPortal::served() const
{
    return m_publisher ? valuesOf(m_publisher->snapshot()) : Values();
}

std::optional<QVariant> SettingsPortal::valueOf(const Values& values, Key key)
{
    if (key == ColorScheme && values.colorScheme) {
        return QVariant::fromValue(*values.colorScheme);
    }
    if (key == AccentColor && values.accentColor) {
        const auto& color = *values.accentColor;
        return QVariant::fromValue(PortalColor{color[0], color[1], color[2]});
    }
    if (key == Contrast && values.contrast) {
        return QVariant::fromValue(*values.contrast);
    }
    if (key == ReducedMotion && values.reducedMotion) {
        return QVariant::fromValue(*values.reducedMotion);
    }
    return std::nullopt;
}

QVariant SettingsPortal::unsetValue(Key key)
{
    // color-scheme, contrast, and reduced-motion 0 mean "no preference". An
    // accent color out of the range 0 to 1 is "not set".
    if (key == AccentColor) {
        return QVariant::fromValue(PortalColor{-1.0, -1.0, -1.0});
    }
    return QVariant::fromValue(0u);
}

QString SettingsPortal::keyName(Key key)
{
    switch (key) {
    case ColorScheme:
        return QString::fromLatin1(kColorSchemeKey);
    case AccentColor:
        return QString::fromLatin1(kAccentColorKey);
    case Contrast:
        return QString::fromLatin1(kContrastKey);
    case ReducedMotion:
        return QString::fromLatin1(kReducedMotionKey);
    case KeyCount:
        break;
    }
    return {};
}

bool SettingsPortal::handleCall(const QDBusMessage& message)
{
    if (!m_host) {
        return false;
    }
    const QDBusConnection connection = m_host->connection();
    const QVariantList arguments = message.arguments();
    const Values values = served();
    if (message.member() == QLatin1String("Read")) {
        if (arguments.size() != 2 || arguments.at(0).metaType().id() != QMetaType::QString
            || arguments.at(1).metaType().id() != QMetaType::QString) {
            connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Read takes a namespace and a key")));
            return true;
        }
        std::optional<QVariant> value;
        if (arguments.at(0).toString() == QLatin1String(kAppearanceNamespace)) {
            for (int key = 0; key < KeyCount; ++key) {
                if (arguments.at(1).toString() == keyName(Key(key))) {
                    value = valueOf(values, Key(key));
                }
            }
        }
        if (!value) {
            // The frontend goes on to the next backend.
            connection.send(message.createErrorReply(QString::fromLatin1(kNotFoundError),
                                                     QStringLiteral("Requested setting not found")));
            return true;
        }
        connection.send(message.createReply(QVariant::fromValue(QDBusVariant(*value))));
        return true;
    }
    if (message.member() == QLatin1String("ReadAll")) {
        if (arguments.size() != 1 || arguments.at(0).metaType().id() != QMetaType::QStringList) {
            connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("ReadAll takes a list of names")));
            return true;
        }
        PortalSettings settings;
        if (namespaceMatches(arguments.at(0).toStringList(), QString::fromLatin1(kAppearanceNamespace))) {
            QVariantMap appearance;
            for (int key = 0; key < KeyCount; ++key) {
                if (const auto value = valueOf(values, Key(key))) {
                    appearance.insert(keyName(Key(key)), *value);
                }
            }
            if (!appearance.isEmpty()) {
                settings.insert(QString::fromLatin1(kAppearanceNamespace), appearance);
            }
        }
        connection.send(message.createReply(QVariant::fromValue(settings)));
        return true;
    }
    return false;
}

void SettingsPortal::update()
{
    const bool onBus = m_attached && m_host && m_host->isRegistered();
    const auto snapshot = m_publisher ? m_publisher->snapshot() : std::nullopt;
    const Values next = onBus ? valuesOf(snapshot) : Values();
    for (int index = 0; index < KeyCount; ++index) {
        const Key key = Key(index);
        KeyState& state = m_keys[key];
        if (!onBus) {
            state.told.reset();
            state.echo.reset();
            continue;
        }
        const auto now = valueOf(next, key);
        if (now) {
            if (!state.told || !sameOwnValue(*state.told, *now)) {
                announce(key, *now);
            }
        } else if (state.told) {
            if (key == ColorScheme && snapshot && snapshot->followIsDraft) {
                // "Follow system" is a step of a preview. Read answers
                // NotFound at once, for the shell's own read, and this
                // backend announces nothing until Apply. A client that reads
                // the key meanwhile gets the value of the next backend.
                continue;
            }
            const QVariant last = *std::exchange(state.told, std::nullopt);
            state.echo.reset();
            announceInherited(key, last);
        }
    }
}

void SettingsPortal::announce(Key key, const QVariant& value)
{
    KeyState& state = m_keys[key];
    ++state.generation;
    // The frontend sends each announcement back. The one before this one can
    // still be on its way, and is no value of another backend.
    state.echo = std::exchange(state.told, value);
    emitChanged(key, value);
}

void SettingsPortal::emitChanged(Key key, const QVariant& value)
{
    m_host->emitSignal(
        QString::fromLatin1(kSettingsInterface), SettingChanged,
        {QString::fromLatin1(kAppearanceNamespace), keyName(key), QVariant::fromValue(QDBusVariant(value))});
}

void SettingsPortal::announceInherited(Key key, const QVariant& last)
{
    // The key now comes from the next backend, and no backend tells the
    // clients. Read it through the frontend and tell them, when it differs
    // from what they have.
    const quint64 generation = ++m_keys[key].generation;
    ++m_pendingReads;
    readInherited(key, last, generation, QStringLiteral("ReadOne"));
}

void SettingsPortal::readInherited(Key key, const QVariant& last, quint64 generation, const QString& method)
{
    auto call = QDBusMessage::createMethodCall(
        m_frontendService, QString::fromLatin1(PortalDesktopHost::kDesktopObjectPath), FrontendInterface, method);
    call << QString::fromLatin1(kAppearanceNamespace) << keyName(key);
    auto* watcher = new QDBusPendingCallWatcher(m_host->connection().asyncCall(call, ReadTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, key, last, generation, method](QDBusPendingCallWatcher* finished) {
                finished->deleteLater();
                const QDBusPendingReply<QDBusVariant> reply = *finished;
                if (reply.isError() && method == QLatin1String("ReadOne")
                    && reply.error().type() == QDBusError::UnknownMethod && generation == m_keys[key].generation
                    && m_host && m_host->isRegistered() && !valueOf(served(), key)) {
                    readInherited(key, last, generation, QStringLiteral("Read"));
                    return;
                }
                if (generation == m_keys[key].generation && m_host && m_host->isRegistered()
                    && !valueOf(served(), key)) {
                    std::optional<QVariant> inherited;
                    if (!reply.isError()) {
                        inherited = unwrapped(reply.value().variant());
                    } else if (reply.error().name() == QLatin1String(kNotFoundError)) {
                        // No backend has the key: the value that the
                        // specification gives for one that is not set.
                        inherited = unsetValue(key);
                    }
                    if (inherited && !sameValue(*inherited, last)) {
                        emitChanged(key, *inherited);
                    }
                }
                if (--m_pendingReads == 0) {
                    Q_EMIT settled();
                }
            });
}

bool SettingsPortal::settle(int timeoutMs)
{
    if (m_pendingReads == 0) {
        return true;
    }
    // The frontend answers each read by asking this backend first, so the
    // loop must run: it answers NotFound, and the frontend goes on to the
    // next backend.
    QEventLoop loop;
    connect(this, &SettingsPortal::settled, &loop, &QEventLoop::quit);
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    return m_pendingReads == 0;
}

void SettingsPortal::setReassertWindowForTest(qint64 milliseconds)
{
    m_reassertWindowMs = milliseconds;
}

void SettingsPortal::frontendSettingChanged(const QString& group, const QString& key, const QDBusVariant& value)
{
    if (group != QLatin1String(kAppearanceNamespace) || !m_host || !m_host->isRegistered()) {
        return;
    }
    for (int index = 0; index < KeyCount; ++index) {
        const Key own = Key(index);
        if (key != keyName(own)) {
            continue;
        }
        KeyState& state = m_keys[own];
        const QVariant heard = unwrapped(value.variant());
        if (!state.told) {
            return; // nothing told
        }
        if (sameValue(heard, *state.told)) {
            // The copy of the last announcement: every copy before it has
            // come back, so the echo is over. A later value equal to the
            // echo is the value of another backend.
            state.echo.reset();
            return;
        }
        if (state.echo && sameValue(heard, *state.echo)) {
            return; // the copy of the announcement before the last one
        }
        if (!valueOf(served(), own)) {
            // Not served now, while a draft keeps what was told: the clients
            // have the value of another backend. A Discard tells them the
            // served value again.
            state.told.reset();
            state.echo.reset();
            return;
        }
        // Another backend announced the key, and the frontend sent it on
        // although this backend comes first. Say the value that applies.
        if (!state.window.isValid() || state.window.elapsed() > m_reassertWindowMs) {
            state.window.start();
            state.reasserts = 0;
        }
        if (++state.reasserts > kMaxReasserts) {
            // Too many in one window: answer once more when the window is
            // over, so that the last word is the value that applies.
            if (!state.catchUp) {
                state.catchUp = new QTimer(this);
                state.catchUp->setSingleShot(true);
                connect(state.catchUp, &QTimer::timeout, this, [this, own] {
                    reassert(own);
                });
                qCWarning(lcSettingsPortal)
                    << "Another settings backend keeps announcing" << key << "and gets one answer when it stops";
            }
            if (!state.catchUp->isActive()) {
                state.catchUp->start(int(qMax<qint64>(1, m_reassertWindowMs - state.window.elapsed())));
            }
            return;
        }
        reassert(own);
        return;
    }
}

void SettingsPortal::reassert(Key key)
{
    if (!m_host || !m_host->isRegistered()) {
        return;
    }
    if (const auto value = valueOf(served(), key)) {
        // The same value again: it is not a new announcement, and has no echo
        // to remember beside it.
        m_keys[key].told = *value;
        emitChanged(key, *value);
    }
}

} // namespace PhosphorShellApp
