// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ConfigFile.h"
#include "SettingsTables.h"

#include <PhosphorServiceNightLight/NightLight.h>

#include <QDBusConnection>
#include <QObject>
#include <QStringList>
#include <QTime>
#include <QVariantMap>

#include <expected>
#include <functional>
#include <memory>
#include <optional>

namespace PhosphorShellApp {

/// The settings of the night light that a change sets. The others stay as they
/// are, in the program and in the file.
struct NightLightChange
{
    struct Times
    {
        QTime morning;
        QTime evening;
    };
    struct Location
    {
        double latitude = 0;
        double longitude = 0;
    };
    std::optional<bool> enabled = {};
    std::optional<PhosphorServiceNightLight::NightLight::Mode> mode = {};
    std::optional<int> temperature = {};
    std::optional<Times> times = {};
    std::optional<Location> location = {};
};

enum class NightLightError {
    Temperature,
    Schedule,
    Times,
    Location,
    NotSaved,
};

/// Why a change of the night light did not go into the file.
struct NightLightRefusal
{
    NightLightError error = NightLightError::NotSaved;
    /// The name of the file and its mistake, or what stopped the write. Only with NotSaved.
    QString reason = {};
    /// The file has a mistake that only the user can remove.
    bool isFileFaulty = false;
};

enum class PowerProfileError {
    /// The power profile service is not there, or it went away.
    Unavailable,
    NoProfile,
    /// Another change waits for its answer.
    Busy,
    /// The service refused the change, or gave no answer.
    Refused,
};

// Process-owned live controls: the night light and the power profile.
//
// The night light is phosphor-service-nightlight's NightLight, which warms the
// outputs through wlr-gamma-control on any compositor that offers it. The
// library keeps no settings, so this controller takes the user's from
// ~/.config/phosphor-works/lambent/nightlight.json, also after an edit while
// the shell runs, and saves what the user changes. The power profile is
// power-profiles-daemon's, read and written over the system bus; reads never
// change it.
class QuickSettingsController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool nightLightAvailable READ nightLightAvailable NOTIFY changed)
    Q_PROPERTY(bool nightLightEnabled READ nightLightEnabled NOTIFY changed)
    Q_PROPERTY(bool nightLightRunning READ nightLightRunning NOTIFY changed)
    Q_PROPERTY(bool nightLightInhibited READ nightLightInhibited NOTIFY changed)
    Q_PROPERTY(bool nightLightPaused READ nightLightPaused NOTIFY changed)
    Q_PROPERTY(bool nightLightScheduleAvailable READ nightLightScheduleAvailable CONSTANT)
    Q_PROPERTY(int nightLightTemperature READ nightLightTemperature NOTIFY changed)
    Q_PROPERTY(QString nightLightSchedule READ nightLightSchedule NOTIFY changed)
    Q_PROPERTY(QString nightLightMorning READ nightLightMorning NOTIFY changed)
    Q_PROPERTY(QString nightLightEvening READ nightLightEvening NOTIFY changed)
    Q_PROPERTY(bool nightLightPending READ nightLightPending CONSTANT)
    Q_PROPERTY(bool nightLightNeedsLocation READ nightLightNeedsLocation NOTIFY changed)
    Q_PROPERTY(QString nightLightError READ nightLightError NOTIFY changed)
    Q_PROPERTY(bool powerAvailable READ powerAvailable NOTIFY changed)
    Q_PROPERTY(QString powerProfile READ powerProfile NOTIFY changed)
    Q_PROPERTY(QStringList powerProfiles READ powerProfiles NOTIFY changed)
    Q_PROPERTY(QString performanceDegraded READ performanceDegraded NOTIFY changed)
    Q_PROPERTY(bool powerPending READ powerPending NOTIFY changed)
    Q_PROPERTY(QString powerError READ powerError NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    static constexpr int kMinTemperature = NightLightSettings::MinTemperature;
    static constexpr int kMaxTemperature = NightLightSettings::MaxTemperature;
    /// The time that the power profile service has for its answer.
    static constexpr int kPowerAnswerMs = 10000;

    explicit QuickSettingsController(QObject* parent = nullptr);
    /// @p nightLight is the night light to drive (tests give one a fake gamma
    /// backend and clock); @p nightLightConfig the JSON file its settings are
    /// loaded from and saved to.
    QuickSettingsController(QDBusConnection system, std::unique_ptr<PhosphorServiceNightLight::NightLight> nightLight,
                            QString nightLightConfig, QObject* parent = nullptr);
    ~QuickSettingsController() override;

    [[nodiscard]] bool nightLightAvailable() const;
    [[nodiscard]] bool nightLightEnabled() const;
    [[nodiscard]] bool nightLightRunning() const;
    [[nodiscard]] bool nightLightInhibited() const;
    [[nodiscard]] bool nightLightPaused() const
    {
        return m_cookie.has_value();
    }
    /// Every schedule runs in the library, so all three can always be chosen.
    /// Read by Phosphor.Bar's NightLightPanel.
    [[nodiscard]] bool nightLightScheduleAvailable() const
    {
        return true;
    }
    [[nodiscard]] int nightLightTemperature() const;
    /// "manual", "custom" or "automatic": the Constant, Hours and Location
    /// schedules.
    [[nodiscard]] QString nightLightSchedule() const;
    [[nodiscard]] QString nightLightMorning() const;
    [[nodiscard]] QString nightLightEvening() const;
    /// The library applies a change at once, so no request is ever in flight.
    /// Read by Phosphor.Bar's NightLightPanel.
    [[nodiscard]] bool nightLightPending() const
    {
        return false;
    }
    /// The automatic schedule follows sunset and sunrise, which needs a
    /// location. Without one the night light stays at day color.
    [[nodiscard]] bool nightLightNeedsLocation() const;
    [[nodiscard]] QString nightLightError() const
    {
        return m_nightError;
    }
    [[nodiscard]] bool powerAvailable() const
    {
        return m_power.available;
    }
    [[nodiscard]] QString powerProfile() const
    {
        return m_power.profile;
    }
    [[nodiscard]] QStringList powerProfiles() const
    {
        return m_power.profiles;
    }
    [[nodiscard]] QString performanceDegraded() const
    {
        return m_power.degraded;
    }
    [[nodiscard]] bool powerPending() const
    {
        return m_powerPending;
    }
    [[nodiscard]] QString powerError() const
    {
        return m_powerError;
    }
    [[nodiscard]] QString error() const
    {
        return m_nightError;
    }
    [[nodiscard]] bool nightLightHasLocation() const;
    /// Saves the change, and then uses it. An error changes nothing.
    [[nodiscard]] std::expected<void, NightLightRefusal> changeNightLight(const NightLightChange& change);
    [[nodiscard]] static QString errorText(const NightLightRefusal& refusal);
    /// The settings file of the night light.
    [[nodiscard]] ConfigFile& nightLightConfig()
    {
        return m_nightConfig;
    }
    [[nodiscard]] static std::optional<PhosphorServiceNightLight::NightLight::Mode> scheduleMode(const QString& name);
    /// False: the night light is off or not available, so there is nothing to
    /// pause.
    bool setNightLightPaused(bool paused);
    using PowerProfileDone = std::move_only_function<void(std::expected<void, PowerProfileError>)>;
    /// Calls @p done one time, when the service has the profile or with the
    /// reason that it does not.
    void requestPowerProfile(const QString& profile, PowerProfileDone done);
    Q_INVOKABLE void toggleNightLight();
    Q_INVOKABLE void setNightLightEnabled(bool enabled);
    Q_INVOKABLE void setNightLightTemperature(int temperature);
    Q_INVOKABLE void setNightLightSchedule(const QString& schedule);
    Q_INVOKABLE void setNightLightTimes(const QString& morning, const QString& evening);
    /// The location the automatic schedule computes sunset and sunrise for,
    /// degrees north and east.
    Q_INVOKABLE void setNightLightLocation(double latitude, double longitude);
    Q_INVOKABLE void toggleNightLightPause();
    Q_INVOKABLE void refreshNightLight();
    Q_INVOKABLE void refreshPower();
    Q_INVOKABLE void setPowerProfile(const QString& profile);
Q_SIGNALS:
    void changed();
private Q_SLOTS:
    void propertiesChanged(const QString& interface, const QVariantMap& values, const QStringList& invalidated);

private:
    struct PowerState
    {
        bool available = false;
        QString profile;
        QStringList profiles;
        QString degraded;
        bool operator==(const PowerState&) const = default;
    };
    /// Gives the settings of the file to the night light.
    void applyNightConfig();
    [[nodiscard]] std::expected<void, NightLightRefusal> saveNightConfig(const NightLightChange& change);
    /// The change of a panel, which shows the error.
    void applyNightLight(const NightLightChange& change);
    void setNightError(const QString& error);
    QDBusConnection m_system;
    std::unique_ptr<PhosphorServiceNightLight::NightLight> m_nightLight;
    ConfigFile m_nightConfig;
    PowerState m_power;
    QString m_nightError;
    // Only of a change that the user made here: the caller of a command gets
    // its error as the answer.
    void setPowerError(const QString& error);
    QString m_powerError;
    bool m_powerPending = false;
    quint64 m_powerEpoch = 0;
    quint64 m_powerRead = 0;
    std::optional<uint> m_cookie;
};
}
