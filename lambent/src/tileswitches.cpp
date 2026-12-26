// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "TileSwitches.h"

#include "AirplaneController.h"
#include "ColorModeController.h"
#include "NotificationController.h"
#include "PhosphorShellI18n.h"
#include "QuickSettingsController.h"

#include <QFileInfo>
#include <QPointer>

#include <expected>
#include <utility>

namespace PhosphorShellApp {

namespace {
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
                           AirplaneController& airplane, NotificationController& notifications, QString appearanceFile,
                           QObject* parent)
    : QObject(parent)
    , m_quickSettings(quickSettings)
    , m_colorMode(colorMode)
    , m_airplane(airplane)
    , m_notifications(notifications)
    , m_appearanceFile(std::move(appearanceFile))
{
    // Also for a change from the notification center or from the bar.
    connect(&m_notifications, &NotificationController::doNotDisturbNotSaved, this, [this](const QString& path) {
        tell(PhosphorI18n::tr("Could not save do not disturb"), whyNotSaved(path, false));
    });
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
    // The answer can come while the shell ends.
    const QPointer<TileSwitches> self(this);
    m_airplane.requestAirplaneMode(enable, [self, enable](const std::expected<void, RadioError>& done) {
        if (!self || done)
            return;
        self->tell(enable ? PhosphorI18n::tr("Could not turn on airplane mode")
                          : PhosphorI18n::tr("Could not turn off airplane mode"),
                   done.error() == RadioError::Failed
                       ? self->m_airplane.failureReason()
                       : PhosphorI18n::tr("The radios of this computer are not available."));
    });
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
