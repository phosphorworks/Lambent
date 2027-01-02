// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorRegistry/ILauncherProviderFactory.h>
#include <PhosphorRegistry/Registry.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QHash>
#include <QPointer>
#include <QSet>

#include <functional>

namespace PhosphorServiceClipboard {
class ClipboardService;
}

namespace PhosphorShell {
class Toplevels;
class PlacementMap;
class PlacementMapScreen;
}

namespace PhosphorShellLauncher {
class AppStripModel;
class LauncherModel;
class AppsProvider;
class CommandProvider;
struct DesktopEntry;
class EmojiProvider;
class WindowsProvider;
}

namespace PhosphorTheme {
class AppearanceStore;
}

namespace PhosphorShellApp {

class AppStarter;
class PhosphorLiveController;

// ILauncherProviderFactory over a construction function, for the shell's
// built-in providers. Same helper the launcher demo carries (each host
// keeps its own copy, as the bar's and control center's factories do).
class FunctionProviderFactory : public PhosphorRegistry::ILauncherProviderFactory
{
public:
    using Create = std::function<PhosphorRegistry::ILauncherProvider*(QObject*)>;

    FunctionProviderFactory(QString id, QString displayName, QStringList capabilities, Create create);
    ~FunctionProviderFactory() override = default;
    Q_DISABLE_COPY_MOVE(FunctionProviderFactory)

    [[nodiscard]] QString id() const override;
    [[nodiscard]] QString displayName() const override;
    [[nodiscard]] QStringList capabilities() const override;
    [[nodiscard]] PhosphorRegistry::ILauncherProvider* createProvider(QObject* parent) override;

private:
    QString m_id;
    QString m_displayName;
    QStringList m_capabilities;
    Create m_create;
};

// The shell's launcher registry owner. Owns the
// Registry<ILauncherProviderFactory>, registers the built-in providers,
// materializes each into the LauncherModel the launcher popout binds
// (exposed to QML as the LauncherResults context property), and owns the
// two services the providers read that nothing else in the shell owns
// yet: the clipboard service and a Toplevels instance.
//
// Process-global, like BarController and ControlCenterController: it
// outlives every hot-reload engine rebuild, so the apps scan, clipboard
// history and window list are not re-enumerated on each reload. The
// Toplevels here is a second instance beside the per-engine QML singleton
// on purpose — the singleton dies with its engine, and a provider bound
// to it would go inert on the first reload.
class LauncherController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList pinnedApplications READ pinnedApplications NOTIFY pinnedApplicationsChanged)

public:
    explicit LauncherController(QObject* parent = nullptr);
    ~LauncherController() override;

    [[nodiscard]] PhosphorShellLauncher::LauncherModel* model() const;
    [[nodiscard]] PhosphorShellLauncher::AppStripModel* appStrip() const;
    [[nodiscard]] const PhosphorShellLauncher::AppsProvider& apps() const;
    [[nodiscard]] PhosphorShellLauncher::EmojiProvider* emojiProvider() const;
    [[nodiscard]] PhosphorShellLauncher::WindowsProvider* windowsProvider() const;
    [[nodiscard]] PhosphorShell::PlacementMap* placementMap() const;
    [[nodiscard]] PhosphorServiceClipboard::ClipboardService* clipboard() const;
    /// True for an app that is installed or that has a window. @p id is what
    /// AppStripModel takes: a desktop file ID, its last part, or the window
    /// class of the app.
    [[nodiscard]] bool knowsApp(const QString& id) const;
    /// The name of the installed app with this desktop file ID or window class, or no text.
    [[nodiscard]] QString appName(const QString& id) const;
    void attachAppearanceStore(PhosphorTheme::AppearanceStore* store);
    void attachCompositorLive(PhosphorLiveController* compositorLive);
    /// Each app, from the results and from the dock, then starts through @p starter. A typed command gets the same
    /// terminal and variables, but no token. @p starter outlives this object.
    ///
    /// An app of the launcher starts later, so the activation of its row returns false, and the launcher stays open.
    /// appStarted() then closes it.
    void attachAppStarter(AppStarter* starter);
    [[nodiscard]] QVariantList pinnedApplications() const;
    Q_INVOKABLE bool launchPinned(const QString& id);
    /// The launcher closed, or opened again. An app of it whose program is not found yet does not start.
    Q_INVOKABLE void cancelStart();
    Q_INVOKABLE bool isPinned(const QString& id) const;
    Q_INVOKABLE void togglePinned(const QString& id);

Q_SIGNALS:
    void pinnedApplicationsChanged();
    /// The program of the last app of the launcher is found, and the app starts.
    void appStarted();
    // The user ran a shell action from the launcher ("lock", for example).
    // shell.qml owns the surfaces that the actions open.
    void actionTriggered(const QString& id);

private:
    PhosphorRegistry::Registry<PhosphorRegistry::ILauncherProviderFactory> m_registry;
    PhosphorServiceClipboard::ClipboardService* m_clipboard = nullptr;
    PhosphorShell::Toplevels* m_toplevels = nullptr;
    PhosphorShellLauncher::LauncherModel* m_model = nullptr;
    PhosphorShellLauncher::AppStripModel* m_appStrip = nullptr;
    PhosphorShellLauncher::AppsProvider* m_apps = nullptr;
    PhosphorShellLauncher::CommandProvider* m_commands = nullptr;
    AppStarter* m_starter = nullptr;
    /// The start of the launcher whose look-up still runs, or 0.
    quint64 m_start = 0;
    /// The strip starts an app for the launcher now, and not for the dock.
    bool m_isForLauncher = false;
    QPointer<PhosphorShellLauncher::EmojiProvider> m_emoji;
    PhosphorShellLauncher::WindowsProvider* m_windows = nullptr;
    PhosphorShell::PlacementMap* m_placement = nullptr;
    QPointer<PhosphorTheme::AppearanceStore> m_appearance;
    QPointer<PhosphorLiveController> m_compositorLive;
    bool m_syncingPinned = false;
    bool m_usingCompositorWindows = false;
    bool m_usingToplevelFallback = false;
    bool m_toplevelFallbackConnected = false;
    QHash<QString, PhosphorShell::PlacementMapScreen*> m_windowMaps;
    QSet<PhosphorShell::PlacementMapScreen*> m_watchedMaps;
    QHash<QString, QPointer<QObject>> m_toplevelFallbackObjects;
    QSet<QObject*> m_watchedFallbackToplevels;
    QStringList m_pinnedIds;
    void startForLauncher(const PhosphorShellLauncher::DesktopEntry& entry);
    void syncFromAppearance();
    void persistPinnedIds();
    void syncStartPage();
    void refreshNativeWindows();
    void syncCompositorWindows();
    void ensureToplevelFallbackConnected();

private Q_SLOTS:
    void refreshToplevelFallbackWindows();
};

} // namespace PhosphorShellApp
