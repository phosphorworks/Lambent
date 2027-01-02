// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AudioControl.h"
#include "BarController.h"
#include "ControlCenterController.h"
#include "DesktopParts.h"
#include "DesktopSettings.h"
#include "QuickSettingsController.h"
#include "AirplaneController.h"
#include "AppearanceFeed.h"
#include "AppearanceIpcTarget.h"
#include "AppearancePublisher.h"
#include "AppearanceTemplateFanout.h"
#include "ColorModeController.h"
#include "CommandLine.h"
#include "CompositorProcess.h"
#include "DesktopFollow.h"
#include "StatusIconsController.h"
#include <PhosphorControl/LocalizedContext.h>
#include <PhosphorDesign/Fonts.h>
#include <PhosphorPaths/QmlRuntime.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include "AddressOpener.h"
#include "AppStarter.h"
#include "LauncherController.h"
#include "IdleHeapTrim.h"
#include "LayerPopoutTransport.h"
#include "OsdController.h"
#include "PickerController.h"
#include "FileChooserPortal.h"
#include "GlobalShortcutsPortal.h"
#include "FocusedScreenProvider.h"
#include "IdleController.h"
#include "IdleHolds.h"
#include "KeepAwakeController.h"
#include "InhibitPortal.h"
#include "PhosphorLiveController.h"
#include "PlacementSettings.h"
#include "PolkitController.h"
#include "PortalDesktopHost.h"
#include "PowerPolicyController.h"
#include "QuitSignals.h"
#include "SettingsPages.h"
#include "SettingsPortal.h"
#include "RoutingPopoutTransport.h"
#include "ScreenCastPortal.h"
#include "ScreenshotPortal.h"
#include "LockScreenEnd.h"
#include "SessionEnd.h"
#include "SessionPower.h"
#include "ShellChrome.h"
#include "ShellDecorationSurfaces.h"
#include "ShellEffects.h"
#include "ShellMotion.h"
#include "SocketPopoutTransport.h"
#include "SettingsFiles.h"
#include "SystemBellController.h"
#include "NotificationController.h"
#include "TileSwitches.h"
#include "ToastController.h"
#include "WhatsNewController.h"
#include "WindowEntries.h"
#include "WindowGapController.h"

#include <PhosphorShellLauncher/AppStripModel.h>
#include <PhosphorShellFilePicker/QmlRegistration.h>
#include <PhosphorShellLauncher/LauncherModel.h>
#include <PhosphorShellNotifications/NotificationRulesModel.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorShellPicker/RetintController.h>
#include <PhosphorSurface/SurfacePackLocation.h>
#include <PhosphorTheme/AppearanceStore.h>
#include <PhosphorTheme/TemplateFanout.h>
#include <PhosphorShell/ShellGlobal.h>
#include <PhosphorShell/Toplevels.h>
#include <PhosphorTheme/PaletteStore.h>

#include <PhosphorPopout/PopoutController.h>

#include <PhosphorIpc/IpcEngine.h>
#include <PhosphorIpc/IpcRouter.h>

#include <PhosphorServiceBluetooth/QmlRegistration.h>
#include <PhosphorServiceBrightness/BrightnessHost.h>
#include <PhosphorServiceBrightness/QmlRegistration.h>
#include <PhosphorServiceClipboard/ClipboardFormats.h>
#include <PhosphorServiceClipboard/QmlRegistration.h>
#include <PhosphorServiceFiles/QmlRegistration.h>
#include <PhosphorServiceIconTheme/QmlRegistration.h>
#include <PhosphorServiceIdle/QmlRegistration.h>
#include <PhosphorServiceLock/QmlRegistration.h>
#include <PhosphorServiceMpris/MprisHost.h>
#include <PhosphorServiceMpris/QmlRegistration.h>
#include <PhosphorServiceNetwork/QmlRegistration.h>
#include <PhosphorServiceNotifications/QmlRegistration.h>
#include <PhosphorServicePipeWire/QmlRegistration.h>
#include <PhosphorServicePipeWire/PipeWireHost.h>
#include <PhosphorServicePolkit/QmlRegistration.h>
#include <PhosphorServiceSession/QmlRegistration.h>
#include <PhosphorServiceSni/QmlRegistration.h>
#include <PhosphorServiceUPower/QmlRegistration.h>
#include <PhosphorShell/PlacementMap.h>
#include <PhosphorShell/ShellEngine.h>
#include <PhosphorShell/ShellLoader.h>
#include <PhosphorShell/Workspaces.h>
#include <PhosphorWayland/LayerShellPluginLoader.h>
#include <PhosphorWayland/XdgActivation.h>

#include <PhosphorLayer/SurfaceFactory.h>
#include <PhosphorLayer/defaults/DefaultScreenProvider.h>
#include <PhosphorLayer/defaults/PhosphorWaylandTransport.h>

#include "ipc/ShellIpc.h"
#include "version.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QLoggingCategory>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QScopeGuard>
#include <QTimer>
#include <QUrl>

#include <memory>
#include <utility>

Q_LOGGING_CATEGORY(lcShell, "phosphorshell.main")

namespace {
// Every app of the suite opens the appearance socket, and each connection
// holds a descriptor: the cap keeps other programs from using them all.
constexpr int AppearanceSocketMaxConnections = 256;
// A clean shutdown gives the clients this long to take the withdrawn
// appearance, so that a client that does not read cannot hold the exit.
constexpr int WithdrawMs = 200;
} // namespace

