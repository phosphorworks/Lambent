// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QSet>
#include <QString>

namespace PhosphorShellApp {

class AirplaneController;
class ColorModeController;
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

public:
    /// @p appearanceFile is the file that keeps the color mode. The controllers must outlive this object.
    TileSwitches(QuickSettingsController& quickSettings, ColorModeController& colorMode, AirplaneController& airplane,
                 NotificationController& notifications, QString appearanceFile, QObject* parent = nullptr);

    [[nodiscard]] const QString& refusal() const;

    Q_INVOKABLE void toggleDoNotDisturb();
    Q_INVOKABLE void toggleNightLight();
    Q_INVOKABLE void toggleDarkMode();
    /// A press while the radios change does nothing: the tile says that they change.
    Q_INVOKABLE void toggleAirplaneMode();
    /// Each monitor can have its own Quick Settings, so @p panel tells which one shows its tiles now. The message goes
    /// when no panel shows them, or when another one starts to.
    Q_INVOKABLE void setTilesShown(QObject* panel, bool shown);

Q_SIGNALS:
    void refusalChanged();

private:
    /// A new press answers the message of the one before, in Quick Settings and as a notification.
    void forgetRefusal();
    void tell(const QString& title, const QString& reason);
    void setRefusal(const QString& text);

    QuickSettingsController& m_quickSettings;
    ColorModeController& m_colorMode;
    AirplaneController& m_airplane;
    NotificationController& m_notifications;
    QString m_appearanceFile;
    /// Only compared, never used as objects.
    QSet<const QObject*> m_panels;
    QString m_refusal;
    /// The notification of the last refusal without tiles.
    uint m_notification = 0;
};

} // namespace PhosphorShellApp
