// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "TileSwitches.h"

#include "ColorModeController.h"
#include "KeepAwakeController.h"
#include "NotificationController.h"
#include "PhosphorShellI18n.h"
#include "QuickSettingsController.h"
#include "TimedSwitch.h"

#include <QDateTime>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPointer>

#include <expected>
#include <optional>
#include <utility>

Q_LOGGING_CATEGORY(lcTiles, "lambent.tiles")

namespace PhosphorShellApp {

namespace {
const QString kTomorrow = QStringLiteral("tomorrow");
const QString kAlways = QStringLiteral("always");

/// The time that a page shows for a switch with this end. @p minutes is 0 when the user picked no number.
QString choiceOf(const QDateTime& until, int minutes)
{
    if (!until.isValid())
        return kAlways;
    if (minutes > 0)
        return QString::number(minutes);
    // Also after a restart, which keeps only the end.
    return until.toLocalTime().time() == QTime(TimedSwitch::kMorningHour, 0) ? kTomorrow : QString();
}

/// The minutes of @p choice, 0 for no end. Nothing for another text.
std::optional<int> minutesOf(const QString& choice)
{
    if (choice == kAlways)
        return 0;
    bool isNumber = false;
    const int minutes = choice.toInt(&isNumber);
    return isNumber && minutes > 0 ? std::optional(minutes) : std::nullopt;
}

/// Why the settings file at @p path did not take a change, as one short sentence. @p isFaulty is the word of its owner.
QString whyNotSaved(const QString& path, bool isFaulty)
{
    const QFileInfo file(path);
    const QString name = file.fileName();
    if (file.exists() && (!file.isFile() || !file.isReadable()))
        return PhosphorI18n::tr("%1 cannot be read.").arg(name);
    return isFaulty ? PhosphorI18n::tr("%1 has a mistake.").arg(name)
                    : PhosphorI18n::tr("%1 cannot be saved.").arg(name);
}
} // namespace

TileSwitches::TileSwitches(QuickSettingsController& quickSettings, ColorModeController& colorMode,
                           AirplaneController& airplane, NotificationController& notifications,
                           KeepAwakeController& keepAwake, QString appearanceFile, QObject* parent)
    : QObject(parent)
    , m_quickSettings(quickSettings)
    , m_colorMode(colorMode)
    , m_airplane(airplane)
    , m_notifications(notifications)
    , m_keepAwake(keepAwake)
    , m_appearanceFile(std::move(appearanceFile))
{
    // Also for a change from the notification center or from the bar.
    connect(&m_notifications, &NotificationController::doNotDisturbNotSaved, this, [this](const QString& path) {
        tell(PhosphorI18n::tr("Could not save do not disturb"), whyNotSaved(path, false));
    });
    connect(&m_notifications, &NotificationController::doNotDisturbChanged, this,
            &TileSwitches::doNotDisturbChoiceChanged);
    connect(&m_keepAwake, &KeepAwakeController::changed, this, &TileSwitches::keepAwakeChoiceChanged);
    connect(&m_keepAwake, &KeepAwakeController::lost, this, [this] {
        tell(PhosphorI18n::tr("Keep awake is off"), PhosphorI18n::tr("The system refused it."));
    });
    // Queued, so that the change before tells its own refusal first.
    connect(&m_airplane, &AirplaneController::changed, this, &TileSwitches::runWaiting, Qt::QueuedConnection);
}

const QString& TileSwitches::refusal() const
{
    return m_refusal;
}

void TileSwitches::toggleDoNotDisturb()
{
    forgetRefusal();
    m_notifications.setDoNotDisturb(!m_notifications.doNotDisturb());
}

QString TileSwitches::doNotDisturbChoice() const
{
    return choiceOf(m_notifications.doNotDisturbUntil(), m_notifications.doNotDisturbMinutes());
}

QString TileSwitches::keepAwakeChoice() const
{
    return choiceOf(m_keepAwake.until(), m_keepAwake.minutes());
}

void TileSwitches::pickDoNotDisturb(const QString& choice)
{
    const std::optional<int> minutes = minutesOf(choice);
    if (!minutes && choice != kTomorrow)
        return;
    forgetRefusal();
    if (!minutes)
        m_notifications.setDoNotDisturbUntilTomorrow();
    else if (*minutes == 0)
        m_notifications.setDoNotDisturb(true);
    else
        m_notifications.setDoNotDisturbFor(*minutes);
}

void TileSwitches::toggleKeepAwake()
{
    if (m_keepAwake.isOn() || m_keepAwake.isStarting()) {
        forgetRefusal();
        m_keepAwake.turnOff();
        return;
    }
    turnOnKeepAwake(0);
}

void TileSwitches::pickKeepAwake(const QString& choice)
{
    if (const std::optional<int> minutes = minutesOf(choice))
        turnOnKeepAwake(*minutes);
}

void TileSwitches::turnOnKeepAwake(int minutes)
{
    forgetRefusal();
    // The answer can come while the shell ends.
    m_keepAwake.turnOnFor(
        minutes, [self = QPointer(this)](const std::expected<void, KeepAwakeController::Error>& done) {
            if (!self || done || done.error().isCanceled)
                return;
            qCWarning(lcTiles) << "keep awake did not turn on:" << done.error().text;
            self->tell(PhosphorI18n::tr("Could not turn on keep awake"), PhosphorI18n::tr("The system refused it."));
        });
}

void TileSwitches::toggleNightLight()
{
    forgetRefusal();
    const bool enable = !m_quickSettings.nightLightEnabled();
    const auto changed = m_quickSettings.changeNightLight({.enabled = enable});
    if (changed)
        return;
    tell(enable ? PhosphorI18n::tr("Could not turn on the night light")
                : PhosphorI18n::tr("Could not turn off the night light"),
         whyNotSaved(m_quickSettings.nightLightConfig().path(), changed.error().isFileFaulty));
}

void TileSwitches::toggleDarkMode()
{
    forgetRefusal();
    const bool enable = !m_colorMode.effectiveDark();
    if (m_colorMode.setMode(enable ? QStringLiteral("dark") : QStringLiteral("light")))
        return;
    tell(enable ? PhosphorI18n::tr("Could not turn on dark mode") : PhosphorI18n::tr("Could not turn off dark mode"),
         whyNotSaved(m_appearanceFile, m_colorMode.isFileFaulty()));
}

void TileSwitches::toggleAirplaneMode()
{
    if (m_airplane.pending())
        return;
    forgetRefusal();
    const bool enable = !m_airplane.enabled();
    m_airplane.requestAirplaneMode(enable,
                                   tellFailure(enable ? PhosphorI18n::tr("Could not turn on airplane mode")
                                                      : PhosphorI18n::tr("Could not turn off airplane mode")));
}

void TileSwitches::changeRadio(const QString& tileId, bool enable)
{
    if (tileId != QLatin1String("network") && tileId != QLatin1String("bluetooth"))
        return;
    forgetRefusal();
    if (!m_airplane.pending()) {
        requestRadio(tileId, enable);
        return;
    }
    m_waiting.removeIf([&tileId](const RadioChange& change) {
        return change.tileId == tileId;
    });
    m_waiting.append({.tileId = tileId, .enable = enable});
}

void TileSwitches::runWaiting()
{
    if (m_waiting.isEmpty() || m_airplane.pending())
        return;
    const RadioChange next = m_waiting.takeFirst();
    requestRadio(next.tileId, next.enable);
    // A change that ends at once can tell no end.
    if (!m_waiting.isEmpty() && !m_airplane.pending())
        QMetaObject::invokeMethod(this, &TileSwitches::runWaiting, Qt::QueuedConnection);
}

void TileSwitches::requestRadio(const QString& tileId, bool enable)
{
    if (tileId == QLatin1String("network")) {
        m_airplane.requestWifi(enable,
                               tellFailure(enable ? PhosphorI18n::tr("Could not turn on Wi-Fi")
                                                  : PhosphorI18n::tr("Could not turn off Wi-Fi")));
    } else {
        m_airplane.requestBluetooth(enable,
                                    tellFailure(enable ? PhosphorI18n::tr("Could not turn on Bluetooth")
                                                       : PhosphorI18n::tr("Could not turn off Bluetooth")));
    }
}

bool TileSwitches::toggleIcon(const QString& id)
{
    if (id == QLatin1String("wifi"))
        changeRadio(QStringLiteral("network"), !m_airplane.wifiEnabled());
    else if (id == QLatin1String("bluetooth"))
        changeRadio(id, !m_airplane.bluetoothEnabled());
    else if (id == QLatin1String("airplane"))
        toggleAirplaneMode();
    else if (id == QLatin1String("nightlight") && m_quickSettings.nightLightPaused()) {
        forgetRefusal();
        m_quickSettings.toggleNightLightPause();
    } else if (id == QLatin1String("nightlight"))
        toggleNightLight();
    else if (id == QLatin1String("focus"))
        toggleDoNotDisturb();
    else if (id == QLatin1String("awake"))
        toggleKeepAwake();
    else
        return false;
    return true;
}

RadioDone TileSwitches::tellFailure(const QString& title)
{
    // The answer can come while the shell ends.
    return [self = QPointer<TileSwitches>(this), title](const std::expected<void, RadioError>& done) {
        if (!self || done)
            return;
        switch (done.error()) {
        case RadioError::Failed:
            self->tell(title, self->m_airplane.failureReason());
            break;
        case RadioError::HardwareBlocked:
            self->tell(title, PhosphorI18n::tr("A switch on the computer turns it off."));
            break;
        default:
            self->tell(title, PhosphorI18n::tr("The radios of this computer are not available."));
        }
    };
}

void TileSwitches::forgetRefusal()
{
    setRefusal({});
    m_notifications.withdrawRefusal(std::exchange(m_notification, 0));
}

void TileSwitches::setTilesShown(QObject* panel, bool shown)
{
    if (shown) {
        if (m_panels.contains(panel))
            return;
        // The tiles start without the message of an earlier press.
        setRefusal({});
        m_panels.insert(panel);
        connect(panel, &QObject::destroyed, this, [this](QObject* gone) {
            setTilesShown(gone, false);
        });
        return;
    }
    if (!m_panels.remove(panel))
        return;
    disconnect(panel, &QObject::destroyed, this, nullptr);
    if (m_panels.isEmpty())
        setRefusal({});
}

void TileSwitches::tell(const QString& title, const QString& reason)
{
    // Also first, so that a screen reader reads the same text again.
    forgetRefusal();
    if (m_panels.isEmpty()) {
        m_notification = m_notifications.tellRefusal(title, reason);
        return;
    }
    //: A title, and the sentence with the reason: "Could not turn on dark mode. appearance.json has a mistake."
    setRefusal(PhosphorI18n::tr("%1. %2").arg(title, reason));
}

void TileSwitches::setRefusal(const QString& text)
{
    if (m_refusal == text)
        return;
    m_refusal = text;
    Q_EMIT refusalChanged();
}

} // namespace PhosphorShellApp
