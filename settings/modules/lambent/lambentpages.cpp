// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lambentpages.h"

#include "appearancefile.h"
#include "lambentsettings.h"
#include "trayapps.h"

#include <PhosphorConfig/Schema.h>
#include <PhosphorShell/SystemStats.h>
#include <PhosphorShellLauncher/AppStripModel.h>
#include <PhosphorShellLauncher/AppsProvider.h>

#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <limits>
#include <utility>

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

/// The app has its desktop file, but is not in the list of the apps, for example on another desktop only.
[[nodiscard]] bool hidesItself(const QString& appId)
{
    const QString file =
        QStandardPaths::locate(QStandardPaths::ApplicationsLocation, appId + QLatin1String(".desktop"));
    if (file.isEmpty()) {
        return false;
    }
    const auto app = PhosphorShellLauncher::DesktopEntry::parse(file, QString());
    // The user removes an app with "Hidden".
    return app && !app->hidden;
}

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
    Section(bar, "barWidgets").appearance({"barLayout"});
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
    Section(dock, "pinned").appearance({"pinnedApps"});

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
        {QStringLiteral("look"), look, {}},
        {QStringLiteral("bar"), bar, QStringLiteral("BarPage.qml")},
        {QStringLiteral("dock"), dock, QStringLiteral("DockPage.qml")},
        {QStringLiteral("notifications"), notifications, {}},
        {QStringLiteral("lock-screen"), lockScreen, QStringLiteral("LockScreenPage.qml")},
        {QStringLiteral("night-light"), nightLight, QStringLiteral("NightLightPage.qml")},
        {QStringLiteral("idle"), idle, {}},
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

BarPageController::BarPageController(const QString& id, LambentSettings& settings, const QList<ConfigEntry>& entries,
                                     TrayApps* apps, std::unique_ptr<PhosphorShell::SystemStats> stats, QObject* parent)
    : LambentPageController(id, settings, entries, parent)
    , m_settings(settings)
    , m_apps(apps)
    , m_stats(std::move(stats))
{
    connect(apps, &TrayApps::changed, this, &BarPageController::refreshTrayApps);
    connect(this, &BarPageController::changed, this, &BarPageController::refreshTrayApps);
    connect(this, &BarPageController::dirtyChanged, this, &BarPageController::refreshTrayApps);
    refreshTrayApps();

    // One reading has the cards. The page shows no usage, so it does not read again.
    connect(m_stats.get(), &PhosphorShell::SystemStats::changed, this, &BarPageController::takeGraphicsCards);
    m_stats->watch(this, true);
}

BarPageController::~BarPageController() = default;

QVariantList BarPageController::trayApps() const
{
    return m_trayApps;
}

QVariantList BarPageController::graphicsCards() const
{
    return m_graphicsCards;
}

void BarPageController::moveWidget(const QString& id, const QString& part, int index)
{
    // The shell has the rule for the groups in a part. A store with no file takes the move.
    const QString key = QStringLiteral("barLayout");
    PhosphorTheme::AppearanceStore store{QString()};
    if (store.setValue(key, values()->value(key)) && store.moveWidget(id, part, index)) {
        m_settings.setValue(SettingsGroup::Appearance, key, store.values().value(key));
    }
}

void BarPageController::refreshTrayApps()
{
    const QStringList order = values()->value(QStringLiteral("trayOrder")).toStringList();
    QStringList keys = order;
    if (isDirty()) {
        // Each row keeps its place.
        for (const QVariant& app : std::as_const(m_trayApps)) {
            keys.append(app.toMap().value(QStringLiteral("key")).toString());
        }
    }
    for (const TrayApps::App& app : m_apps->apps()) {
        keys.append(app.key);
    }
    keys += values()->value(QStringLiteral("trayVisibility")).toMap().keys();
    keys.removeDuplicates();

    QVariantList next;
    for (const QString& key : std::as_const(keys)) {
        const auto app = std::ranges::find(m_apps->apps(), key, &TrayApps::App::key);
        QString text = app == m_apps->apps().end() ? QString() : app->text;
        if (text.isEmpty()) {
            // The key of an app is "id:NAME" or "fallback:TITLE|PATH".
            text = key.section(u':', 1);
            if (key.startsWith(QLatin1String("fallback:")) && !text.startsWith(u'|')) {
                text = text.section(u'|', 0, 0);
            }
        }
        next.append(QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("text"), text}});
    }
    if (next != m_trayApps) {
        m_trayApps = std::move(next);
        Q_EMIT trayAppsChanged();
    }
}

