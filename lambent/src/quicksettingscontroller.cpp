// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "QuickSettingsController.h"
#include "PhosphorShellI18n.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QJsonValue>

#include <array>
#include <utility>

namespace PhosphorShellApp {
using PhosphorServiceNightLight::NightLight;
namespace {
const QString power = QStringLiteral("org.freedesktop.UPower.PowerProfiles");
const QString powerPath = QStringLiteral("/org/freedesktop/UPower/PowerProfiles");
const QString propertiesInterface = QStringLiteral("org.freedesktop.DBus.Properties");
const QString timeFormat = QStringLiteral("HH:mm");
QDBusMessage getAll(const QString& service, const QString& path, const QString& interface)
{
    auto message = QDBusMessage::createMethodCall(service, path, propertiesInterface, QStringLiteral("GetAll"));
    message << interface;
    return message;
}
QStringList profileIds(const QVariant& value)
{
    QList<QVariantMap> rows;
    if (value.metaType() == QMetaType::fromType<QDBusArgument>())
        rows = qdbus_cast<QList<QVariantMap>>(value.value<QDBusArgument>());
    else
        for (const auto& item : value.toList())
            rows.append(item.toMap());
    QStringList result;
    for (const auto& row : rows) {
        const auto id = row.value(QLatin1String("Profile")).toString();
        if ((id == QLatin1String("power-saver") || id == QLatin1String("balanced")
             || id == QLatin1String("performance"))
            && !result.contains(id))
            result.append(id);
    }
    return result;
}
QString scheduleName(NightLight::Mode mode)
{
    switch (mode) {
    case NightLight::Mode::Constant:
        return QStringLiteral("manual");
    case NightLight::Mode::Hours:
        return QStringLiteral("custom");
    case NightLight::Mode::Location:
        return QStringLiteral("automatic");
    }
    return {};
}
using Kind = ConfigRule::Kind;
constexpr QLatin1StringView kNightEnabled("enabled");
constexpr QLatin1StringView kNightSchedule("schedule");
constexpr QLatin1StringView kNightTemperature("temperature");
constexpr QLatin1StringView kNightEvening("evening");
constexpr QLatin1StringView kNightMorning("morning");
constexpr QLatin1StringView kNightLatitude("latitude");
constexpr QLatin1StringView kNightLongitude("longitude");
constexpr std::array kNightSchedules{QLatin1StringView("custom"), QLatin1StringView("manual"),
                                     QLatin1StringView("automatic")};
constexpr std::array kNightRules{
    ConfigRule{.path = kNightEnabled},
    ConfigRule{.path = kNightSchedule, .kind = Kind::Choice, .choices = kNightSchedules},
    ConfigRule{.path = kNightTemperature,
               .kind = Kind::Integer,
               .fallback = NightLight::DefaultNightTemperature,
               .minimum = QuickSettingsController::kMinTemperature,
               .maximum = QuickSettingsController::kMaxTemperature},
    ConfigRule{.path = kNightEvening, .kind = Kind::Time, .fallback = 18 * 60},
    ConfigRule{.path = kNightMorning, .kind = Kind::Time, .fallback = 6 * 60, .unlike = kNightEvening},
    ConfigRule{.path = kNightLatitude, .kind = Kind::Number, .minimum = -90, .maximum = 90},
    ConfigRule{.path = kNightLongitude, .kind = Kind::Number, .minimum = -180, .maximum = 180},
};
}
QuickSettingsController::QuickSettingsController(QObject* parent)
    : QuickSettingsController(QDBusConnection::systemBus(), std::make_unique<NightLight>(),
                              PhosphorPaths::appConfigDir() + QStringLiteral("/nightlight.json"), parent)
{
}
QuickSettingsController::QuickSettingsController(QDBusConnection system, std::unique_ptr<NightLight> nightLight,
                                                 QString nightLightConfig, QObject* parent)
    : QObject(parent)
    , m_system(std::move(system))
    , m_nightLight(std::move(nightLight))
    , m_nightConfig(std::move(nightLightConfig), kNightRules)
{
    applyNightConfig();
    connect(&m_nightConfig, &ConfigFile::changed, this, &QuickSettingsController::applyNightConfig);
    // The user can have corrected what stopped a change.
    connect(&m_nightConfig, &ConfigFile::editTaken, this, [this] {
        setNightError({});
    });
    // The library emits each signal only when its value changed.
    for (const auto signal : {&NightLight::availableChanged, &NightLight::enabledChanged, &NightLight::modeChanged,
                              &NightLight::nightTemperatureChanged, &NightLight::hoursChanged,
                              &NightLight::locationChanged, &NightLight::activeChanged})
        connect(m_nightLight.get(), signal, this, &QuickSettingsController::changed);
    // An inhibition taken "until the next transition" ends by itself there.
    connect(m_nightLight.get(), &NightLight::inhibitedChanged, this, [this] {
        if (!m_nightLight->isInhibited())
            m_cookie.reset();
        Q_EMIT changed();
    });
    auto* profiles = new QDBusServiceWatcher(power, m_system, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(profiles, &QDBusServiceWatcher::serviceOwnerChanged, this, [this] {
        const bool hadState = m_powerPending || m_power != PowerState{};
        ++m_powerEpoch;
        m_powerPending = false;
        m_power = {};
        if (hadState)
            Q_EMIT changed();
        refreshPower();
    });
    m_system.connect(power, powerPath, propertiesInterface, QStringLiteral("PropertiesChanged"), this,
                     SLOT(propertiesChanged(QString, QVariantMap, QStringList)));
    refreshPower();
}
QuickSettingsController::~QuickSettingsController() = default;
std::optional<NightLight::Mode> QuickSettingsController::scheduleMode(const QString& name)
{
    if (name == QLatin1String("manual"))
        return NightLight::Mode::Constant;
    if (name == QLatin1String("custom"))
        return NightLight::Mode::Hours;
    if (name == QLatin1String("automatic"))
        return NightLight::Mode::Location;
    return std::nullopt;
}
bool QuickSettingsController::nightLightAvailable() const
{
    return m_nightLight->isAvailable();
}
bool QuickSettingsController::nightLightEnabled() const
{
    return m_nightLight->isEnabled();
}
bool QuickSettingsController::nightLightRunning() const
{
    return m_nightLight->isActive();
}
bool QuickSettingsController::nightLightInhibited() const
{
    return m_nightLight->isInhibited();
}
int QuickSettingsController::nightLightTemperature() const
{
    return m_nightLight->nightTemperature();
}
QString QuickSettingsController::nightLightSchedule() const
{
    return scheduleName(m_nightLight->mode());
}
QString QuickSettingsController::nightLightMorning() const
{
    return m_nightLight->morningStart().toString(timeFormat);
}
QString QuickSettingsController::nightLightEvening() const
{
    return m_nightLight->eveningStart().toString(timeFormat);
}
bool QuickSettingsController::nightLightNeedsLocation() const
{
    return m_nightLight->mode() == NightLight::Mode::Location && !m_nightLight->hasLocation();
}
void QuickSettingsController::applyNightConfig()
{
    m_nightLight->setNightTemperature(m_nightConfig.value(kNightTemperature).toInt());
    m_nightLight->setHours(QTime::fromString(m_nightConfig.value(kNightEvening).toString(), timeFormat),
                           QTime::fromString(m_nightConfig.value(kNightMorning).toString(), timeFormat));
    if (nightLightHasLocation())
        m_nightLight->setLocation(m_nightConfig.value(kNightLatitude).toDouble(),
                                  m_nightConfig.value(kNightLongitude).toDouble());
    else
        m_nightLight->clearLocation();
    if (const auto mode = scheduleMode(m_nightConfig.value(kNightSchedule).toString())) {
        const bool wasManual = m_nightLight->mode() == NightLight::Mode::Constant;
        m_nightLight->setMode(*mode);
        // A pause of the manual schedule has no end. With a schedule, it ends
        // at the next transition.
        if (m_cookie && wasManual && *mode != NightLight::Mode::Constant)
            m_nightLight->uninhibit(*std::exchange(m_cookie, m_nightLight->inhibit(true)));
    }
    const bool isEnabled = m_nightConfig.value(kNightEnabled).toBool();
    // Turning it off ends a pause: there is nothing left to hold off.
    if (!isEnabled)
        setNightLightPaused(false);
    m_nightLight->setEnabled(isEnabled);
}
bool QuickSettingsController::nightLightHasLocation() const
{
    return m_nightConfig.value(kNightLatitude).isDouble() && m_nightConfig.value(kNightLongitude).isDouble();
}
QString QuickSettingsController::errorText(const NightLightRefusal& refusal)
{
    switch (refusal.error) {
    case NightLightError::Temperature:
        return PhosphorI18n::tr("Choose a temperature from 1000 K to 6500 K");
    case NightLightError::Schedule:
        return PhosphorI18n::tr("Choose a valid Night light schedule");
    case NightLightError::Times:
        return PhosphorI18n::tr("Choose different valid start and end times");
    case NightLightError::Location:
        return PhosphorI18n::tr("Choose a latitude from -90 to 90 and a longitude from -180 to 180");
    case NightLightError::NotSaved:
        return PhosphorI18n::tr("Could not save Night light settings. %1").arg(refusal.reason);
    }
    return {};
}
std::expected<void, NightLightRefusal> QuickSettingsController::saveNightConfig(const NightLightChange& change)
{
    // Only what this change sets: the file keeps the other values.
    QList<ConfigFile::Change> changes;
    if (change.enabled)
        changes.append({kNightEnabled, *change.enabled});
    if (change.mode)
        changes.append({kNightSchedule, scheduleName(*change.mode)});
    if (change.temperature)
        changes.append({kNightTemperature, *change.temperature});
    if (change.times) {
        changes.append({kNightEvening, change.times->evening.toString(timeFormat)});
        changes.append({kNightMorning, change.times->morning.toString(timeFormat)});
    }
    if (change.location) {
        changes.append({kNightLatitude, change.location->latitude});
        changes.append({kNightLongitude, change.location->longitude});
    }
    if (const auto saved = m_nightConfig.save(changes); !saved) {
        if (saved.error().kind == ConfigFile::SaveError::Kind::NotSaved)
            return std::unexpected(
                NightLightRefusal{.reason = saved.error().reason, .isFileFaulty = saved.error().isFileFaulty});
        return std::unexpected(NightLightRefusal{change.temperature    ? NightLightError::Temperature
                                                     : change.times    ? NightLightError::Times
                                                     : change.location ? NightLightError::Location
                                                                       : NightLightError::Schedule});
    }
    return {};
}
std::expected<void, NightLightRefusal> QuickSettingsController::changeNightLight(const NightLightChange& change)
{
    // The file tells the night light what it now holds.
    if (const auto saved = saveNightConfig(change); !saved)
        return saved;
    // An error of the change before is no longer true.
    setNightError({});
    return {};
}
void QuickSettingsController::applyNightLight(const NightLightChange& change)
{
    // Also a second refusal for the same reason tells the panel that nothing
    // changed, so that its slider goes back.
    setNightError({});
    const auto done = changeNightLight(change);
    setNightError(done ? QString() : errorText(done.error()));
}
void QuickSettingsController::refreshPower()
{
    const auto serial = ++m_powerRead;
    const auto epoch = m_powerEpoch;
    auto* watcher = new QDBusPendingCallWatcher(m_system.asyncCall(getAll(power, powerPath, power)), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, serial, epoch] {
        const QDBusPendingReply<QVariantMap> reply = *watcher;
        watcher->deleteLater();
        if (serial != m_powerRead || epoch != m_powerEpoch)
            return;
        const auto values = reply.isError() ? QVariantMap{} : reply.value();
        const PowerState state{!reply.isError(), values.value(QLatin1String("ActiveProfile")).toString(),
                               profileIds(values.value(QLatin1String("Profiles"))),
                               values.value(QLatin1String("PerformanceDegraded")).toString()};
        if (state != m_power) {
            m_power = state;
            Q_EMIT changed();
        }
    });
}
void QuickSettingsController::propertiesChanged(const QString& interface, const QVariantMap&, const QStringList&)
{
    if (interface == power)
        refreshPower();
}
void QuickSettingsController::setNightError(const QString& error)
{
    if (error == m_nightError)
        return;
    m_nightError = error;
    Q_EMIT changed();
}
void QuickSettingsController::toggleNightLight()
{
    setNightLightEnabled(!m_nightLight->isEnabled());
}
void QuickSettingsController::setNightLightEnabled(bool enabled)
{
    applyNightLight({.enabled = enabled});
}
void QuickSettingsController::setNightLightTemperature(int temperature)
{
    applyNightLight({.temperature = temperature});
}
void QuickSettingsController::setNightLightSchedule(const QString& schedule)
{
    const auto mode = scheduleMode(schedule);
    if (!mode) {
        setNightError(errorText({.error = NightLightError::Schedule}));
        return;
    }
    applyNightLight({.mode = *mode});
}
void QuickSettingsController::setNightLightTimes(const QString& morning, const QString& evening)
{
    applyNightLight({.mode = NightLight::Mode::Hours,
                     .times = NightLightChange::Times{.morning = QTime::fromString(morning, timeFormat),
                                                      .evening = QTime::fromString(evening, timeFormat)}});
}
void QuickSettingsController::setNightLightLocation(double latitude, double longitude)
{
    applyNightLight({.location = NightLightChange::Location{.latitude = latitude, .longitude = longitude}});
}
void QuickSettingsController::toggleNightLightPause()
{
    setNightLightPaused(!m_cookie);
}
bool QuickSettingsController::setNightLightPaused(bool paused)
{
    if (paused == m_cookie.has_value())
        return true;
    if (!paused) {
        m_nightLight->uninhibit(*std::exchange(m_cookie, std::nullopt));
        setNightError({});
        Q_EMIT changed();
        return true;
    }
    if (!m_nightLight->isAvailable() || !m_nightLight->isEnabled())
        return false;
    // On a schedule the pause ends by itself at the next transition, the way
    // "pause until tomorrow" reads. In manual mode it lasts until resumed.
    m_cookie = m_nightLight->inhibit(m_nightLight->mode() != NightLight::Mode::Constant);
    // The error of a change before would hide the pause.
    setNightError({});
    Q_EMIT changed();
    return true;
}
void QuickSettingsController::refreshNightLight()
{
    m_nightLight->refresh();
}
void QuickSettingsController::setPowerProfile(const QString& profile)
{
    if (!m_power.available || m_powerPending)
        return;
    requestPowerProfile(profile, [this](const std::expected<void, PowerProfileError>& done) {
        if (done)
            return;
        if (done.error() == PowerProfileError::NoProfile)
            setPowerError(PhosphorI18n::tr("This power profile is not available on your device"));
        else if (done.error() == PowerProfileError::Refused)
            setPowerError(PhosphorI18n::tr("Could not change the power profile"));
    });
}
void QuickSettingsController::setPowerError(const QString& error)
{
    if (m_powerError == error)
        return;
    m_powerError = error;
    Q_EMIT changed();
}
void QuickSettingsController::requestPowerProfile(const QString& profile, PowerProfileDone done)
{
    if (!m_power.available) {
        done(std::unexpected(PowerProfileError::Unavailable));
        return;
    }
    if (m_powerPending) {
        done(std::unexpected(PowerProfileError::Busy));
        return;
    }
    if (profile == m_power.profile) {
        setPowerError({});
        done({});
        return;
    }
    if (!m_power.profiles.contains(profile)) {
        done(std::unexpected(PowerProfileError::NoProfile));
        return;
    }
    m_powerPending = true;
    m_powerError.clear();
    Q_EMIT changed();
    const auto epoch = m_powerEpoch;
    auto message = QDBusMessage::createMethodCall(power, powerPath, propertiesInterface, QStringLiteral("Set"));
    message << power << QStringLiteral("ActiveProfile") << QVariant::fromValue(QDBusVariant(profile));
    auto* watcher = new QDBusPendingCallWatcher(m_system.asyncCall(message, kPowerAnswerMs), this);
    // A connection copies what it calls, and the reply of an IPC call cannot be copied.
    auto end = std::make_shared<PowerProfileDone>(std::move(done));
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, epoch, profile, end = std::move(end)] {
        const QDBusPendingReply<> reply = *watcher;
        watcher->deleteLater();
        // The service went away, and a new one can be there.
        if (epoch != m_powerEpoch) {
            (*end)(std::unexpected(PowerProfileError::Unavailable));
            return;
        }
        m_powerPending = false;
        // The service has it, so nobody has to wait for the next read.
        if (!reply.isError())
            m_power.profile = profile;
        Q_EMIT changed();
        refreshPower();
        if (reply.isError())
            (*end)(std::unexpected(PowerProfileError::Refused));
        else
            (*end)({});
    });
}
}
