// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellScene.h"

#include <PhosphorIpc/IpcAccess.h>
#include <PhosphorIpc/IpcCallContext.h>

#include <QDateTime>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QMetaMethod>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariant>

#include <functional>
#include <optional>
#include <utility>

namespace PhosphorIpc {
class IpcRouter;
}
namespace PhosphorLayer {
class IScreenProvider;
}
namespace PhosphorServiceBrightness {
class BrightnessHost;
}
namespace PhosphorServiceMpris {
class MprisHost;
}
namespace PhosphorPopout {
class PopoutController;
}
namespace PhosphorShellNotifications {
class NotificationRulesModel;
}
namespace PhosphorShellPicker {
class AppearanceLibrary;
}
namespace PhosphorTheme {
class AppearanceStore;
}

namespace PhosphorShellApp {

class AirplaneController;
class AppearanceIpcTarget;
class AppearanceTemplateFanout;
class AudioControl;
class BarController;
class ColorModeController;
class DesktopSettings;
class FileChooserPortal;
class GlobalShortcutsPortal;
class IdleController;
class IdleHolds;
class KeepAwakeController;
class LauncherController;
class NotificationController;
class OsdController;
class PhosphorLiveController;
class PickerController;
class PortalDesktopHost;
class PowerPolicyController;
class QuickSettingsController;
class SessionEnd;
class SessionPower;
class StatusIconsController;
class SystemBellController;

/// The objects of the process that the IPC targets drive. All of them must
/// outlive the targets.
struct ShellIpcContext
{
    ShellScene* scene = nullptr;
    PhosphorLayer::IScreenProvider* screens = nullptr;
    PhosphorPopout::PopoutController* popouts = nullptr;
    BarController* bar = nullptr;
    OsdController* osd = nullptr;
    AudioControl* audio = nullptr;
    PhosphorServiceMpris::MprisHost* media = nullptr;
    /// Null when the system has no backlight service.
    PhosphorServiceBrightness::BrightnessHost* brightness = nullptr;
    PickerController* picker = nullptr;
    LauncherController* launcher = nullptr;
    NotificationController* notifications = nullptr;
    PhosphorShellNotifications::NotificationRulesModel* notificationRules = nullptr;
    ColorModeController* colorMode = nullptr;
    QuickSettingsController* quickSettings = nullptr;
    PowerPolicyController* power = nullptr;
    IdleController* idle = nullptr;
    IdleHolds* idleHolds = nullptr;
    KeepAwakeController* keepAwake = nullptr;
    SessionPower* sessionPower = nullptr;
    SessionEnd* sessionEnd = nullptr;
    SystemBellController* bell = nullptr;
    DesktopSettings* desktop = nullptr;
    PhosphorLiveController* compositor = nullptr;
    PortalDesktopHost* portals = nullptr;
    AirplaneController* airplane = nullptr;
    StatusIconsController* statusIcons = nullptr;
    FileChooserPortal* fileChooser = nullptr;
    GlobalShortcutsPortal* globalShortcuts = nullptr;
    AppearanceIpcTarget* publishedAppearance = nullptr;
    /// The templates for the colors of other apps.
    const AppearanceTemplateFanout* templates = nullptr;
    PhosphorTheme::AppearanceStore* appearance = nullptr;
    PhosphorShellPicker::AppearanceLibrary* library = nullptr;
    /// Adds the functions that act for the user in the dialog of an app.
    bool testMode = false;
};

/// The codes of the shell's targets, beside those of PhosphorIpc::ErrorCode.
namespace ShellErrorCode {
/// A panel that the user opened covers the place of the display.
constexpr auto PanelOpen = "PANEL_OPEN";
/// Appearance is not open, so there is no preview.
constexpr auto NoPreview = "NO_PREVIEW";
/// There is no saved palette.
constexpr auto NoPalette = "NO_PALETTE";
/// No preset of the appearance has this ID.
constexpr auto NoPreset = "NO_PRESET";
/// The name or the file exists, and the caller did not ask to replace it.
constexpr auto AlreadyExists = "ALREADY_EXISTS";
/// No widget of the bar has this ID.
constexpr auto NoWidget = "NO_WIDGET";
/// No sound device or light has this ID, or there is no default one.
constexpr auto NoDevice = "NO_DEVICE";
/// No app plays the stream with this ID.
constexpr auto NoStream = "NO_STREAM";
/// No media player has this ID, or there is none.
constexpr auto NoPlayer = "NO_PLAYER";
/// No notification has this ID, or there is none.
constexpr auto NoNotification = "NO_NOTIFICATION";
constexpr auto NoTrayApp = "NO_TRAY_APP";
/// The automatic schedule of the night light has no location.
constexpr auto LocationRequired = "LOCATION_REQUIRED";
/// The computer found no Wi-Fi network with this name.
constexpr auto NoNetwork = "NO_NETWORK";
/// The Wi-Fi network needs a password that is not saved.
constexpr auto PasswordRequired = "PASSWORD_REQUIRED";
/// No hold of the idle time has this ID.
constexpr auto NoIdleHold = "NO_IDLE_HOLD";
/// Another program does not let the computer sleep, restart or turn off.
constexpr auto Blocked = "BLOCKED";
/// The Bluetooth device is not paired.
constexpr auto NotPaired = "NOT_PAIRED";
}

/// @p time in UTC as ISO 8601, or null when it is not valid.
[[nodiscard]] QJsonValue utcOrNull(const QDateTime& time);

/// The event of one query. The changes that come together are one event, and it comes only when the answer differs.
class QueryEvent final : public QObject
{
public:
    /// @p answer gives what the caller of the query reads, without a limit and with the private fields. It stays in
    /// this process. @p send sends the event.
    QueryEvent(std::function<QJsonValue()> answer, std::function<void()> send, QObject* parent);

