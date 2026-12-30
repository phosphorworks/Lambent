// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "appearancefile.h"

#include "filenotice.h"

#include <PhosphorFsLoader/SettingsFile.h>
#include <PhosphorTheme/ShellPalette.h>

#include <QFileInfo>

#include <optional>

namespace Lambent::ControlModule {

using PhosphorConfig::KeyDef;
using PhosphorTheme::AppearanceStore;
using PhosphorTheme::ShellPalette;

namespace {

struct Range
{
    int minimum = 0;
    int maximum = 0;
};

/// A setting with a row. AppearanceStore has its default and checks its values. The test of this class compares the
/// ranges and the choices here with the ones of AppearanceStore.
struct Row
{
    const char* key;
    std::optional<Range> range = {};
    QStringList choices = {};
};

[[nodiscard]] QStringList palettes()
{
    return QStringList{QStringLiteral("spectrum"), QStringLiteral("ember")} + ShellPalette::includedPalettes()
        + QStringList{QStringLiteral("wallpaper"), QStringLiteral("library")};
}

[[nodiscard]] QStringList choicesOf(const char* names)
{
    return QString::fromLatin1(names).split(QLatin1Char(' '));
}

[[nodiscard]] QList<Row> rows()
{
    return {
        // Look
        {.key = "palette", .choices = palettes()},
        {.key = "wallpaperScheme", .choices = AppearanceStore::wallpaperSchemes()},
        {.key = "surfaceTint", .choices = AppearanceStore::surfaceTints()},
        {.key = "accent", .choices = ShellPalette::accentNames()},
        {.key = "focusStop", .range = Range{-1, 3}},
        {.key = "colorMode", .choices = choicesOf("dark light")},
        {.key = "followSystemColorScheme"},
        {.key = "material", .choices = choicesOf("glass solid")},
        {.key = "density", .choices = choicesOf("comfortable compact")},
        {.key = "radius", .range = Range{4, 30}},
        {.key = "glow"},
        {.key = "uiFont"},
        {.key = "textScale", .range = Range{90, 115}},
        // Bar
        {.key = "barLayout"},
        {.key = "edge", .choices = choicesOf("top bottom")},
        {.key = "barInset", .range = Range{6, 30}},
        {.key = "drawerFused"},
        {.key = "trayIcons", .choices = choicesOf("symbolic color")},
        {.key = "trayLimit", .range = Range{0, 4}},
        {.key = "trayAttention"},
        {.key = "trayOrder"},
        {.key = "trayVisibility"},
        {.key = "statusOrder"},
        {.key = "statusVisibility"},
        {.key = "statusLimit", .range = Range{2, 6}},
        {.key = "statusBatteryPercent"},
        {.key = "statsStyle", .choices = choicesOf("numbers meters traces")},
        {.key = "statsMetrics"},
        {.key = "statsGpuId"},
        {.key = "statsMemoryUnit", .choices = choicesOf("percent used")},
        {.key = "statsInterval", .range = Range{1, 10}},
        {.key = "media"},
        {.key = "visualizer", .choices = choicesOf("bars ribbon halo off")},
        // Dock and apps
        {.key = "dockEnabled"},
        {.key = "dockEdge", .choices = choicesOf("bottom top left right")},
        {.key = "dockIconSize", .range = Range{32, 64}},
        {.key = "dockMagnify", .range = Range{100, 200}},
        {.key = "dockAutoHide", .choices = choicesOf("never dodge always")},
        {.key = "dockDownloads"},
        {.key = "dockTrash"},
        {.key = "appsScope", .choices = choicesOf("all workspace")},
        {.key = "appsGrouping", .choices = choicesOf("app window")},
        {.key = "appsNames"},
        {.key = "appsIndicators"},
        {.key = "appsFocusPill"},
        {.key = "appsBadges"},
        {.key = "appsCounts"},
        {.key = "appsLines"},
        {.key = "appsLively"},
        {.key = "pinnedApps"},
        // Notifications
        {.key = "notificationGrouping", .choices = choicesOf("app time")},
        {.key = "notificationPreviews"},
        // Lock screen
        {.key = "lockLayout", .choices = choicesOf("centered split")},
        {.key = "lockMedia"},
        {.key = "lockNotifications"},
    };
}

[[nodiscard]] KeyDef keyDefOf(const Row& row)
{
    const QString key = QString::fromLatin1(row.key);
    const QVariant fallback = AppearanceStore::defaults().value(key);
    KeyDef def{.key = key, .defaultValue = fallback, .expectedType = QMetaType::Type(fallback.typeId())};
    if (row.range) {
        def.validator = PhosphorConfig::clampIntOrDefault(row.range->minimum, row.range->maximum, fallback.toInt());
    }
    for (const QString& choice : row.choices) {
        def.choices.append({.value = choice, .token = choice});
    }
    return def;
}

/// True when the shell can use each value of the file.
[[nodiscard]] bool isClean(const QString& path)
{
    if (!QFileInfo::exists(path)) {
        return true;
    }
    const auto root = PhosphorFsLoader::readSettingsFile(path);
    const QJsonValue settings = root ? root->value(QLatin1String("settings")) : QJsonValue();
    if (!settings.isObject() || root->value(QLatin1String("version")).toInt() != 1) {
        return false;
    }
    QStringList dropped;
    (void)AppearanceStore::sanitize(AppearanceStore::upgrade(settings.toObject().toVariantMap()), &dropped);
    return dropped.isEmpty();
}

} // namespace

AppearanceFile::AppearanceFile(const QString& path, QObject* parent)
    : StagedFile(parent)
    , m_store(path)
    , m_draft(QString())
    , m_notice(new FileNotice(
          path,
          [path] {
              return isClean(path);
          },
          this))
{
    QList<KeyDef> keys;
    for (const Row& row : rows()) {
        keys.append(keyDefOf(row));
    }
    init(std::move(keys));
    connect(&m_draft, &AppearanceStore::changed, this, &AppearanceFile::refreshPaletteState);
    connect(&m_draft, &AppearanceStore::surfaceTintAppliesChanged, this, &AppearanceFile::refreshPaletteState);
    refreshPaletteState();
    connect(&m_store, &AppearanceStore::changed, this, &AppearanceFile::takeSaved);
    connect(&m_store, &AppearanceStore::fileMistake, m_notice, &FileNotice::tell);
    m_store.followFile();
}

AppearanceFile::~AppearanceFile() = default;

PhosphorControl::Notice* AppearanceFile::notice() const
{
    return m_notice;
}

bool AppearanceFile::surfaceTintApplies() const
{
    return m_surfaceTintApplies;
}

bool AppearanceFile::hasOwnPalette() const
{
    return m_hasOwnPalette;
}

void AppearanceFile::refreshPaletteState()
{
    const bool tint = m_draft.surfaceTintApplies();
    const bool own = !m_draft.values().value(QStringLiteral("libraryPalette")).toMap().isEmpty();
    if (tint != m_surfaceTintApplies || own != m_hasOwnPalette) {
        m_surfaceTintApplies = tint;
        m_hasOwnPalette = own;
        Q_EMIT paletteStateChanged();
    }
}

QVariantMap AppearanceFile::saved() const
{
    return m_store.values();
}

QVariantMap AppearanceFile::draft() const
{
    return m_draft.values();
}

bool AppearanceFile::edit(const Edit& values)
{
    // No setting here depends on a second one, so each value can go alone.
    bool isTaken = false;
    for (const auto& [key, value] : values) {
        isTaken = editOne(key, value) || isTaken;
    }
    return isTaken;
}

bool AppearanceFile::editOne(const QString& key, const QVariant& value)
{
    if (key != QLatin1String("palette")) {
        // A color mode also ends the one of the system.
        return m_draft.setValue(key, value);
    }
    // Some palettes also set the color mode that they are made for, as in Appearance.
    const QString palette = value.toString();
    if (palette == m_draft.values().value(key)) {
        return true;
    }
    if (palette == QLatin1String("wallpaper")) {
        return m_draft.choosePaletteSource(palette);
    }
    if (palette == QLatin1String("library")) {
        return m_draft.choosePaletteSource(QStringLiteral("custom"));
    }
    return m_draft.choosePalette(palette);
}

void AppearanceFile::resetDraft()
{
    (void)m_draft.setValues(m_store.values());
}

std::expected<void, QString> AppearanceFile::write(const QStringList&)
{
    const QVariantMap before = m_store.values();
    QVariantMap next = m_draft.values();
    if (next.value(QStringLiteral("palette")) == before.value(QStringLiteral("palette"))) {
        // The user tried a palette and went back, so the shell does not remember it.
        for (const QString& memory : {QStringLiteral("includedPalette"), QStringLiteral("paletteBeforeWallpaper")}) {
            next.insert(memory, before.value(memory));
        }
    }
    if (!m_store.setValues(next)) {
        return std::unexpected(m_store.error());
    }
    return {};
}

} // namespace Lambent::ControlModule
