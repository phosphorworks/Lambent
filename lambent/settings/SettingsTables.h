// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ConfigFile.h"

#include <QLatin1StringView>

#include <array>

/// The tables of the settings files with plain values: the keys, and the type, the default and the range of each one.
/// The controller of a file and each other program that shows or writes the file use the same table.
namespace PhosphorShellApp {

/// idle.json: the seconds without input before each stage. A time of 0 leaves the stage out.
namespace IdleSettings {

inline constexpr int DefaultAcDimTimeoutSec = 300;
inline constexpr int DefaultAcLockTimeoutSec = 300;
inline constexpr int DefaultAcDpmsTimeoutSec = 600;
inline constexpr int DefaultAcSuspendTimeoutSec = 900;
inline constexpr int DefaultBatteryDimTimeoutSec = 120;
inline constexpr int DefaultBatteryLockTimeoutSec = 300;
inline constexpr int DefaultBatteryDpmsTimeoutSec = 300;
inline constexpr int DefaultBatterySuspendTimeoutSec = 600;
inline constexpr int MaxTimeoutSec = 86400;

inline constexpr std::array Rules{
    ConfigRule{.path = QLatin1StringView("ac.dimTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultAcDimTimeoutSec,
               .maximum = MaxTimeoutSec},
    ConfigRule{.path = QLatin1StringView("ac.lockTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultAcLockTimeoutSec,
               .maximum = MaxTimeoutSec},
    ConfigRule{.path = QLatin1StringView("ac.dpmsTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultAcDpmsTimeoutSec,
               .maximum = MaxTimeoutSec},
    ConfigRule{.path = QLatin1StringView("ac.suspendTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultAcSuspendTimeoutSec,
               .maximum = MaxTimeoutSec},
    ConfigRule{.path = QLatin1StringView("battery.dimTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultBatteryDimTimeoutSec,
               .maximum = MaxTimeoutSec},
    ConfigRule{.path = QLatin1StringView("battery.lockTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultBatteryLockTimeoutSec,
               .maximum = MaxTimeoutSec},
    ConfigRule{.path = QLatin1StringView("battery.dpmsTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultBatteryDpmsTimeoutSec,
               .maximum = MaxTimeoutSec},
    ConfigRule{.path = QLatin1StringView("battery.suspendTimeoutSec"),
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultBatterySuspendTimeoutSec,
               .maximum = MaxTimeoutSec},
};

} // namespace IdleSettings

/// power-policy.json: what happens when the battery is low.
namespace PowerPolicySettings {

inline constexpr int DefaultLowBatteryThresholdPct = 15;
inline constexpr int MinLowBatteryThresholdPct = 2;
inline constexpr int MaxLowBatteryThresholdPct = 50;
inline constexpr int DefaultCriticalBatteryThresholdPct = 5;
inline constexpr int MinCriticalBatteryThresholdPct = 1;
inline constexpr int DefaultCriticalGraceSec = 30;
inline constexpr int MaxCriticalGraceSec = 300;
inline constexpr bool DefaultOverrideSuspendInhibitOnCritical = true;

inline constexpr QLatin1StringView LowBattery("lowBatteryThresholdPct");
inline constexpr QLatin1StringView CriticalBattery("criticalBatteryThresholdPct");
inline constexpr QLatin1StringView CriticalGrace("criticalGraceSec");
inline constexpr QLatin1StringView CriticalAction("criticalAction");
inline constexpr QLatin1StringView OverrideInhibit("overrideSuspendInhibitOnCritical");

/// In the order of PowerPolicyController::CriticalAction.
inline constexpr std::array CriticalActions{QLatin1StringView("suspend"), QLatin1StringView("hibernate"),
                                            QLatin1StringView("ignore")};

inline constexpr std::array Rules{
    ConfigRule{.path = LowBattery,
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultLowBatteryThresholdPct,
               .minimum = MinLowBatteryThresholdPct,
               .maximum = MaxLowBatteryThresholdPct},
    ConfigRule{.path = CriticalBattery,
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultCriticalBatteryThresholdPct,
               .minimum = MinCriticalBatteryThresholdPct,
               .maximum = MaxLowBatteryThresholdPct - 1,
               .below = LowBattery},
    ConfigRule{.path = CriticalGrace,
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultCriticalGraceSec,
               .maximum = MaxCriticalGraceSec},
    ConfigRule{.path = CriticalAction, .kind = ConfigRule::Kind::Choice, .choices = CriticalActions},
    ConfigRule{.path = OverrideInhibit, .fallback = DefaultOverrideSuspendInhibitOnCritical},
};

} // namespace PowerPolicySettings

/// bell.json: the system bell.
namespace BellSettings {

inline constexpr int DefaultMinIntervalMs = 100;
inline constexpr int MaxMinIntervalMs = 60000;
inline constexpr int MaxSoundPathLength = 4096;

inline constexpr QLatin1StringView Enabled("enabled");
inline constexpr QLatin1StringView Audible("audible");
inline constexpr QLatin1StringView Visual("visual");
inline constexpr QLatin1StringView RespectDoNotDisturb("respectDoNotDisturb");
inline constexpr QLatin1StringView SoundPath("soundPath");
inline constexpr QLatin1StringView MinInterval("minIntervalMs");

inline constexpr std::array Rules{
    ConfigRule{.path = Enabled, .fallback = 1},
    ConfigRule{.path = Audible, .fallback = 1},
    ConfigRule{.path = Visual, .fallback = 1},
    ConfigRule{.path = RespectDoNotDisturb, .fallback = 1},
    ConfigRule{.path = SoundPath, .kind = ConfigRule::Kind::Text, .maximum = MaxSoundPathLength},
    ConfigRule{.path = MinInterval,
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultMinIntervalMs,
               .maximum = MaxMinIntervalMs},
};

} // namespace BellSettings

/// nightlight.json: the warm colors of the evening.
namespace NightLightSettings {

inline constexpr int DefaultTemperature = 4500;
inline constexpr int MinTemperature = 1000;
inline constexpr int MaxTemperature = 6500;

inline constexpr QLatin1StringView Enabled("enabled");
inline constexpr QLatin1StringView Schedule("schedule");
inline constexpr QLatin1StringView Temperature("temperature");
inline constexpr QLatin1StringView Evening("evening");
inline constexpr QLatin1StringView Morning("morning");
inline constexpr QLatin1StringView Latitude("latitude");
inline constexpr QLatin1StringView Longitude("longitude");

inline constexpr std::array Schedules{QLatin1StringView("custom"), QLatin1StringView("manual"),
                                      QLatin1StringView("automatic")};

inline constexpr std::array Rules{
    ConfigRule{.path = Enabled},
    ConfigRule{.path = Schedule, .kind = ConfigRule::Kind::Choice, .choices = Schedules},
    ConfigRule{.path = Temperature,
               .kind = ConfigRule::Kind::Integer,
               .fallback = DefaultTemperature,
               .minimum = MinTemperature,
               .maximum = MaxTemperature},
    ConfigRule{.path = Evening, .kind = ConfigRule::Kind::Time, .fallback = 18 * 60},
    ConfigRule{.path = Morning, .kind = ConfigRule::Kind::Time, .fallback = 6 * 60, .unlike = Evening},
    ConfigRule{.path = Latitude, .kind = ConfigRule::Kind::Number, .minimum = -90, .maximum = 90},
    ConfigRule{.path = Longitude, .kind = ConfigRule::Kind::Number, .minimum = -180, .maximum = 180},
};

} // namespace NightLightSettings

/// desktop.json: how the desktop shows its icons.
namespace DesktopSettingsTable {

inline constexpr QLatin1StringView IconSizeKey("iconSize");
inline constexpr QLatin1StringView SortBy("sortBy");
inline constexpr QLatin1StringView ReverseOrder("reverseOrder");
inline constexpr QLatin1StringView FoldersFirst("foldersFirst");
inline constexpr QLatin1StringView ArrangeAutomatically("arrangeAutomatically");
inline constexpr QLatin1StringView AlignToGrid("alignToGrid");
inline constexpr QLatin1StringView LockPlaces("lockPlaces");
inline constexpr QLatin1StringView Previews("previews");
inline constexpr QLatin1StringView ShowTrash("showTrash");
inline constexpr QLatin1StringView ShowIcons("showIcons");

/// In the order of DesktopSettings::IconSize.
inline constexpr std::array IconSizes{QLatin1StringView("small"), QLatin1StringView("medium"),
                                      QLatin1StringView("large")};
/// In the order of DesktopSettings::SortKey.
inline constexpr std::array SortKeys{QLatin1StringView("name"), QLatin1StringView("type"), QLatin1StringView("size"),
                                     QLatin1StringView("date")};

inline constexpr std::array Rules{
    ConfigRule{.path = IconSizeKey, .kind = ConfigRule::Kind::Choice, .fallback = 1, .choices = IconSizes},
    ConfigRule{.path = SortBy, .kind = ConfigRule::Kind::Choice, .choices = SortKeys},
    ConfigRule{.path = ReverseOrder},
    ConfigRule{.path = FoldersFirst, .fallback = 1},
    ConfigRule{.path = ArrangeAutomatically},
    ConfigRule{.path = AlignToGrid, .fallback = 1},
    ConfigRule{.path = LockPlaces},
    ConfigRule{.path = Previews, .fallback = 1},
    ConfigRule{.path = ShowTrash, .fallback = 1},
    ConfigRule{.path = ShowIcons, .fallback = 1},
};

} // namespace DesktopSettingsTable

} // namespace PhosphorShellApp