    /// The answer can be another one now.
    void schedule();
    /// An answer left out the private fields, because the session was locked. After the unlock, the event comes also
    /// with the same answer, so that the caller asks again.
    void rememberLeftOut();
    void onUnlocked();

private:
    std::function<QJsonValue()> m_answer;
    std::function<void()> m_send;
    QJsonValue m_sent;
    bool m_isScheduled = false;
    bool m_isLeftOut = false;
    bool m_repeats = false;
};

/// A target of the shell's IPC socket (`lambentctl`).
///
/// A target lives as long as the process, so a subscription stays when the
/// shell reloads its scene. Its function table is the only place that has the
/// lock class of each function. The access check of the router reads the class
/// (registerShellIpcTargets), and no target checks the lock itself.
class ShellIpcTarget : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT
public:
    ~ShellIpcTarget() override;

    [[nodiscard]] QString name() const
    {
        return m_name;
    }
    /// Registers the target and its tables on @p router.
    bool attach(PhosphorIpc::IpcRouter* router);

protected:
    ShellIpcTarget(const ShellIpcContext& context, const QString& name, QList<PhosphorIpc::IpcFunctionInfo> functions,
                   QList<PhosphorIpc::IpcEventInfo> events = {});

    [[nodiscard]] const ShellIpcContext& context() const
    {
        return m_context;
    }
    [[nodiscard]] PhosphorIpc::IpcRouter* router() const;

    void fail(const char* code, const QString& message, const QJsonObject& detail = {});
    void refuseArgument(const QString& argument, const QString& message);
    /// Compares a value with the allowed values and the range that the
    /// function table has for the argument. False: the error is sent.
    bool acceptArgument(QLatin1StringView function, QLatin1StringView argument, const QJsonValue& value);
    /// True when the shell has no scene, so nothing can show. The error is
    /// sent.
    bool sceneMissing();
    /// True when a dialog other than @p own is open. The error is sent.
    bool dialogBlocks(const QString& own = {});
    /// Sends the error of a scene function that is not there or that refused.
    /// @p done is what ShellScene::ask() gave.
    void expectDone(std::optional<bool> done);
    /// True when @p output is empty, for the focused monitor, or names a
    /// monitor. False: the error is sent.
    bool acceptOutput(const QString& output);
    /// True while the user edits the settings in Appearance. The error is
    /// sent. A change would go into the preview, and Discard would drop it.
    bool appearanceBlocks();
    /// Sends the error of a change that the store did not save.
    void expectSaved(bool saved);

    /// Makes the event that has the name of @p signal. @p state gives what the event tells, with no private field.
    /// Call it at the end of the constructor.
    template<typename Target, typename State>
    [[nodiscard]] QueryEvent* makeEvent(void (Target::*signal)(const State&), std::function<QJsonValue()> answer,
                                        std::function<State()> state)
    {
        const QString event = QString::fromLatin1(QMetaMethod::fromSignal(signal).name());
        return makeEvent(std::move(answer), [this, signal, event, state = std::move(state)] {
            const State now = state();
            Q_EMIT(static_cast<Target*>(this)->*signal)(now);
            broadcast(event, now);
        });
    }

private:
    [[nodiscard]] QueryEvent* makeEvent(std::function<QJsonValue()> answer, std::function<void()> send);
    void broadcast(const QString& event, const QJsonValue& state);

    ShellIpcContext m_context;
    QString m_name;
    QList<PhosphorIpc::IpcFunctionInfo> m_functions;
    QList<PhosphorIpc::IpcEventInfo> m_events;
    QPointer<PhosphorIpc::IpcRouter> m_router;
};

} // namespace PhosphorShellApp
