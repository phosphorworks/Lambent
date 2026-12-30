// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lambentpages.h"

#include "appearancefile.h"
#include "lambentsettings.h"
#include "notificationrules.h"

#include <PhosphorConfig/Schema.h>

namespace Lambent::ControlModule {

using PhosphorControl::ConfigEntry;

namespace {

/// Builds the rows of one section.
class Section
{
public:
    Section(QList<ConfigEntry>& entries, const char* name)
        : m_entries(entries)
        , m_name(QString::fromLatin1(name))
    {
    }

    /// A row whose anchor is not its key.
    Section& row(const char* anchor, QLatin1StringView group, const char* key)
    {
        m_entries.append({QString::fromLatin1(anchor), group, QString::fromLatin1(key), m_name});
        return *this;
    }
    /// Rows of appearance.json. The anchor of each one is its key.
    Section& appearance(std::initializer_list<const char*> keys)
    {
        for (const char* const key : keys) {
            row(key, SettingsGroup::Appearance, key);
        }
        return *this;
    }

private:
    QList<ConfigEntry>& m_entries;
    QString m_name;
};

[[nodiscard]] QList<PageData> makePages()
{
    using namespace SettingsGroup;

    QList<ConfigEntry> look;
    Section(look, "colors")
        .appearance({"palette", "wallpaperScheme", "surfaceTint", "accent", "focusStop", "colorMode",
                     "followSystemColorScheme"});
    Section(look, "surfaces").appearance({"material", "density", "radius", "glow"});
    Section(look, "text").appearance({"uiFont", "textScale"});

    QList<ConfigEntry> bar;
    Section(bar, "barPlace").appearance({"edge", "barInset", "drawerFused"});
    Section(bar, "appIcons").appearance({"trayIcons", "trayLimit", "trayAttention", "trayOrder", "trayVisibility"});
    Section(bar, "statusIcons").appearance({"statusOrder", "statusVisibility", "statusLimit", "statusBatteryPercent"});
    Section(bar, "systemUsage")
        .appearance({"statsStyle", "statsMetrics", "statsGpuId", "statsMemoryUnit", "statsInterval"});
    Section(bar, "mediaPlayer").appearance({"media", "visualizer"});

    QList<ConfigEntry> dock;
    Section(dock, "dock")
        .appearance(
            {"dockEnabled", "dockEdge", "dockIconSize", "dockMagnify", "dockAutoHide", "dockDownloads", "dockTrash"});
    Section(dock, "apps")
        .appearance({"appsScope", "appsGrouping", "appsNames", "appsIndicators", "appsFocusPill", "appsBadges",
                     "appsCounts", "appsLines", "appsLively"});

    QList<ConfigEntry> notifications;
    Section(notifications, "notificationList").appearance({"notificationGrouping", "notificationPreviews"});
    Section(notifications, "bell")
        .row("bellEnabled", Bell, "enabled")
        .row("bellAudible", Bell, "audible")
        .row("bellSoundPath", Bell, "soundPath")
        .row("bellVisual", Bell, "visual")
        .row("bellRespectDoNotDisturb", Bell, "respectDoNotDisturb");

    QList<ConfigEntry> lockScreen;
    Section(lockScreen, "lockScreen").appearance({"lockLayout", "lockMedia", "lockNotifications"});

    QList<ConfigEntry> nightLight;
    Section(nightLight, "nightLight")
        .row("nightLightEnabled", NightLight, "enabled")
        .row("nightLightTemperature", NightLight, "temperature")
        .row("nightLightSchedule", NightLight, "schedule")
        .row("nightLightEvening", NightLight, "evening")
        .row("nightLightMorning", NightLight, "morning")
        .row("nightLightLatitude", NightLight, "latitude")
        .row("nightLightLongitude", NightLight, "longitude");

    QList<ConfigEntry> idle;
    Section(idle, "pluggedIn")
        .row("pluggedInDim", Idle, "ac.dimTimeoutSec")
        .row("pluggedInLock", Idle, "ac.lockTimeoutSec")
        .row("pluggedInScreensOff", Idle, "ac.dpmsTimeoutSec")
        .row("pluggedInSuspend", Idle, "ac.suspendTimeoutSec");
    Section(idle, "onBattery")
        .row("onBatteryDim", Idle, "battery.dimTimeoutSec")
        .row("onBatteryLock", Idle, "battery.lockTimeoutSec")
        .row("onBatteryScreensOff", Idle, "battery.dpmsTimeoutSec")
        .row("onBatterySuspend", Idle, "battery.suspendTimeoutSec");
    Section(idle, "lowBattery")
        .row("lowBatteryLevel", PowerPolicy, "lowBatteryThresholdPct")
        .row("criticalBatteryLevel", PowerPolicy, "criticalBatteryThresholdPct")
        .row("criticalAction", PowerPolicy, "criticalAction")
        .row("criticalDelay", PowerPolicy, "criticalGraceSec")
        .row("overrideSuspendInhibit", PowerPolicy, "overrideSuspendInhibitOnCritical");

    return {
        {QStringLiteral("look"), look, QStringLiteral("LookPage.qml")},
        {QStringLiteral("bar"), bar, QStringLiteral("BarPage.qml")},
        {QStringLiteral("dock"), dock, QStringLiteral("DockPage.qml")},
        {QStringLiteral("notifications"), notifications, QStringLiteral("NotificationsPage.qml")},
        {QStringLiteral("lock-screen"), lockScreen, QStringLiteral("LockScreenPage.qml")},
        {QStringLiteral("night-light"), nightLight, QStringLiteral("NightLightPage.qml")},
        {QStringLiteral("idle"), idle, QStringLiteral("IdlePage.qml")},
    };
}

} // namespace

const QList<PageData>& lambentPages()
{
    static const QList<PageData> pages = makePages();
    return pages;
}

LambentPageController::LambentPageController(const QString& id, LambentSettings& settings,
                                             const QList<ConfigEntry>& entries, QObject* parent)
    : ConfigPageController(id, settings, entries, parent)
    , m_settings(settings)
{
}

QStringList LambentPageController::customized() const
{
    QStringList anchors;
    const PhosphorControl::ConfigKeyList pageKeys = keys();
    const QStringList pageAnchors = this->anchors();
    for (qsizetype i = 0; i < pageKeys.size(); ++i) {
        const auto& [group, key] = pageKeys.at(i);
        if (m_settings.value(group, key) != m_settings.keyDef(group, key)->defaultValue) {
            anchors.append(pageAnchors.at(i));
        }
    }
    return anchors;
}

void LambentPageController::apply()
{
    const auto saved = m_settings.save(keys());
    Q_EMIT applyResult(saved.has_value(), saved ? QString() : saved.error());
}

LookPageController::LookPageController(const QString& id, LambentSettings& settings, const QList<ConfigEntry>& entries,
                                       QObject* parent)
    : LambentPageController(id, settings, entries, parent)
    , m_settings(settings)
{
    connect(&settings.appearance(), &AppearanceFile::paletteStateChanged, this,
            &LookPageController::paletteStateChanged);
}

bool LookPageController::surfaceTintApplies() const
{
    return m_settings.appearance().surfaceTintApplies();
}

bool LookPageController::hasOwnPalette() const
{
    return m_settings.appearance().hasOwnPalette();
}

NotificationsPageController::NotificationsPageController(const QString& id, LambentSettings& settings,
                                                         const QList<ConfigEntry>& entries, NotificationRules* rules,
                                                         QObject* parent)
    : LambentPageController(id, settings, entries, parent)
    , m_rules(rules)
{
}

NotificationRules* NotificationsPageController::rules() const
{
    return m_rules;
}

} // namespace Lambent::ControlModule
