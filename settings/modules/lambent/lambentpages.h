// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "notificationrules.h"

#include <PhosphorControl/ConfigPageController.h>

#include <QList>
#include <QString>
#include <QStringList>

namespace Lambent::ControlModule {

class LambentSettings;

/// One page of the module. Its ID is the one in lambent-module.json.
struct PageData
{
    QString id;
    /// The settings of the page, with the anchor and the section of each one.
    QList<PhosphorControl::ConfigEntry> entries;
    /// The file of the page in the QML module.
    QString qmlFile;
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

/// The page "Notifications".
class NotificationsPageController final : public LambentPageController
{
    Q_OBJECT
    /// The rules of the apps. They are a staging domain of their own, which the page has beside its settings.
    Q_PROPERTY(Lambent::ControlModule::NotificationRules* rules READ rules CONSTANT)

public:
    NotificationsPageController(const QString& id, LambentSettings& settings,
                                const QList<PhosphorControl::ConfigEntry>& entries, NotificationRules* rules,
                                QObject* parent = nullptr);

    [[nodiscard]] NotificationRules* rules() const;

private:
    NotificationRules* m_rules;
};

} // namespace Lambent::ControlModule
