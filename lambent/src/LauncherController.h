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
class EmojiProvider;
class WindowsProvider;
}

namespace PhosphorTheme {
class AppearanceStore;
}

namespace PhosphorShellApp {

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
    [[nodiscard]] QVariantList pinnedApplications() const;
    Q_INVOKABLE bool launchPinned(const QString& id);
    Q_INVOKABLE bool isPinned(const QString& id) const;
    Q_INVOKABLE void togglePinned(const QString& id);

Q_SIGNALS:
    void pinnedApplicationsChanged();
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
