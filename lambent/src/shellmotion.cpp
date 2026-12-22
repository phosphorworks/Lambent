// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ShellMotion.h"

#include <PhosphorAnimation/PhosphorCurve.h>
#include <PhosphorAnimation/Profile.h>

#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QJsonObject>
#include <QLoggingCategory>

#include <utility>

Q_LOGGING_CATEGORY(lcShellMotion, "phosphorshell.motion")

namespace PhosphorShellApp {

namespace {

constexpr QLatin1String kSeedOwner("lambent-seeds");
constexpr QLatin1String kPortalService("org.freedesktop.portal.Desktop");
constexpr QLatin1String kPortalPath("/org/freedesktop/portal/desktop");
constexpr QLatin1String kPortalSettings("org.freedesktop.portal.Settings");
constexpr QLatin1String kAppearanceNamespace("org.freedesktop.appearance");
constexpr QLatin1String kReducedMotionKey("reduced-motion");
constexpr QLatin1String kGnomeNamespace("org.gnome.desktop.interface");
constexpr QLatin1String kGnomeKey("enable-animations");

// The portal wraps values in one or two layers of variant.
QVariant unwrap(QVariant value)
{
    for (int i = 0; i < 4 && value.canConvert<QDBusVariant>(); ++i) {
        value = value.value<QDBusVariant>().variant();
    }
    return value;
}

} // namespace

ShellMotion::ShellMotion(QObject* parent)
    : ShellMotion(QDBusConnection::sessionBus(), QString(kPortalService), parent)
{
}

ShellMotion::ShellMotion(const QDBusConnection& bus, QString portalService, QObject* parent)
    : QObject(parent)
    , m_bus(bus)
    , m_portalService(std::move(portalService))
{
    registerProfiles();

    if (qEnvironmentVariableIsSet("PHOSPHOR_REDUCED_MOTION")) {
        m_reducedMotion = qEnvironmentVariableIntValue("PHOSPHOR_REDUCED_MOTION") != 0;
        qCInfo(lcShellMotion) << "reduced motion from PHOSPHOR_REDUCED_MOTION:" << m_reducedMotion;
        return;
    }

    m_bus.connect(m_portalService, kPortalPath, kPortalSettings, QStringLiteral("SettingChanged"), this,
                  SLOT(onSettingChanged(QString, QString, QDBusVariant)));
    readPortal();
}

ShellMotion::~ShellMotion()
{
    unpublish();
}

bool ShellMotion::reducedMotion() const
{
    return m_reducedMotion;
}

QString ShellMotion::settlePath()
{
    return QStringLiteral("shell.settle");
}

PhosphorAnimation::PhosphorProfileRegistry* ShellMotion::profileRegistry()
{
    return &m_profiles;
}

PhosphorAnimation::CurveRegistry* ShellMotion::curveRegistry()
{
    return &m_curves;
}

void ShellMotion::publish()
{
    if (m_published) {
        return;
    }
    PhosphorAnimation::PhosphorCurve::setDefaultRegistry(&m_curves);
    PhosphorAnimation::PhosphorProfileRegistry::setDefaultRegistry(&m_profiles);
    PhosphorAnimation::QtQuickClockManager::setDefaultManager(&m_clocks);
    m_published = true;
}

void ShellMotion::unpublish()
{
    if (!m_published) {
        return;
    }
    PhosphorAnimation::PhosphorCurve::setDefaultRegistry(nullptr);
    PhosphorAnimation::PhosphorProfileRegistry::setDefaultRegistry(nullptr);
    PhosphorAnimation::QtQuickClockManager::setDefaultManager(nullptr);
    m_published = false;
}

void ShellMotion::registerProfiles()
{
    m_profiles.setLowPrecedenceOwnerTag(QString(kSeedOwner));

    // The settle primitive, for any change of position or size: spring
    // omega 22, zeta 0.85, one 3 % overshoot,
    // at rest in about 250 ms. The duration bounds the analytic step
    // response PhosphorMotionAnimation plays; the spring's own settle
    // time is what shapes it.
    QJsonObject settle;
    settle.insert(QLatin1String(PhosphorAnimation::Profile::JsonFieldCurve), QStringLiteral("spring:22,0.85"));
    settle.insert(QLatin1String(PhosphorAnimation::Profile::JsonFieldDuration), 250);
    const auto profile = PhosphorAnimation::Profile::fromJson(settle, m_curves);
    if (!profile.curve) {
        qCWarning(lcShellMotion) << "settle spring did not resolve; positional settles use the library default";
        return;
    }
    m_profiles.registerProfile(settlePath(), profile, QString(kSeedOwner));
}

std::optional<bool> ShellMotion::reducedMotionFor(const QString& ns, const QString& key, const QVariant& value)
{
    const QVariant v = unwrap(value);
    if (ns == kAppearanceNamespace && key == kReducedMotionKey) {
        if (v.metaType().id() != QMetaType::UInt) {
            return std::nullopt;
        }
        // Per org.freedesktop.portal.Settings, unknown uint32 values are
        // treated as 0 (no preference).
        return v.toUInt() == 1u;
    }
    if (ns == kGnomeNamespace && key == kGnomeKey) {
        return v.metaType().id() == QMetaType::Bool ? std::optional<bool>(!v.toBool()) : std::nullopt;
    }
    return std::nullopt;
}

void ShellMotion::applyPortalSetting(const QString& ns, const QString& key, const QVariant& value)
{
    const auto reduced = reducedMotionFor(ns, key, value);
    if (!reduced.has_value()) {
        return;
    }
    if (ns == kAppearanceNamespace && key == kReducedMotionKey) {
        m_appearanceReducedMotion = *reduced;
    } else if (ns == kGnomeNamespace && key == kGnomeKey) {
        m_gnomeReducedMotion = *reduced;
    }
    setReducedMotion(m_appearanceReducedMotion.value_or(m_gnomeReducedMotion.value_or(false)));
}

quint64 ShellMotion::generationFor(const QString& ns, const QString& key) const
{
    if (ns == kAppearanceNamespace && key == kReducedMotionKey) {
        return m_appearanceGeneration;
    }
    if (ns == kGnomeNamespace && key == kGnomeKey) {
        return m_gnomeGeneration;
    }
    return 0;
}

void ShellMotion::readPortal()
{
    // Prefer Settings v2 ReadOne (single-wrapped variant), falling back to
    // deprecated v1 Read only on UnknownMethod. When a backend answers both
    // namespaces, org.freedesktop.appearance takes precedence regardless of
    // reply order.
    readPortalKey(QString(kAppearanceNamespace), QString(kReducedMotionKey), QStringLiteral("ReadOne"),
                  ++m_appearanceGeneration);
    readPortalKey(QString(kGnomeNamespace), QString(kGnomeKey), QStringLiteral("ReadOne"), ++m_gnomeGeneration);
}

void ShellMotion::readPortalKey(const QString& ns, const QString& key, const QString& method, quint64 generation)
{
    QDBusMessage call = QDBusMessage::createMethodCall(m_portalService, kPortalPath, kPortalSettings, method);
    call << ns << key;
    auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, ns, key, method, generation](QDBusPendingCallWatcher* w) {
                w->deleteLater();
                if (generation != generationFor(ns, key)) {
                    return;
                }
                const QDBusPendingReply<QDBusVariant> reply = *w;
                if (reply.isError()) {
                    if (method == QLatin1String("ReadOne") && reply.error().type() == QDBusError::UnknownMethod) {
                        readPortalKey(ns, key, QStringLiteral("Read"), generation);
                    }
                    return;
                }
                applyPortalSetting(ns, key, reply.value().variant());
            });
}

void ShellMotion::onSettingChanged(const QString& ns, const QString& key, const QDBusVariant& value)
{
    if (!reducedMotionFor(ns, key, value.variant()).has_value()) {
        return;
    }
    if (ns == kAppearanceNamespace && key == kReducedMotionKey) {
        ++m_appearanceGeneration;
    } else if (ns == kGnomeNamespace && key == kGnomeKey) {
        ++m_gnomeGeneration;
    }
    applyPortalSetting(ns, key, value.variant());
}

void ShellMotion::setReducedMotion(bool reduced)
{
    if (m_reducedMotion == reduced) {
        return;
    }
    m_reducedMotion = reduced;
    qCInfo(lcShellMotion) << "reduced motion:" << reduced;
    Q_EMIT reducedMotionChanged();
}

} // namespace PhosphorShellApp
