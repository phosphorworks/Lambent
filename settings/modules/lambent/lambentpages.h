// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorControl/ConfigPageController.h>

#include <QList>
#include <QString>
#include <QStringList>

#include <memory>

namespace PhosphorShell {
class SystemStats;
}

namespace PhosphorServiceUPower {
class UPowerHost;
}

namespace Lambent::ControlModule {

class InstalledApps;
class LambentSettings;
class TrayApps;

/// One page of the module, or one part that it adds to a page of another module. Its ID is the one in
/// lambent-module.json.
struct PageData
{
    QString id;
    /// The settings of the page, with the anchor and the section of each one.
    QList<PhosphorControl::ConfigEntry> entries;
    /// The file of the page in the QML module. It is empty for a page that the module does not have yet.
    QString qmlFile;
    /// The place on the page of the other module. It is empty for a page of this module.
    QString slot = {};
};

/// All pages, in the order of the sidebar.
[[nodiscard]] const QList<PageData>& lambentPages();

/// A page of Lambent. A page binds `values`, and asks meta() for the ranges and the choices.
class LambentPageController : public PhosphorControl::ConfigPageController
{
    Q_OBJECT
    /// The anchors of the settings that do not have their default, for the reset button of a row.
    Q_PROPERTY(QStringList customized READ customized NOTIFY changed)

public:
    LambentPageController(const QString& id, LambentSettings& settings,
                          const QList<PhosphorControl::ConfigEntry>& entries, QObject* parent = nullptr);

    [[nodiscard]] QStringList customized() const;

    void apply() override;

private:
    LambentSettings& m_settings;
};

/// The page "Look".
class LookPageController final : public LambentPageController
{
    Q_OBJECT
    /// The setting for the surface tint has an effect with this palette.
    Q_PROPERTY(bool surfaceTintApplies READ surfaceTintApplies NOTIFY paletteStateChanged)
    /// The user made a palette in Appearance, so the palette "library" is a choice.
    Q_PROPERTY(bool hasOwnPalette READ hasOwnPalette NOTIFY paletteStateChanged)

public:
    LookPageController(const QString& id, LambentSettings& settings, const QList<PhosphorControl::ConfigEntry>& entries,
                       QObject* parent = nullptr);

    [[nodiscard]] bool surfaceTintApplies() const;
    [[nodiscard]] bool hasOwnPalette() const;

Q_SIGNALS:
    void paletteStateChanged();

private:
    LambentSettings& m_settings;
};

/// The page "Bar".
class BarPageController final : public LambentPageController
{
    Q_OBJECT
    /// The apps of the tray, each { key, text }: the order of the user first, then the other ones that run. An app that
    /// the settings name is there too while it does not run. An app stays while the page has a change to apply, so that
    /// its row does not go away under the user.
    Q_PROPERTY(QVariantList trayApps READ trayApps NOTIFY trayAppsChanged)
    /// Each { id, text }. It is empty until the first look at the computer.
    Q_PROPERTY(QVariantList graphicsCards READ graphicsCards NOTIFY graphicsCardsChanged)

public:
    /// The page uses @p apps as long as it lives, but not in its destructor. It takes one reading of @p stats and then
    /// lets it go, because an open reading can keep a graphics card awake.
    BarPageController(const QString& id, LambentSettings& settings, const QList<PhosphorControl::ConfigEntry>& entries,
                      TrayApps* apps, std::unique_ptr<PhosphorShell::SystemStats> stats, QObject* parent = nullptr);
    ~BarPageController() override;

    [[nodiscard]] QVariantList trayApps() const;
    [[nodiscard]] QVariantList graphicsCards() const;
    /// Puts the widget @p id in a part of the bar, "left", "center" or "right". It goes before the one that is at
    /// @p index there without it, and -1 is the end. With no part the bar does not have the widget any more.
    Q_INVOKABLE void moveWidget(const QString& id, const QString& part, int index);

Q_SIGNALS:
    void trayAppsChanged();
    void graphicsCardsChanged();

private:
    void refreshTrayApps();
    void takeGraphicsCards();

    LambentSettings& m_settings;
    TrayApps* m_apps;
    std::unique_ptr<PhosphorShell::SystemStats> m_stats;
    QVariantList m_trayApps;
    QVariantList m_graphicsCards;
};

/// The page "Dock and apps".
class DockPageController final : public LambentPageController
{
    Q_OBJECT
    /// The pinned apps in their order, each { id, text, icon, installed }. The ID is the one in the file.
    Q_PROPERTY(QVariantList pinnedApps READ pinnedApps NOTIFY pinnedAppsChanged)
    /// The apps that the user can pin, in the order of their names, each { id, text, icon }. It is empty until
    /// loadApps() gave the apps, and when the file can have no more pins.
    Q_PROPERTY(QVariantList otherApps READ otherApps NOTIFY otherAppsChanged)

public:
    DockPageController(const QString& id, LambentSettings& settings, const QList<PhosphorControl::ConfigEntry>& entries,
                       QObject* parent = nullptr);

    [[nodiscard]] QVariantList pinnedApps() const;
    [[nodiscard]] QVariantList otherApps() const;
    /// Reads the installed apps and follows them. The page calls it, so that a closed page reads no files.
    Q_INVOKABLE void loadApps();
    Q_INVOKABLE void pinApp(const QString& id);
    Q_INVOKABLE void unpinApp(const QString& id);
    /// Puts a pinned app at the position @p to.
    Q_INVOKABLE void movePinnedApp(const QString& id, int to);

Q_SIGNALS:
    void pinnedAppsChanged();
    void otherAppsChanged();

private:
    [[nodiscard]] QStringList pinnedIds() const;
    void setPinnedIds(const QStringList& ids);
    void refreshApps();

    LambentSettings& m_settings;
    InstalledApps* m_apps;
    /// The IDs that the lists below are for.
    QStringList m_pins;
    QVariantList m_pinnedApps;
    QVariantList m_otherApps;
};

/// The section "When idle" and the tab "Battery".
class IdlePageController final : public LambentPageController
{
    Q_OBJECT
    /// False when UPower tells that the computer has no battery. True until its first answer, so that no setting
    /// hides without a reason.
    Q_PROPERTY(bool hasBattery READ hasBattery NOTIFY hasBatteryChanged)

public:
    /// The page uses @p power as long as it lives, but not in its destructor.
    IdlePageController(const QString& id, LambentSettings& settings, const QList<PhosphorControl::ConfigEntry>& entries,
                       PhosphorServiceUPower::UPowerHost* power, QObject* parent = nullptr);

    [[nodiscard]] bool hasBattery() const;

Q_SIGNALS:
    void hasBatteryChanged();

private:
    void refreshBattery();

    PhosphorServiceUPower::UPowerHost* m_power;
    bool m_hasBattery = true;
};

} // namespace Lambent::ControlModule
