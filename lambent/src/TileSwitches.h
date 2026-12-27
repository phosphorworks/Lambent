// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AirplaneController.h"

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

namespace PhosphorShellApp {

class ColorModeController;
class KeepAwakeController;
class NotificationController;
class QuickSettingsController;

/// The switches on the first page of Quick Settings, and the message when one of them is refused.
///
/// Quick Settings shows the message next to its tiles. When no tiles show, for example because the answer of the radios
/// came late, a notification tells it.
class TileSwitches final : public QObject
{
    Q_OBJECT
    /// The message for the page with the tiles, or an empty text.
    Q_PROPERTY(QString refusal READ refusal NOTIFY refusalChanged)
    /// The time of each switch that can end by itself: "30", "60" or another number of minutes, "tomorrow", "always"
    /// for no end, or an empty text when only the end is known.
    Q_PROPERTY(QString doNotDisturbChoice READ doNotDisturbChoice NOTIFY doNotDisturbChoiceChanged)
    Q_PROPERTY(QString keepAwakeChoice READ keepAwakeChoice NOTIFY keepAwakeChoiceChanged)

public:
    /// @p appearanceFile is the file that keeps the color mode. The controllers must outlive this object.
    TileSwitches(QuickSettingsController& quickSettings, ColorModeController& colorMode, AirplaneController& airplane,
                 NotificationController& notifications, KeepAwakeController& keepAwake, QString appearanceFile,
                 QObject* parent = nullptr);

    [[nodiscard]] const QString& refusal() const;
    [[nodiscard]] QString doNotDisturbChoice() const;
    [[nodiscard]] QString keepAwakeChoice() const;

    Q_INVOKABLE void toggleDoNotDisturb();
    /// Turns do not disturb on for a time of the list above.
    Q_INVOKABLE void pickDoNotDisturb(const QString& choice);
    /// Turns keep awake off, or on with no end. A press while it waits for Phosphor turns it off.
    Q_INVOKABLE void toggleKeepAwake();
    /// Turns keep awake on for a time of the list above. It has no "tomorrow".
    Q_INVOKABLE void pickKeepAwake(const QString& choice);
    Q_INVOKABLE void toggleNightLight();
    Q_INVOKABLE void toggleDarkMode();
    /// A press while the radios change does nothing: the tile says that they change.
    Q_INVOKABLE void toggleAirplaneMode();
    /// Turns the radio of the tile "network" or "bluetooth" on or off. The tile does not do it itself, because its
    /// answer is lost when the panel closes. A press while the radios change runs after that change.
    Q_INVOKABLE void changeRadio(const QString& tileId, bool enable);
    /// A press on the icon of the bar with this ID. Returns false for an icon that has no switch here.
    bool toggleIcon(const QString& id);
    /// Each monitor can have its own Quick Settings, so @p panel tells which one shows its tiles now. The message goes
    /// when no panel shows them, or when another one starts to.
    Q_INVOKABLE void setTilesShown(QObject* panel, bool shown);

Q_SIGNALS:
    void refusalChanged();
    void doNotDisturbChoiceChanged();
    void keepAwakeChoiceChanged();

private:
    /// A new press answers the message of the one before, in Quick Settings and as a notification.
    void forgetRefusal();
    void tell(const QString& title, const QString& reason);
    /// Tells @p title when the radios refuse the change.
    [[nodiscard]] RadioDone tellFailure(const QString& title);
    void setRefusal(const QString& text);
    void turnOnKeepAwake(int minutes);
    /// Asks for the change of a radio tile, and says nothing about the messages of before.
    void requestRadio(const QString& tileId, bool enable);
    /// Runs the first radio change that waits.
    void runWaiting();

    QuickSettingsController& m_quickSettings;
    ColorModeController& m_colorMode;
    AirplaneController& m_airplane;
    NotificationController& m_notifications;
    KeepAwakeController& m_keepAwake;
    QString m_appearanceFile;
    /// Only compared, never used as objects.
    QSet<const QObject*> m_panels;
    QString m_refusal;
    struct RadioChange
    {
        QString tileId;
        bool enable = false;
    };
    /// The changes that wait for the end of another one, at most one for each tile.
    QList<RadioChange> m_waiting;
    /// The notification of the last refusal without tiles.
    uint m_notification = 0;
};

} // namespace PhosphorShellApp