int main(int argc, char* argv[])
{
    // Before the first QML engine: works around a defect of the QML garbage
    // collector in the Qt that runs, when it has one.
    const bool qmlRuntimeFixed = PhosphorPaths::applyQmlRuntimeFixes();
    // Lambent's folder of the suite, before anything reads a path.
    PhosphorPaths::setAppDirectoryName(Lambent::APP_DIRECTORY_NAME);
    // Answer --help / --help-all / --version headlessly, before any
    // Wayland-touching work. Make no application object of its own here: see
    // CommandLine.h.
    const Lambent::CommandLineOptions options = Lambent::answerCommandLine(argc, argv);

    // MUST run before QGuiApplication is constructed: selects the
    // phosphorwayland Wayland shell-integration plugin (via the
    // QT_WAYLAND_SHELL_INTEGRATION env var that Qt Wayland's
    // QWaylandIntegration consults during platform init). Inserting any
    // QGuiApplication-touching call between this line and the
    // QGuiApplication ctor would let Qt pick the default xdg-shell
    // integration without the layer-shell hooks, silently disabling
    // overlay positioning across the whole shell.
    PhosphorWayland::registerLayerShellPlugin();

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("lambent"));
    app.setApplicationVersion(Lambent::VERSION_STRING);
    // The application ID: its .desktop file, AppStream id and icon.
    app.setDesktopFileName(Lambent::APP_ID);
    app.setQuitOnLastWindowClosed(false);
    // Before any QML: the shell never follows its own appearance socket.
    PhosphorShellApp::turnDesktopFollowOff(app);
    // A session stop sends SIGTERM, and a terminal that closes sends SIGHUP.
    // Leave through the event loop, so that the popouts, the engine and the
    // services go down in order.
    Lambent::installQuitSignals(&app);

    // Phosphor paints its own controls. Use a consistent base for Qt's
    // built-in dialogs too, instead of mixing their Basic layout with an
    // unrelated desktop style. An explicit user style remains supported.
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

    // The libraries that take a path from their app get Lambent's: its own
    // folder of the suite in the XDG config and data dirs, and the
    // decoration packs where phosphor-shader-packs installs them for every
    // app. Set before anything creates the stores or QML resolves a pack.
    PhosphorSurfaceShaders::setSurfacePackDataSubdir(QStringLiteral(LAMBENT_SURFACE_PACKS_DATA_SUBDIR));
    // The surfaces the shell decorates, before ShellChrome parses the
    // tree of the placement host and drops an override at a path it does not know.
    PhosphorShellApp::registerShellDecorationSurfaces();
    const QString appearanceFile = PhosphorPaths::appConfigDir() + QStringLiteral("/appearance.json");
    PhosphorTheme::AppearanceStore::setSingletonPath(appearanceFile);
    PhosphorShellPicker::AppearanceLibrary::setSingletonDirectory(PhosphorPaths::appDataDir()
                                                                  + QStringLiteral("/appearance"));

    // Ensure named freedesktop icons resolve (ThemeIcon and
    // QIcon::fromTheme read QIcon::fallbackThemeName()). On a desktop session,
    // the platform theme usually sets an icon theme. Setting only the standard
    // freedesktop hicolor fallback keeps the user's choice when set.
    if (QIcon::fallbackThemeName().isEmpty()) {
        QIcon::setFallbackThemeName(QStringLiteral("hicolor"));
    }

    // Register every Phosphor.Service.* QML type BEFORE the engine
    // loads shell.qml. There is no umbrella module; each
    // service lib owns its own module URI:
    //   SNI       Phosphor.Service.Sni 1.0       (StatusNotifierHost, models, items)
    //   IconTheme Phosphor.Service.IconTheme 1.0 (IconThemeResolver singleton)
    //   UPower    Phosphor.Service.UPower 1.0    (UPowerHost, devices, model)
    //   Mpris     Phosphor.Service.Mpris 1.0     (MprisHost, players, model)
    //   PipeWire  Phosphor.Service.PipeWire 1.0  (PipeWireHost, node
    //                                            models PwSinkModel /
    //                                            PwSourceModel /
    //                                            PwStreamModel, plus
    //                                            PwNode and
    //                                            PipeWireConnection
    //                                            registered as
    //                                            uncreatable for type
    //                                            visibility)
    //   Network   Phosphor.Service.Network 1.0   (NetworkHost +
    //                                            NetworkDeviceModel /
    //                                            AccessPointModel /
    //                                            NetworkConnectionModel,
    //                                            plus NetworkDevice /
    //                                            AccessPoint /
    //                                            NetworkConnection
    //                                            registered as
    //                                            uncreatable for type
    //                                            visibility)
    //   Bluetooth Phosphor.Service.Bluetooth 1.0 (BluetoothHost +
    //                                            BluetoothAdapterModel /
    //                                            BluetoothDeviceModel,
    //                                            plus BluetoothAdapter /
    //                                            BluetoothDevice /
    //                                            BluetoothAgent
    //                                            registered as
    //                                            uncreatable for type
    //                                            visibility)
    //   Brightness Phosphor.Service.Brightness 1.0 (BrightnessHost +
    //                                            BrightnessDeviceModel,
    //                                            plus BrightnessDevice
    //                                            registered as
    //                                            uncreatable for type
    //                                            visibility)
    //   Notifications Phosphor.Service.Notifications 1.0
    //   Polkit    Phosphor.Service.Polkit 1.0
    //   Idle      Phosphor.Service.Idle 1.0
    //   Clipboard Phosphor.Service.Clipboard 1.0
    //   Lock      Phosphor.Service.Lock 1.0
    //   Session   Phosphor.Service.Session 1.0
    //
    // Fourteen services, one call each below. The six above carry no
    // per-type notes because they register a single host plus its models,
    // with no uncreatable-for-visibility exceptions worth spelling out.
    //
    // One call per lib here at startup is sufficient. The wrapper
    // functions are idempotent (each lib guards its registration with
    // std::call_once internally), so a future hot-reload hook that
    // re-invokes them per fresh QQmlEngine is also safe. The bare Qt
    // primitive qmlRegisterType is NOT idempotent (Qt warns and
    // overwrites on second registration), which is the reason the
    // per-lib guard exists.
    //
    // Each registerQmlTypes() returns void on purpose: by current design
    // every service's registration is idempotent AND infallible —
    // std::call_once gates each body to a one-shot. Services that
    // register a QML singleton (e.g. IconTheme's IconThemeResolver and
    // PipeWire's PipeWireHost) additionally guard on
    // QCoreApplication::instance() and return silently (logging a warning
    // instead of throwing) if a pre-condition fails; the others register
    // only types and have nothing to fail on. There is intentionally no
    // failure surface to inspect, which is why this loop doesn't check
    // return values. If any future service grows environment-dependent
    // registration logic (e.g. needs to fail hard when a required platform
    // feature is absent, or needs to surface a registration error to the
    // shell launcher), this loop must change accordingly: the wrappers will
    // need to start returning success status and the loop will need to
    // handle a partial-init scenario.
    PhosphorServiceSni::registerQmlTypes();
    PhosphorServiceIconTheme::registerQmlTypes();
    PhosphorServiceUPower::registerQmlTypes();
    PhosphorServiceMpris::registerQmlTypes();
    PhosphorServicePipeWire::registerQmlTypes();
    PhosphorServiceNetwork::registerQmlTypes();
    PhosphorServiceBluetooth::registerQmlTypes();
    PhosphorServiceBrightness::registerQmlTypes();
    PhosphorServiceNotifications::registerQmlTypes();
    PhosphorServicePolkit::registerQmlTypes();
    PhosphorServiceIdle::registerQmlTypes();
    PhosphorServiceClipboard::registerQmlTypes();
    PhosphorServiceFiles::registerQmlTypes();
    PhosphorServiceLock::registerQmlTypes();
    PhosphorServiceSession::registerQmlTypes();
    PhosphorShellFilePicker::registerQmlTypes();

    auto screenProvider = std::make_unique<PhosphorShellApp::FocusedScreenProvider>();
    auto transport = std::make_unique<PhosphorLayer::PhosphorWaylandTransport>();

    PhosphorLayer::SurfaceFactory::Deps factoryDeps{
        .transport = transport.get(),
        .screens = screenProvider.get(),
        .engineProvider = nullptr,
        .animator = nullptr,
    };
    PhosphorLayer::SurfaceFactory factory(factoryDeps, &app);

    // The user's tree (~/.config/phosphor-works/lambent/), then the installed
    // one (share/phosphor-works/lambent/), then the copy linked into this binary as the
    // Lambent.Shell QML module (lambent/shell/CMakeLists.txt), so a build
    // with neither still starts.
    PhosphorShell::ShellLoader loader(QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/shell.qml")));
    const QUrl shellUrl = loader.resolve();
    if (shellUrl.isEmpty()) {
        const QString configDir = loader.shellConfigDir();
        // Build the full diagnostic in one QString. Chaining many
        // `<<` operands through QDebug.noquote() inserts a space
        // separator between each operand even with .noquote(), which
        // produced "  Searched:     /home/..." (double space) and a
        // trailing space at every line break. Cosmetic on stderr but
        // visible in log-scraping tools that key on the layout.
        //
        // The path list mirrors what ShellLoader::resolve() actually
        // probes (GenericConfigLocation + GenericDataLocation), not a
        // simplified subset — a user with their shell installed under
        // XDG_DATA_HOME or XDG_CONFIG_DIRS needs to see those classes
        // listed too. The hard-coded /usr/share path in the recovery
        // hint matches the default CMake prefix; packagers building
        // against a non-default CMAKE_INSTALL_PREFIX should patch the
        // hint in their downstream tree (or we plumb the prefix through
        // a generated header in a follow-up — see ShellLoader::resolve).
        const QString message = QStringLiteral(
                                    "No shell.qml found.\n"
                                    "  Searched:    %1\n"
                                    "               and ${XDG_CONFIG_DIRS}/%2/\n"
                                    "               and ${XDG_DATA_HOME}/%2/\n"
                                    "               and ${XDG_DATA_DIRS}/%2/\n\n"
                                    "  To get started, copy the bundled example:\n"
                                    "    mkdir -p %1\n"
                                    "    cp -r ${CMAKE_INSTALL_PREFIX}/share/%2/* %1\n"
                                    "  (replace ${CMAKE_INSTALL_PREFIX} with the prefix used at install; "
                                    "/usr or /usr/local for distro packages.)")
                                    .arg(configDir, PhosphorPaths::appSubdir());
        qCCritical(lcShell).noquote() << message;
        return 1;
    }

    // Use toString() rather than toLocalFile(): toLocalFile() returns
    // an empty string for non-file URLs (qrc:, http:, etc.), which
    // would produce an uninformative "Loading shell from: " log line
    // when ShellLoader resolves to a bundled qrc resource. toString()
    // always yields the full URL form, so the log entry is meaningful
    // regardless of the URL scheme.
    qCInfo(lcShell) << "Loading shell from:" << shellUrl.toString();

    // The bar's IBarWidgetFactory registry owner. Declared BEFORE the
    // engine so C++ reverse-order destruction tears the engine down first
    // (clearing every QML binding to the BarRegistry context property)
    // before the controller dies. It is process-global, outliving every
    // hot-reload engine rebuild; the engine hook below re-binds it on each
    // fresh QQmlEngine, and createWidgetFor resolves the live engine from
    // each widget's parent so no stale-engine reference is held.
    PhosphorShellApp::BarController barController;

    // The control center's tile registry. Declared before the engine for the
    // same reverse-destruction reason as barController.
    PhosphorShellApp::ControlCenterController controlCenterController;

    // Optional live Phosphor IPC bridge (inert unless PHOSPHOR_SOCKET is set).
    // Declared before launcherController so reverse destruction detaches
    // launcherController cleanly before phosphorLive is torn down.
    PhosphorShellApp::PhosphorLiveController phosphorLive;

    // A surface that a command or a key opens goes to the focused monitor.
    // The focused window tells it. On an empty workspace Phosphor names it, and
    // on another compositor the last one counts.
    PhosphorShell::Toplevels toplevels;
    screenProvider->setFocusedOutput([&phosphorLive, &toplevels] {
        using namespace PhosphorShellApp;
        QString output = phosphorLive.focusedOutput();
        if (output.isEmpty()) {
            if (auto* active = toplevels.activeToplevel()) {
                output =
                    WindowEntries::focusedOutput(WindowEntries::normalized({QVariant::fromValue<QObject*>(active)}));
            }
        }
        return output;
    });
    QObject::connect(&phosphorLive, &PhosphorShellApp::PhosphorLiveController::windowsChanged, screenProvider.get(),
                     &PhosphorShellApp::FocusedScreenProvider::remember);
    QObject::connect(&phosphorLive, &PhosphorShellApp::PhosphorLiveController::activeOutputChanged,
                     screenProvider.get(), &PhosphorShellApp::FocusedScreenProvider::remember);
    const auto followActive = [&toplevels, provider = screenProvider.get()] {
        provider->remember();
        if (auto* active = toplevels.activeToplevel()) {
            // The window can move to another output while it has the focus.
            QObject::connect(active, &PhosphorWayland::ForeignToplevel::outputsChanged, provider,
                             &PhosphorShellApp::FocusedScreenProvider::remember, Qt::UniqueConnection);
        }
    };
    QObject::connect(&toplevels, &PhosphorShell::Toplevels::activeToplevelChanged, screenProvider.get(), followActive);
    // The provider lives longer than the two objects above.
    const auto forgetFocusedOutput = qScopeGuard([&screenProvider] {
        screenProvider->setFocusedOutput({});
    });
    const auto focusedScreen = [provider = screenProvider.get()] {
        return provider->focused();
    };
    barController.setFallbackScreen(focusedScreen);
    controlCenterController.setFallbackScreen(focusedScreen);

    // What starts the apps, with the token of the last click or key. The
    // variables that Lambent sets for itself never stay in its environment, so
    // no start must remove one.
    PhosphorWayland::XdgActivation activation;
    PhosphorShellApp::AppStarter appStarter([&activation](const QString& appId) {
        return activation.requestToken(QGuiApplication::focusWindow(), appId);
    });

    // The launcher's registry owner, process-global for the same reason
    // as the two controllers above: the apps scan, clipboard history and
    // window list it holds must survive every hot-reload engine rebuild.
    // Declared before the engine so reverse destruction tears the engine
    // (and every QML binding to LauncherResults) down first.
    PhosphorShellApp::LauncherController launcherController;
    launcherController.attachAppStarter(&appStarter);

    // The OSD broker and the toast broker, process-global like the
    // controllers above and declared before the engine for the same
    // reverse-destruction reason. The shell QML attaches its drawer
    // bridges to these, and the `osd` and `notifications` IPC targets fan
    // out through them; the hosts are held by QPointer so a reload that
    // destroys them leaves nothing dangling.
    PhosphorShellApp::OsdController osdController;
    PhosphorShellApp::ToastController toastController;

    // The notification center. Constructing it is what makes this process
    // the session's org.freedesktop.Notifications daemon, so it is declared
    // once here rather than per engine: the bus name admits one owner, and
    // a hot reload rebuilding it would drop the name and every retained
    // notification with it. Same reverse-destruction placement as the
    // controllers above.
    PhosphorShellApp::NotificationController notificationController;
    // The compositor tells the mistakes in its settings files. Its popup shows more of the text, as those of the shell.
    const qint64 compositor = PhosphorShellApp::compositorProcessId();
    if (compositor <= 0) {
        qWarning() << "The process of the compositor is not known, so its messages count as those of an app";
    }
    notificationController.setSystemCheck(
        [&notificationController, compositor](const QString& sender, std::function<void()> isSystem) {
            PhosphorShellApp::askForProcess(QDBusConnection::sessionBus(), sender, compositor, &notificationController,
                                            std::move(isSystem));
        });
    // Do not disturb keeps its state over a restart. The event loop does not
    // run yet, so no popup shows before the state is known.
    notificationController.setStateFilePath(PhosphorPaths::appStateDir() + QStringLiteral("/notifications.json"));
    PhosphorShellNotifications::NotificationRulesModel notificationRules;
    notificationRules.setStateFilePath(PhosphorPaths::appConfigDir() + QStringLiteral("/notification-rules.json"));
    PhosphorShellApp::QuickSettingsController quickSettings;
    PhosphorShellApp::AirplaneController airplane;
    // The appearance that other programs follow: the snapshot of the store
    // that is saved, for the apps of the suite (the IPC target below) and
    // for every other app (the settings portal below). The color mode
    // controller below reads color-scheme without a wait, and the portal
    // starts later. By timing, the answer comes from this portal or from the
    // next backend. The controller takes no value as the system's while the
    // shell has a mode of its own, so either answer is safe.
    PhosphorShellApp::AppearancePublisher appearancePublisher;
    // It gets the path of its file when the shell follows its files, so that a
    // start that stops renders no template.
    PhosphorShellApp::AppearanceTemplateFanout appearanceTemplateFanout(&appearancePublisher, QString());
    PhosphorShellApp::AppearanceFeed appearanceFeed(PhosphorTheme::AppearanceStore::create(nullptr, nullptr),
                                                    &appearancePublisher, &PhosphorDesign::uiFontFamily);
    PhosphorShellApp::ColorModeController colorMode(PhosphorTheme::AppearanceStore::create(nullptr, nullptr));
    // The settings of the compositor's placement host, for the gap and for the chrome.
    PhosphorShellApp::PlacementSettings placementSettings(PhosphorShellApp::PlacementSettings::defaultSocketPath());
    PhosphorShellApp::WindowGapController windowGap(PhosphorTheme::AppearanceStore::create(nullptr, nullptr),
                                                    &placementSettings);
    // The sound for the `audio` IPC target.
    PhosphorShellApp::PipeWireAudioControl audioControl;
    // The players for the `media` IPC target and for the display of a track.
    PhosphorServiceMpris::MprisHost mprisHost;
    // The appearance library measures the wallpaper and runs PaletteGenerator
    // for the wallpaper palette. Created at start, so that the palette follows
    // a wallpaper that changes outside the picker too.
    PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr);

    // The PolicyKit agent owner and the picker strip's open state, same
    // shape and same declaration-order reason. Both read the screen
    // provider, which is declared above them and so outlives them.
    //
    // Registering makes this process the session's authentication agent
    // (another desktop authentication agent must not be running for that
    // to succeed). It does not wait for the answer. A failure logs a warning
    // and leaves the prompt inert until a later try works.
    PhosphorShellApp::PolkitController polkitController(screenProvider.get());
    polkitController.registerAgent();
    PhosphorShellApp::PickerController pickerController(screenProvider.get());

    // The IPC router of `lambentctl`, for the targets of the shell and for
    // each IpcTarget of a QML scene.
    // Declared before the engine for the same reverse-destruction reason as
    // the others: targets unregister themselves on destruction and must find
    // a live router when they do.
    //
    // start() binds the Unix socket; without it every target registers
    // against a router nobody can reach and `lambentctl call` resolves
    // nothing. Lambent has its own socket, $LAMBENT_SOCKET or
    // $XDG_RUNTIME_DIR/lambent.sock: IpcRouter::socketPathForApp("lambent"),
    // which lambentctl resolves too (phosphor-works-archive/workspace#76). The variable is what lets a nested test
    // session bind a private socket instead of colliding with a shell on the
    // host session. Non-fatal on failure: a shell without its control socket
    // still draws bars and popouts, so warn and continue rather than
    // refusing to start.
    //
    // The targets of the shell are in src/ipc/ and live as long as the
    // process. They reach the QML scene through shellScene, which outlives the
    // engine too. registerShellIpcTargets() sets the access check, which decides
    // what a call can do while the session is locked. Before it, the router
    // has no target.
    PhosphorShellApp::ShellScene shellScene;
    PhosphorIpc::IpcRouter ipcRouter;
    // Each connection holds a descriptor; binds and scripts open a few at
    // most.
    ipcRouter.setMaxConnections(64);
    const QString socketPath = PhosphorIpc::IpcRouter::socketPathForApp(QStringLiteral("lambent"));
    if (socketPath.isEmpty() || !ipcRouter.start(socketPath)) {
        qCWarning(lcShell) << "IPC router failed to bind"
                           << (socketPath.isEmpty() ? QStringLiteral("a socket (no LAMBENT_SOCKET or XDG_RUNTIME_DIR)")
                                                    : socketPath)
                           << "— lambentctl will not reach this shell";
    } else {
        qCInfo(lcShell) << "IPC socket:" << ipcRouter.socketPath();
    }

    // The appearance socket, $PHOSPHOR_APPEARANCE_SOCKET or
    // $XDG_RUNTIME_DIR/phosphor-appearance.sock. Every app of the suite that
    // follows the desktop opens it (Phosphor.Design's Theme), so its router
    // has the read-only `appearance` target and nothing else: the shell API
    // stays on the shell's own socket. There, the target `appearance`
    // (AppearanceControlTarget) gives the same call and event beside its
    // commands, for `lambentctl call appearance.get`.
    PhosphorIpc::IpcRouter appearanceRouter;
    appearanceRouter.setMaxConnections(AppearanceSocketMaxConnections);
    PhosphorShellApp::AppearanceIpcTarget appearanceTarget(&appearancePublisher);
    const QString appearanceSocketPath = PhosphorShellApp::AppearanceIpcTarget::socketPath();
    if (!PhosphorShellApp::attachAppearanceTarget(&appearanceRouter, &appearanceTarget, &shellScene)
        || appearanceSocketPath.isEmpty() || !appearanceRouter.start(appearanceSocketPath)) {
        qCWarning(lcShell) << "the appearance socket failed to bind"
                           << (appearanceSocketPath.isEmpty()
                                   ? QStringLiteral("(no XDG_RUNTIME_DIR, or a relative PHOSPHOR_APPEARANCE_SOCKET)")
                                   : appearanceSocketPath)
                           << ": the apps of the suite will not follow the shell colors";
    } else {
        qCInfo(lcShell) << "appearance socket:" << appearanceRouter.socketPath();
    }

    // Popout infrastructure, declared BEFORE the engine for the same
    // reverse-destruction reason as barController: the engine must die (and
    // clear every QML binding to these) before they do.
    //
    // Transport FIRST, controller SECOND. ~PopoutController detaches its
    // dismissed callback by calling back into the transport, so the
    // controller has to be destroyed while the transport is still alive —
    // which reverse-declaration order gives us for free.
    PhosphorShellApp::LayerPopoutTransport popoutTransport(&factory, screenProvider.get());
    // One malloc_trim a second after the last popout surface is gone. Only
    // layer popouts count. The bar socket builds no surface of its own.
    PhosphorShellApp::IdleHeapTrim idleHeapTrim;
    QObject::connect(&popoutTransport, &PhosphorShellApp::LayerPopoutTransport::liveSurfacesChanged, &idleHeapTrim,
                     &PhosphorShellApp::IdleHeapTrim::setLiveSurfaces);
    // The appearance picker is a panel of its own, no popout surface. Its
    // open or close inside the delay starts the delay again. The shell QML
    // does the same through the HeapTrim context property for each change of
    // its one drawer (launcher, control center, power menu, widget and app
    // panels, notification center, OSD, toast) and when the lock surfaces
    // show or hide, and the engine does it below when a hot reload has built
    // the new scene.
    QObject::connect(&pickerController, &PhosphorShellApp::PickerController::openScreenChanged, &idleHeapTrim,
                     &PhosphorShellApp::IdleHeapTrim::postpone);
    // The bar-socket transport and the router in front of both. The
    // controller sees ONE transport, so its arbitration (Modal closes
    // Cooperative, Cooperative refused while a modal is up, closeAll on
    // reload) covers every presentation path. Declared after the layer
    // transport and before the controller, so reverse destruction tears
    // the controller down first.
    PhosphorShellApp::SocketPopoutTransport socketTransport(&controlCenterController);
    // Shared `/org/freedesktop/portal/desktop` D-Bus host for Lambent's
    // portal backends (`FileChooser`, `Inhibit`, `GlobalShortcuts`,
    // `Screenshot`, `ScreenCast`, and `Settings`). Declared before the portals
    // so reverse destruction tears down each portal first.
    PhosphorShellApp::PortalDesktopHost portalHost;
    // org.freedesktop.impl.portal.FileChooser backend and modal picker coordinator.
    // Declared before `popouts` so `&popouts` stays the shortest-lived capture in
    // `drainPopouts` and `fileChooserPortal` outlives popout teardown.
    PhosphorShellApp::FileChooserPortal fileChooserPortal;
    portalHost.addInterface(QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface),
                            PhosphorShellApp::FileChooserPortal::desktopIntrospectionXml(), &fileChooserPortal,
                            [&fileChooserPortal](const QDBusMessage& message) {
                                return fileChooserPortal.handleDesktopMessage(message);
                            });
    QObject::connect(&portalHost, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &fileChooserPortal,
                     [&portalHost, &fileChooserPortal]() {
                         fileChooserPortal.setExternallyRegistered(portalHost.isRegistered());
                     });

    PhosphorShellApp::RoutingPopoutTransport routedTransport(&popoutTransport, &socketTransport, {});
    PhosphorPopout::PopoutController popouts(&routedTransport);

    // Compositor-side effects the QML asks for (blur behind the bar band).
    PhosphorShellApp::ShellEffects shellEffects;
    phosphorLive.start();

    // Idle ladder and zwlr_output_power_manager_v1 DPMS owner, declared before
    // the engine so QML bindings to IdleRegistry clear before teardown.
    PhosphorShellApp::IdleController idleController;
    PhosphorShellApp::followCompositor(idleController, phosphorLive);

    // What keeps the session awake: the apps of the Inhibit portal and `lambentctl`.
    PhosphorShellApp::IdleHolds idleHolds(&idleController, QDBusConnection::sessionBus(),
                                          PhosphorShellApp::phosphorIdle(phosphorLive));
    PhosphorShellApp::followCompositor(idleHolds, phosphorLive);
    PhosphorShellApp::KeepAwakeController keepAwake(idleHolds);
    // The tiles of Quick Settings and the icons of the bar, which switch the controllers above.
    PhosphorShellApp::TileSwitches tileSwitches(quickSettings, colorMode, airplane, notificationController, keepAwake,
                                                appearanceFile);
    PhosphorShellApp::StatusIconsController statusIcons(PhosphorTheme::AppearanceStore::create(nullptr, nullptr),
                                                        &quickSettings, &airplane, &notificationController, &keepAwake,
                                                        &tileSwitches);
    // Sleep, restart and power off for `lambentctl`.
    PhosphorShellApp::SessionPower sessionPower(QDBusConnection::systemBus());

    // org.freedesktop.impl.portal.Inhibit backend, wired to `idleHolds`
    // for idle inhibition and hosted on `portalHost` alongside
    // `FileChooserPortal`, `GlobalShortcutsPortal`, `ScreenshotPortal`,
    // `ScreenCastPortal`, and `SettingsPortal`. The shared portal bus name
    // comes after the shell has loaded, with every interface attached, so
    // callers never observe a partial interface set.
    PhosphorShellApp::InhibitPortal inhibitPortal(&idleHolds);
    sessionPower.setSleepBlocker([portal = QPointer(&inhibitPortal)] {
        using Failure = PhosphorShellApp::SessionPower::Failure;
        const auto blocker = portal ? portal->sleepBlocker() : std::nullopt;
        return blocker
            ? std::optional(Failure{.kind = Failure::Kind::Blocked, .text = blocker->reason, .app = blocker->appId})
            : std::nullopt;
    });
    portalHost.addInterface(
        QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface),
        PhosphorShellApp::InhibitPortal::desktopIntrospectionXml(), &inhibitPortal,
        [&inhibitPortal](const QDBusMessage& message) {
            return inhibitPortal.handleDesktopMessage(message);
        },
        &PhosphorShellApp::InhibitPortal::desktopProperties);
    QObject::connect(&portalHost, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &inhibitPortal,
                     [&portalHost, &inhibitPortal]() {
                         inhibitPortal.setExternallyRegistered(portalHost.isRegistered());
                     });

    // UPower AC/battery profile switcher, display dimmer, idle auto-suspend
    // bridge, and critical-battery warning/sleep policy. Declared after
    // `idleController`, `inhibitPortal`, and `notificationController` so
    // reverse destruction tears it down first while all three are still alive.
    PhosphorShellApp::PowerPolicyController powerPolicy(&idleController, &inhibitPortal, &notificationController);
    QObject::connect(&powerPolicy, &PhosphorShellApp::PowerPolicyController::resumed, &keepAwake,
                     &PhosphorShellApp::KeepAwakeController::check);

    // org.freedesktop.impl.portal.GlobalShortcuts backend, bridged to Phosphor's
    // `shortcuts` IPC target when PHOSPHOR_SOCKET is set (non-blocking and inert
    // under other compositors). It starts when the host is on the bus (below).
    PhosphorShellApp::GlobalShortcutsPortal globalShortcutsPortal;
    portalHost.addInterface(
        QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
        PhosphorShellApp::GlobalShortcutsPortal::desktopIntrospectionXml(), &globalShortcutsPortal,
        [&globalShortcutsPortal](const QDBusMessage& message) {
            return globalShortcutsPortal.handleDesktopMessage(message);
        },
        &PhosphorShellApp::GlobalShortcutsPortal::desktopProperties);
    QObject::connect(&portalHost, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &globalShortcutsPortal,
                     [&portalHost, &globalShortcutsPortal]() {
                         globalShortcutsPortal.setExternallyRegistered(portalHost.isRegistered());
                     });

    // org.freedesktop.impl.portal.Screenshot v3 backend (`Screenshot` with
    // `AvailableTargets`/`target` and `PickColor` over
    // ext-image-copy-capture-v1), hosted on `portalHost`. The bus name comes
    // after the shell has loaded (below).
    PhosphorShellApp::ScreenshotPortal screenshotPortal;
    screenshotPortal.setActiveWindowProvider([&phosphorLive]() -> QString {
        if (!phosphorLive.connected()) {
            return {};
        }
        const QVariantList windows = phosphorLive.windows();
        for (const QVariant& item : windows) {
            const QVariantMap win = item.toMap();
            if (!win.value(QStringLiteral("focused")).toBool()) {
                continue;
            }
            const QString foreignId = win.value(QStringLiteral("foreignToplevelId")).toString().trimmed();
            if (!foreignId.isEmpty()) {
                return foreignId;
            }
        }
        return {};
    });
    portalHost.addInterface(
        QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface),
        PhosphorShellApp::ScreenshotPortal::desktopIntrospectionXml(), &screenshotPortal,
        [&screenshotPortal](const QDBusMessage& message) {
            return screenshotPortal.handleDesktopMessage(message);
        },
        &PhosphorShellApp::ScreenshotPortal::desktopProperties);
    QObject::connect(&portalHost, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &screenshotPortal,
                     [&portalHost, &screenshotPortal]() {
                         screenshotPortal.setExternallyRegistered(portalHost.isRegistered());
                     });

    // org.freedesktop.impl.portal.ScreenCast v6 backend (outputs and windows
    // over ext-image-copy-capture-v1 published to PipeWire with `mapping_id`
    // and `pipewire-serial`), hosted on `portalHost`. The bus name comes after
    // the shell has loaded (below).
    PhosphorShellApp::ScreenCastPortal screenCastPortal;
    portalHost.addInterface(
        QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface),
        PhosphorShellApp::ScreenCastPortal::desktopIntrospectionXml(), &screenCastPortal,
        [&screenCastPortal](const QDBusMessage& message) {
            return screenCastPortal.handleDesktopMessage(message);
        },
        &PhosphorShellApp::ScreenCastPortal::desktopProperties);
    QObject::connect(&portalHost, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &screenCastPortal,
                     [&portalHost, &screenCastPortal]() {
                         screenCastPortal.setExternallyRegistered(portalHost.isRegistered());
                     });

    // org.freedesktop.impl.portal.Settings: color-scheme, accent-color,
    // contrast, and reduced-motion of the published appearance, for the apps
    // that are not of the suite. Registered with the host after the shell has
    // loaded (below).
    PhosphorShellApp::SettingsPortal settingsPortal(&portalHost, &appearancePublisher);

    // The motion root: the profile registry every `shell.*` profile
    // binding resolves against, and the session's reduced-motion
    // preference. Published as the QML defaults before the engine exists
    // and unpublished only after it is gone (reverse declaration order),
    // because Behavior bindings keep registry handles.
    PhosphorShellApp::ShellMotion shellMotion;
    shellMotion.publish();

    // System bell handler for xdg_system_bell_v1 events forwarded over Phosphor
    // IPC (`session.systemBell`). Declared after `notificationController`,
    // `phosphorLive`, and `shellMotion` and before `engine` so reverse
    // destruction clears QML bindings first and disconnects safely.
    PhosphorShellApp::SystemBellController systemBellController;
    systemBellController.attachCompositorLive(&phosphorLive);
    systemBellController.setDoNotDisturb(notificationController.doNotDisturb());
    QObject::connect(&notificationController, &PhosphorShellApp::NotificationController::doNotDisturbChanged,
                     &systemBellController, [&notificationController, &systemBellController] {
                         systemBellController.setDoNotDisturb(notificationController.doNotDisturb());
                     });
    // How the desktop shows its icons. Before the engine, as the bell.
    PhosphorShellApp::DesktopSettings desktopSettings;
    PhosphorShellApp::DesktopParts desktopParts(desktopSettings, appStarter, launcherController.apps(),
                                                PhosphorPaths::appStateDir());
    PhosphorServiceClipboard::ClipboardFormats desktopClipboardFormats;
    desktopParts.clipboard.connectTo(desktopClipboardFormats);
    desktopParts.wallpaper.connectTo(*PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr),
                                     *PhosphorTheme::AppearanceStore::create(nullptr, nullptr));
    PhosphorShellApp::SettingsPages settingsPages(appStarter, launcherController.apps());
    QObject::connect(&settingsPages, &PhosphorShellApp::SettingsPages::startFailed, &desktopParts.tasks,
                     [&desktopParts](const QString& name, PhosphorShellLauncher::StartError error) {
                         desktopParts.tasks.showApp(name, PhosphorShellApp::DesktopOpener::errorOf(error));
                     });
    bool appearanceMotionEnabled = true;
    auto syncBellReducedMotion = [&shellMotion, &appearanceMotionEnabled, &systemBellController] {
        systemBellController.setReducedMotion(shellMotion.reducedMotion() || !appearanceMotionEnabled);
    };
    syncBellReducedMotion();
    QObject::connect(&shellMotion, &PhosphorShellApp::ShellMotion::reducedMotionChanged, &systemBellController,
                     syncBellReducedMotion);

    // Surface packs on the chrome: the decoration tree and the pack
    // registry behind every DecorationSlot. The chain host is
    // SurfaceDecoration.qml from the org.phosphor.surface module linked into
    // this binary, the same host the daemon and the settings app run.
    PhosphorShellApp::ShellChrome shellChrome(&placementSettings);
    placementSettings.start();

    // Release notes and unseen-update state, declared before the engine so
    // reverse destruction tears down QML bindings first.
    PhosphorShellApp::WhatsNewController whatsNew;
    PhosphorShellApp::AddressOpener addressOpener(appStarter);
    QObject::connect(&addressOpener, &PhosphorShellApp::AddressOpener::failed, &desktopParts.tasks,
                     &PhosphorShellApp::DesktopTasks::showAddress);
    whatsNew.setUrlOpener([&addressOpener](const QUrl& address) {
        addressOpener.open(address);
    });

    // The targets of `lambentctl`. They are declared after every controller
    // that they drive, and before the engine: they stay when it reloads the
    // scene, and so do the subscriptions of their clients.
    const auto syncCompositorLock = [&phosphorLive, &shellScene] {
        shellScene.setCompositorLocked(phosphorLive.sessionLocked());
    };
    syncCompositorLock();
    QObject::connect(&phosphorLive, &PhosphorShellApp::PhosphorLiveController::sessionLockedChanged, &shellScene,
                     syncCompositorLock);
    // The logout, the restart and the shutdown, for the power menu and for `lambentctl`.
    PhosphorShellApp::SessionEnd sessionEnd(&inhibitPortal, &sessionPower, [&launcherController](const QString& id) {
        return launcherController.appName(id);
    });
    PhosphorShellApp::LockScreenEnd lockScreenEnd(&sessionEnd);
    const auto syncSessionEndLock = [&sessionEnd, &shellScene] {
        sessionEnd.setLocked(shellScene.isLocked());
    };
    syncSessionEndLock();
    QObject::connect(&shellScene, &PhosphorShellApp::ShellScene::lockedChanged, &sessionEnd, syncSessionEndLock);
    const auto ipcTargets = PhosphorShellApp::registerShellIpcTargets(
        &ipcRouter,
        PhosphorShellApp::ShellIpcContext{
            .scene = &shellScene,
            .screens = screenProvider.get(),
            .popouts = &popouts,
            .bar = &barController,
            .osd = &osdController,
            .audio = &audioControl,
            .media = &mprisHost,
            .brightness = qobject_cast<PhosphorServiceBrightness::BrightnessHost*>(powerPolicy.brightnessHost()),
            .picker = &pickerController,
            .launcher = &launcherController,
            .notifications = &notificationController,
            .notificationRules = &notificationRules,
            .colorMode = &colorMode,
            .quickSettings = &quickSettings,
            .power = &powerPolicy,
            .idle = &idleController,
            .idleHolds = &idleHolds,
            .keepAwake = &keepAwake,
            .sessionPower = &sessionPower,
            .sessionEnd = &sessionEnd,
            .bell = &systemBellController,
            .desktop = &desktopSettings,
            .compositor = &phosphorLive,
            .portals = &portalHost,
            .airplane = &airplane,
            .statusIcons = &statusIcons,
            .fileChooser = &fileChooserPortal,
            .globalShortcuts = &globalShortcutsPortal,
            .publishedAppearance = &appearanceTarget,
            .templates = &appearanceTemplateFanout,
            .appearance = PhosphorTheme::AppearanceStore::create(nullptr, nullptr),
            .library = PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr),
            .testMode = options.testMode,
        });

    PhosphorShell::ShellEngine engine(
        PhosphorShell::ShellEngine::Deps{
            .surfaceFactory = &factory,
            .screenProvider = screenProvider.get(),
            .shellName = Lambent::APP_DIRECTORY_NAME,
        },
        &app);
    // The setting is for the engines of the shell, each of which reads it as
    // it is made (a hot reload makes a new one). The apps and commands that
    // Lambent starts must not inherit it.
    if (qmlRuntimeFixed) {
        engine.addEngineEnvironment(QByteArrayLiteral("QV4_GC_TIMELIMIT"), qgetenv("QV4_GC_TIMELIMIT"));
    }

    // Mount the icon image provider on every QQmlEngine the shell
    // constructs (startup + every hot-reload). Without this the
    // tray Image.source URLs published by StatusNotifierItemModel
    // fall through to "image provider not found" and panel icons
    // render as broken-image placeholders. The provider lives in
    // phosphor-service-icontheme; phosphor-service-sni
    // publishes raw IconPixmap blobs through its static registry via
    // PhosphorServiceIconTheme::IconImageProvider::setImage.
    engine.addEngineHook([](QQmlEngine* qmlEngine) {
        PhosphorServiceIconTheme::installImageProvider(qmlEngine);
    });

    // The transport builds popout content from the live engine, so it needs
    // the new one on every hot reload. Paired with the aboutToReload drain
    // below: that drops the outgoing engine's surfaces while its object
    // graph is still valid, and this adopts the replacement.
    engine.addEngineHook([&popoutTransport, &shellChrome](QQmlEngine* qmlEngine) {
        popoutTransport.setEngine(qmlEngine);
        // Surface pack provider for layer-routed popouts so every surface's
        // DecorationSlot instantiates the active pack chain.
        popoutTransport.setDecorationProvider([&shellChrome]() -> QObject* {
            return shellChrome.decorationComponent();
        });
    });

    // Bar-anchored popouts hang below the bar's reserved band. The popout
    // surface is full-bleed and learns nothing about other surfaces' zones
    // from the compositor, but this engine placed every panel and knows
    // what each reserved. Read live per open, so a reload that changes the
    // bar's thickness is reflected on the next popout.
    // Captures `engine` by reference into a callable the transport holds.
    // Safe by DECLARATION ORDER, which is the only thing keeping it safe:
    // the transport is declared before the engine, so reverse destruction
    // takes the engine down first and then the transport, and nothing can
    // call through this in between. Moving either declaration breaks that
    // silently. There is no symmetric clear because the transport has no
    // teardown hook that runs before its own destructor.
    popoutTransport.setReservedMarginsProvider([&engine](QScreen* screen) {
        return engine.reservedMarginsFor(screen);
    });

    // IpcTarget resolves its router from a property stashed on the engine,
    // so this has to run for every fresh engine, not once at startup.
    // Without it a target of a QML scene warns and stays inert. ShellScene
    // is how the scene gives its functions to the targets of the process.
    engine.addEngineHook([&ipcRouter, &shellScene](QQmlEngine* qmlEngine) {
        PhosphorIpc::IpcEngine::install(qmlEngine, &ipcRouter);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("ShellScene"), &shellScene);
    });
    PhosphorShellApp::holdReloadsWhileLocked(engine, shellScene);
    QObject::connect(&shellScene, &PhosphorShellApp::ShellScene::reloadRequested, &engine,
                     &PhosphorShell::ShellEngine::requestReload);

    // A hot reload destroys the QQmlEngine and every delegate built from it.
    // Drain while that is still safe to touch, rather than discovering it
    // afterwards through dangling QPointers.
    // Context object is `popouts`, the SHORTEST-lived of the two captures
    // (it is declared after the transport, so it is destroyed first).
    // Auto-disconnect has to key on whichever capture dies first, or the
    // lambda outlives one of the references it holds.
    // One body, two triggers. These are the only teardown paths for the
    // popout stack, so defining the work once keeps them from drifting.
    // Both inner transports drain: the socket one holds the bar pocket's
    // open state, which would otherwise survive a reload.
    const auto drainPopouts = [&fileChooserPortal, &popoutTransport, &socketTransport, &popouts] {
        fileChooserPortal.abortAll();
        popouts.closeAll();
        popoutTransport.drain();
        socketTransport.drain();
    };
    QObject::connect(&engine, &PhosphorShell::ShellEngine::aboutToReload, &popouts, drainPopouts);
    QObject::connect(&engine, &PhosphorShell::ShellEngine::aboutToReload, &globalShortcutsPortal,
                     [&globalShortcutsPortal] {
                         globalShortcutsPortal.cancelConfigure();
                     });
    // The launcher goes away with its scene, so it starts no app later.
    QObject::connect(&engine, &PhosphorShell::ShellEngine::aboutToReload, &launcherController,
                     &PhosphorShellApp::LauncherController::cancelStart);
    // A reload with a popout open drains to zero and starts the trim delay
    // while the new scene still builds. Start the delay again when it is up.
    QObject::connect(&engine, &PhosphorShell::ShellEngine::reloaded, &idleHeapTrim,
                     &PhosphorShellApp::IdleHeapTrim::postpone);

    // Surfaces must be gone before the QML engine and the Wayland
    // connection unwind. Without this the transport tears down during
    // static destruction, which is where Qt object graphs misbehave.
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &popouts, drainPopouts);
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &globalShortcutsPortal, [&globalShortcutsPortal] {
        globalShortcutsPortal.cancelConfigure();
    });

    engine.addEngineHook([&popouts](QQmlEngine* qmlEngine) {
        // Context property rather than qmlRegisterSingletonInstance: the
        // Phosphor.Popout URI already belongs to a qt_add_qml_module, and
        // the BarRegistry precedent for re-binding a process-global C++
        // object onto each fresh engine is already proven across reloads.
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("Popouts"), &popouts);
    });

    // Expose the bar widget registry to QML as the BarRegistry context
    // property on every engine the shell builds (startup + each hot reload).
    // Slot.qml mounts each delegate through
    // BarRegistry.createWidgetFor(id, parent).
    engine.addEngineHook([&barController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("BarRegistry"), &barController);
    });

    // The shell QML calls HeapTrim.postpone(). See idleHeapTrim above.
    engine.addEngineHook([&idleHeapTrim](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("HeapTrim"), &idleHeapTrim);
    });

    // The control center's tile registry, bound the same way and for the
    // same reason: ControlCenter mounts each tile through
    // ControlCenterRegistry.createTile(id, parent) on every engine the
    // shell builds, startup and each hot reload alike.
    // Compositor effects, same shape: shell.qml asks for blur behind the
    // bar band through ShellEffects.setBlurBehind.
    engine.addEngineHook([&shellMotion](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("ShellMotion"), &shellMotion);
    });
    engine.addEngineHook([&systemBellController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("SystemBellRegistry"), &systemBellController);
    });
    engine.addEngineHook([&desktopSettings, &desktopParts, &settingsPages](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("DesktopSettings"), &desktopSettings);
        desktopParts.attach(*qmlEngine->rootContext());
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("SettingsPages"), &settingsPages);
    });
    engine.addEngineHook([&shellChrome](QQmlEngine* qmlEngine) {
        // A fresh engine (startup, every hot reload): the decoration
        // Component the previous shell.qml handed over belongs to the old
        // engine, and wrapping it in this one crashes the delegates that
        // read it. Clear it; the new root sets its own on completion.
        shellChrome.setDecorationComponent(nullptr);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("ShellChrome"), &shellChrome);
        // The palette is per engine; a pack's theme colors follow this one.
        shellChrome.setPalette(qmlEngine->singletonInstance<PhosphorTheme::PaletteStore*>(
            QStringLiteral("Phosphor.Theme"), QStringLiteral("PaletteStore")));
    });
    engine.addEngineHook([&shellEffects](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("ShellEffects"), &shellEffects);
    });
    engine.addEngineHook([&phosphorLive](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("CompositorLive"), &phosphorLive);
        if (auto* placementMap = qmlEngine->singletonInstance<PhosphorShell::PlacementMap*>(
                QStringLiteral("Phosphor.Shell"), QStringLiteral("PlacementMap"))) {
            phosphorLive.attachPlacementMap(placementMap);
        }
        phosphorLive.attachWorkspaces(qmlEngine->singletonInstance<PhosphorShell::Workspaces*>(
            QStringLiteral("Phosphor.Shell"), QStringLiteral("Workspaces")));
    });
    engine.addEngineHook([&idleController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("IdleRegistry"), &idleController);
    });
    engine.addEngineHook([&powerPolicy](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("PowerPolicyRegistry"), &powerPolicy);
    });
    engine.addEngineHook([&mprisHost](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("MprisRegistry"), &mprisHost);
    });

    engine.addEngineHook([&controlCenterController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("ControlCenterRegistry"), &controlCenterController);
    });

    // The launcher's results model, bound the same way. shell.qml's
    // launcher popout reads it as `results: LauncherResults`, the same
    // context-property name the launcher demo uses, so the two bind
    // identically. A plain QObject owned by C++, re-installed on every
    // engine the shell builds.
    engine.addEngineHook([&launcherController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("LauncherResults"), launcherController.model());
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("LauncherCatalog"), &launcherController);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("AppRegistry"), launcherController.appStrip());
    });

    // The OSD broker and the toast broker, bound the same way.
    engine.addEngineHook([&osdController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("OsdRegistry"), &osdController);
    });
    engine.addEngineHook([&toastController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);
    });
    // The notification center's retained list, bound the same way. The
    // controller IS the model, so the panel binds it directly as
    // `model: NotificationRegistry` and reads serverActive / unreadCount
    // off the same object.
    engine.addEngineHook([&quickSettings, &airplane, &colorMode, &tileSwitches, &windowGap, &statusIcons,
                          &keepAwake](QQmlEngine* qmlEngine) {
        auto* localized = new PhosphorControl::LocalizedContext(qmlEngine);
        localized->setTranslationContext(QStringLiteral("phosphorshell"));
        qmlEngine->rootContext()->setContextObject(localized);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("Airplane"), &airplane);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("ColorMode"), &colorMode);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("WindowGap"), &windowGap);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("QuickSettings"), &quickSettings);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("TileSwitches"), &tileSwitches);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("KeepAwake"), &keepAwake);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("StatusIcons"), &statusIcons);
        statusIcons.setAudioHost(qmlEngine->singletonInstance<PhosphorServicePipeWire::PipeWireHost*>(
            "Phosphor.Service.PipeWire", "PipeWireHost"));
    });
    // The host of the scene, which the status icons connect.
    engine.addEngineHook([&audioControl](QQmlEngine* qmlEngine) {
        audioControl.setHost(qmlEngine->singletonInstance<PhosphorServicePipeWire::PipeWireHost*>(
            "Phosphor.Service.PipeWire", "PipeWireHost"));
    });
    engine.addEngineHook([&notificationController, &notificationRules](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), &notificationController);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("NotificationRulesRegistry"), &notificationRules);
    });
    QObject::connect(&notificationController, &PhosphorShellApp::NotificationController::notificationArrived,
                     &toastController, &PhosphorShellApp::ToastController::show);
    QObject::connect(&notificationController, &PhosphorShellApp::NotificationController::notificationUpdated,
                     &toastController, &PhosphorShellApp::ToastController::update);
    QObject::connect(&notificationController, &PhosphorShellApp::NotificationController::notificationRemoved,
                     &toastController, &PhosphorShellApp::ToastController::remove);
    QObject::connect(&notificationController, &PhosphorShellApp::NotificationController::dismissAllArrivals,
                     &toastController, &PhosphorShellApp::ToastController::clear);
    const auto syncNotificationCounts = [&notificationController, &launcherController] {
        launcherController.appStrip()->setNotificationCounts(notificationController.unreadCountsByApp());
    };
    QObject::connect(&notificationController, &PhosphorShellApp::NotificationController::entriesChanged,
                     &launcherController, syncNotificationCounts);
    syncNotificationCounts();
    launcherController.attachCompositorLive(&phosphorLive);
    QObject::connect(&phosphorLive, &PhosphorShellApp::PhosphorLiveController::workspacesChanged, &launcherController,
                     [&phosphorLive, &launcherController] {
                         const int activeWs =
                             phosphorLive.activeWorkspace() > 0 ? phosphorLive.activeWorkspace() - 1 : -1;
                         launcherController.appStrip()->setActiveWorkspace(activeWs);
                     });

    // The polkit agent owner and the picker's open state, bound the same
    // way: the per-screen dim overlays and picker strips are
    // PerScreenPanels delegates, and the polkit popout is built against
    // the root context.
    engine.addEngineHook([&polkitController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("PolkitRegistry"), &polkitController);
    });
    engine.addEngineHook([&pickerController](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("PickerRegistry"), &pickerController);
    });
    engine.addEngineHook([&fileChooserPortal](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("FileChooserRegistry"), &fileChooserPortal);
    });
    engine.addEngineHook([&inhibitPortal](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("InhibitRegistry"), &inhibitPortal);
    });
    engine.addEngineHook([&sessionEnd, &lockScreenEnd](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("SessionEndRegistry"), &sessionEnd);
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("LockScreenEndRegistry"), &lockScreenEnd);
    });
    engine.addEngineHook([&globalShortcutsPortal](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("GlobalShortcutsRegistry"), &globalShortcutsPortal);
    });
    engine.addEngineHook([&addressOpener](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("AddressOpener"), &addressOpener);
    });
    engine.addEngineHook([&whatsNew](QQmlEngine* qmlEngine) {
        qmlEngine->rootContext()->setContextProperty(QStringLiteral("WhatsNew"), &whatsNew);
    });

    // The palette the picker committed last time. PaletteStore is a
    // per-engine QML singleton that starts at the built-in defaults, so
    // every fresh engine (startup and each hot reload) loads the
    // committed file, when there is one, and watches it from then on.
    // The path is the picker's own convention (RetintController writes
    // it on Apply); without the file the defaults stand.
    engine.addEngineHook([](QQmlEngine* qmlEngine) {
        const QString palettePath = PhosphorShellPicker::RetintController::defaultPersistPath();
        if (!QFileInfo::exists(palettePath)) {
            return;
        }
        auto* store = qmlEngine->singletonInstance<PhosphorTheme::PaletteStore*>(QStringLiteral("Phosphor.Theme"),
                                                                                 QStringLiteral("PaletteStore"));
        if (!store) {
            qCWarning(lcShell) << "Phosphor.Theme's PaletteStore is not available; the committed palette at"
                               << palettePath << "was not loaded";
            return;
        }
        if (!store->loadFromFile(palettePath)) {
            qCWarning(lcShell) << "the committed palette at" << palettePath << "did not load; using the defaults";
        }
    });

    // A failure after the initial load is not fatal to the process: the
    // engine tears down, re-arms its watcher and recovers on the next save or
    // screen change. But a monitor hotplug can drive that path, and without
    // this the shell would sit there with no surfaces, no engine and nothing
    // in its own log category saying why. The engine fails loudly precisely
    // so its embedder can react.
    QObject::connect(&engine, &PhosphorShell::ShellEngine::failed, &app, [&phosphorLive](const QString& reason) {
        qCCritical(lcShell) << "shell engine failed:" << reason << "— the shell is now headless until the next reload";
        // The lock screen is a part of the scene.
        phosphorLive.setClaimsIdle(false);
    });
    QObject::connect(&engine, &PhosphorShell::ShellEngine::reloaded, &phosphorLive, [&phosphorLive] {
        phosphorLive.setClaimsIdle(true);
    });

    engine.addEngineHook([&engine, &shellChrome, &launcherController, &appearanceMotionEnabled,
                          &syncBellReducedMotion](QQmlEngine* qmlEngine) {
        auto* appearance = qmlEngine->singletonInstance<PhosphorTheme::AppearanceStore*>(
            QStringLiteral("Phosphor.Theme"), QStringLiteral("AppearanceStore"));
        if (appearance) {
            launcherController.attachAppearanceStore(appearance);
            auto syncAppearanceMotion = [appearance, &appearanceMotionEnabled, &syncBellReducedMotion] {
                appearanceMotionEnabled = appearance->values().value(QStringLiteral("motion"), true).toBool();
                syncBellReducedMotion();
            };
            syncAppearanceMotion();
            QObject::connect(appearance, &PhosphorTheme::AppearanceStore::changed, qmlEngine, syncAppearanceMotion);
            auto* global = qvariant_cast<PhosphorShell::ShellGlobal*>(
                qmlEngine->rootContext()->contextProperty(QStringLiteral("PhosphorShell")));
            if (global) {
                auto* wallpaper = global->wallpaper();
                // The old wallpaper file moves to the appearance one time, so
                // that a user can go back to the default wallpaper. A preview
                // is not saved, so the file stays until a later start.
                const auto seed = wallpaper->appearanceSeed();
                if (!seed.isEmpty() && !appearance->editing()
                    && (!appearance->values().value(QStringLiteral("wallpapers")).toMap().isEmpty()
                        || appearance->setValue(QStringLiteral("wallpapers"), seed)))
                    wallpaper->dropAppearanceSeed();
                const auto syncWallpaper = [appearance, wallpaper] {
                    const auto values = appearance->values();
                    wallpaper->setAppearance(values.value(QStringLiteral("wallpapers")).toMap(),
                                             values.value(QStringLiteral("paletteScreen")).toString());
                };
                syncWallpaper();
                QObject::connect(appearance, &PhosphorTheme::AppearanceStore::changed, qmlEngine, syncWallpaper);
            }
            shellChrome.setAppearance(appearance->values());
            QObject::connect(appearance, &PhosphorTheme::AppearanceStore::changed, qmlEngine,
                             [appearance, &shellChrome] {
                                 shellChrome.setAppearance(appearance->values());
                             });
            QObject::connect(appearance, &PhosphorTheme::AppearanceStore::geometryChanged, qmlEngine, [&engine] {
                engine.requestReload();
            });
        }
    });

    if (!engine.load(shellUrl)) {
        return 1;
    }

    // The portal backends go on the bus only now, when the event loop starts
    // at once. The load is synchronous, and the host answers on this thread.
    // The frontend asks this backend first for each Settings call of every
    // app, and the platform theme of Qt does a blocking ReadAll when an app
    // starts. Before the name is on the bus, such a call fails at once and
    // the frontend goes on to the next backend. After it, the call waits
    // until this thread answers. Nothing in the load needs the name: the
    // FileChooser, Inhibit, GlobalShortcuts, Screenshot, and ScreenCast portals
    // follow registeredChanged.
    settingsPortal.registerPortal();
    if (portalHost.registerPortal()) {
        globalShortcutsPortal.start();
    } else if (qEnvironmentVariable("LAMBENT_REQUIRE_PORTAL_BUS") == QLatin1String("1")) {
        qCCritical(lcShell) << "Could not register portal bus name while LAMBENT_REQUIRE_PORTAL_BUS=1. Exiting.";
        return 1;
    }
    // The scene is there now, so it can show a mistake that is in one of the files. After a restart in a locked
    // session, only the compositor knows of the lock, so its first answer comes before that.
    QTimer lockAnswer;
    const auto followFiles = [&] {
        lockAnswer.stop();
        const auto follow = [&](auto& settings) {
            PhosphorShellApp::followSettingsFile(settings, shellScene, engine, notificationController);
        };
        follow(*PhosphorTheme::AppearanceStore::create(nullptr, nullptr));
        follow(notificationRules);
        follow(idleController.config());
        follow(powerPolicy.config());
        follow(systemBellController.config());
        follow(quickSettings.nightLightConfig());
        follow(desktopSettings.config());
        // It renders the templates now.
        appearanceTemplateFanout.setManifestPath(PhosphorTheme::TemplateFanout::defaultManifestPath());
        follow(appearanceTemplateFanout);
    };
    if (!phosphorLive.available() || phosphorLive.sessionStatusKnown()) {
        followFiles();
    } else {
        QObject::connect(&phosphorLive, &PhosphorShellApp::PhosphorLiveController::sessionStatusChanged, &lockAnswer,
                         [&lockAnswer, followFiles] {
                             if (lockAnswer.isActive()) {
                                 followFiles();
                             }
                         });
        // A compositor that does not answer does not keep the files away.
        QObject::connect(&lockAnswer, &QTimer::timeout, &lockAnswer, followFiles);
        lockAnswer.setSingleShot(true);
        lockAnswer.start(5000);
    }

    const int result = app.exec();
    // A clean shutdown withdraws the appearance: each app goes back to its
    // own colors, and the portal tells its clients the values of the next
    // backend. After a crash nothing is sent, and the apps keep the last
    // colors. The event loop has ended, and both need it: the routers
    // deliver from it, and the frontend answers the portal's reads by asking
    // this backend first. So run it for WithdrawMs.
    //
    // Only Settings answers meanwhile. A FileChooser, Inhibit,
    // GlobalShortcuts, Screenshot, or ScreenCast call would start a picker, an
    // inhibition, a binding, or a capture in a shell that stops.
    portalHost.removeInterface(QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface));
    portalHost.removeInterface(QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface));
    portalHost.removeInterface(QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface));
    portalHost.removeInterface(QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface));
    portalHost.removeInterface(QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface));
    QElapsedTimer withdrawal;
    withdrawal.start();
    appearanceFeed.stop();
    appearanceRouter.stop(PhosphorIpc::IpcRouter::StopMode::Flush, WithdrawMs);
    ipcRouter.stop(PhosphorIpc::IpcRouter::StopMode::Flush, WithdrawMs);
    settingsPortal.settle(WithdrawMs);
    // The routers deliver from the event loop, and they tell no one when
    // they are done. So the loop runs for the rest of WithdrawMs, also when
    // the portal had nothing to wait for.
    const qint64 left = WithdrawMs - withdrawal.elapsed();
    if (left > 0) {
        QEventLoop delivery;
        QTimer::singleShot(int(left), &delivery, &QEventLoop::quit);
        delivery.exec();
    }
    // A signal goes to the bus daemon from a queue of the connection. One
    // blocking call that the daemon answers comes after the last
    // SettingChanged, so that one is written before the process exits.
    portalHost.connection().call(
        QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                       QStringLiteral("org.freedesktop.DBus.Peer"), QStringLiteral("Ping")),
        QDBus::Block, WithdrawMs);
    // The event loop ran again after aboutToQuit drained the popouts, and a
    // request in that time can have opened one. Drain them once more before
    // the engine goes.
    drainPopouts();
    return result;
}