void BarPageController::takeGraphicsCards()
{
    const QVariantList cards = m_stats->snapshot().value(QStringLiteral("gpus")).toList();
    // This is a signal of the stats, so they go later.
    m_stats->disconnect(this);
    m_stats.release()->deleteLater();

    const auto nameOf = [](const QVariant& card) {
        return card.toMap().value(QStringLiteral("name")).toString();
    };
    QVariantList next;
    for (const QVariant& card : cards) {
        const QString id = card.toMap().value(QStringLiteral("id")).toString();
        const QString name = nameOf(card);
        // Two cards can have the same name.
        const bool isOnly = std::ranges::count(cards, name, nameOf) == 1;
        next.append(QVariantMap{{QStringLiteral("id"), id},
                                {QStringLiteral("text"), isOnly ? name : QStringLiteral("%1 (%2)").arg(name, id)}});
    }
    if (next != m_graphicsCards) {
        m_graphicsCards = std::move(next);
        Q_EMIT graphicsCardsChanged();
    }
}

DockPageController::DockPageController(const QString& id, LambentSettings& settings, const QList<ConfigEntry>& entries,
                                       QObject* parent)
    : LambentPageController(id, settings, entries, parent)
    , m_settings(settings)
    , m_strip(new PhosphorShellLauncher::AppStripModel(this))
{
    m_strip->setIncludeSeparators(false);
    // Each step of a slider is a change too.
    connect(this, &DockPageController::changed, this, [this] {
        if (pinnedIds() != m_pins) {
            refreshApps();
        }
    });
    refreshApps();
}

DockPageController::~DockPageController() = default;

QVariantList DockPageController::pinnedApps() const
{
    return m_pinnedApps;
}

QVariantList DockPageController::otherApps() const
{
    return m_otherApps;
}

void DockPageController::loadApps()
{
    if (m_apps) {
        return;
    }
    // The empty query gives each app, in the order of the names.
    m_apps = new PhosphorShellLauncher::AppsProvider(this);
    m_apps->setListOnEmptyQuery(true);
    m_apps->setMaximumResults(std::numeric_limits<int>::max());
    m_strip->setAppsProvider(m_apps);
    connect(m_apps, &PhosphorShellLauncher::AppsProvider::entriesChanged, this, &DockPageController::refreshApps);
}

void DockPageController::pinApp(const QString& id)
{
    setPinnedIds(pinnedIds() << id);
}

void DockPageController::unpinApp(const QString& id)
{
    QStringList ids = pinnedIds();
    ids.removeOne(id);
    setPinnedIds(ids);
}

void DockPageController::movePinnedApp(const QString& id, int to)
{
    QStringList ids = pinnedIds();
    const qsizetype from = ids.indexOf(id);
    if (from >= 0 && to >= 0 && to < ids.size()) {
        ids.move(from, to);
        setPinnedIds(ids);
    }
}

QStringList DockPageController::pinnedIds() const
{
    return values()->value(QStringLiteral("pinnedApps")).toStringList();
}

void DockPageController::setPinnedIds(const QStringList& ids)
{
    // The type of the value in the file is a list of values.
    m_settings.setValue(SettingsGroup::Appearance, QStringLiteral("pinnedApps"),
                        QVariantList(ids.cbegin(), ids.cend()));
}

void DockPageController::refreshApps()
{
    // The limits of the shell for pinnedApps.
    constexpr qsizetype maximumPins = 64;
    constexpr qsizetype maximumIdLength = 128;

    m_pins = pinnedIds();
    const QList<PhosphorRegistry::LauncherResult> installed =
        m_apps ? m_apps->results() : QList<PhosphorRegistry::LauncherResult>();
    QStringList ids = m_pins;
    QSet<QString> installedIds;
    for (const auto& app : installed) {
        ids.append(app.id);
        installedIds.insert(app.id);
    }
    m_strip->setPinnedIds(ids);

    const auto rowOf = [](const QString& id, const QVariantMap& app) {
        return QVariantMap{{QStringLiteral("id"), id},
                           {QStringLiteral("text"), app.value(QStringLiteral("name"))},
                           {QStringLiteral("icon"), app.value(QStringLiteral("iconName"))}};
    };
    QVariantList pinned;
    QSet<QString> pinnedApps;
    for (const QString& pin : std::as_const(m_pins)) {
        const QVariantMap app = m_strip->appById(pin);
        const QString appId = app.value(QStringLiteral("id")).toString();
        pinnedApps.insert(appId);
        QVariantMap row = rowOf(pin, app);
        row.insert(QStringLiteral("installed"),
                   installed.isEmpty() || installedIds.contains(appId) || hidesItself(appId));
        pinned.append(row);
    }
    QVariantList others;
    if (m_pins.size() < maximumPins) {
        for (const auto& app : installed) {
            if (!pinnedApps.contains(app.id) && app.id.size() <= maximumIdLength) {
                others.append(rowOf(app.id, m_strip->appById(app.id)));
            }
        }
    }
    if (pinned != m_pinnedApps) {
        m_pinnedApps = std::move(pinned);
        Q_EMIT pinnedAppsChanged();
    }
    if (others != m_otherApps) {
        m_otherApps = std::move(others);
        Q_EMIT otherAppsChanged();
    }
}

} // namespace Lambent::ControlModule
