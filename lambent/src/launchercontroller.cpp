// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "LauncherController.h"

#include "AppStarter.h"
#include "PhosphorLiveController.h"
#include "PhosphorShellI18n.h"

#include <PhosphorIdentity/WindowId.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorServiceClipboard/ClipboardService.h>
#include <PhosphorShell/Toplevels.h>
#include <PhosphorShell/PlacementMap.h>
#include <PhosphorShell/Workspaces.h>
#include <PhosphorShellLauncher/AppStripModel.h>
#include <PhosphorShellLauncher/ActionsProvider.h>
#include <PhosphorShellLauncher/AppsProvider.h>
#include <PhosphorShellLauncher/CalculatorProvider.h>
#include <PhosphorShellLauncher/ClipboardProvider.h>
#include <PhosphorShellLauncher/CommandProvider.h>
#include <PhosphorShellLauncher/EmojiProvider.h>
#include <PhosphorShellLauncher/LauncherModel.h>
#include <PhosphorShellLauncher/WindowsProvider.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QMetaMethod>
#include <QMetaObject>
#include <QScopedValueRollback>
#include <QScreen>
#include <QTimer>
#include <QLoggingCategory>

#include <memory>
#include <algorithm>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcLauncher, "phosphorshell.launcher")

[[nodiscard]] QString displayAppName(const QString& rawAppId)
{
    QString cleaned = rawAppId.trimmed();
    if (cleaned.endsWith(QLatin1String(".desktop"), Qt::CaseInsensitive)) {
        cleaned.chop(8);
    }
    QString shortName = PhosphorIdentity::WindowId::deriveShortName(cleaned);
    if (!shortName.isEmpty()) {
        shortName[0] = shortName[0].toUpper();
    }
    return shortName;
}
} // namespace

namespace PhosphorShellApp {

using PhosphorRegistry::ILauncherProvider;

FunctionProviderFactory::FunctionProviderFactory(QString id, QString displayName, QStringList capabilities,
                                                 Create create)
    : m_id(std::move(id))
    , m_displayName(std::move(displayName))
    , m_capabilities(std::move(capabilities))
    , m_create(std::move(create))
{
}

QString FunctionProviderFactory::id() const
{
    return m_id;
}

QString FunctionProviderFactory::displayName() const
{
    return m_displayName;
}

QStringList FunctionProviderFactory::capabilities() const
{
    return m_capabilities;
}

ILauncherProvider* FunctionProviderFactory::createProvider(QObject* parent)
{
    return m_create ? m_create(parent) : nullptr;
}

LauncherController::LauncherController(QObject* parent)
    : QObject(parent)
    , m_clipboard(new PhosphorServiceClipboard::ClipboardService(this))
    , m_toplevels(new PhosphorShell::Toplevels(this))
    , m_model(new PhosphorShellLauncher::LauncherModel(this))
    , m_appStrip(new PhosphorShellLauncher::AppStripModel(this))
{
    // STARTUP COST, stated because this runs before the first frame.
    // Every provider is materialized here rather than on first open, so
    // that opening the launcher is instant: a user pressing the shortcut
    // does not wait for an applications scan. The two costs that buys
    // are the clipboard service's constructor, which reads persisted
    // history from disk and binds a Wayland data-control source, and the
    // applications provider's first scan. The scan is already posted to
    // the event loop rather than run inline, so it lands after the first
    // frame; the clipboard service is not, and moving it would mean
    // teaching the provider to attach to a service that arrives later.
    //
    // Registration order is the pill order and the tie-break between
    // providers with equal best scores. Capabilities are advisory (nothing
    // enforces them), declared so the built-ins exercise the manifest
    // surface a plugin will.
    const auto reg = [this](const QString& id, const QString& name, const QString& capability,
                            FunctionProviderFactory::Create create) {
        m_registry.registerFactory(
            std::make_shared<FunctionProviderFactory>(id, name, QStringList{capability}, std::move(create)));
    };
    reg(QStringLiteral("apps"), QCoreApplication::translate("PhosphorShellLauncher", "Applications"),
        QStringLiteral("apps.launch"), [this](QObject* p) {
            m_apps = new PhosphorShellLauncher::AppsProvider(p);
            m_apps->setListOnEmptyQuery(true);
            return m_apps;
        });
    reg(QStringLiteral("windows"), QCoreApplication::translate("PhosphorShellLauncher", "Windows"),
        QStringLiteral("windows.activate"), [this](QObject* p) {
            m_windows = new PhosphorShellLauncher::WindowsProvider(m_toplevels->model(), p);
            return m_windows;
        });
    reg(QStringLiteral("calculator"), QCoreApplication::translate("PhosphorShellLauncher", "Calculator"),
        QStringLiteral("clipboard.write"), [](QObject* p) {
            return new PhosphorShellLauncher::CalculatorProvider(p);
        });
    reg(QStringLiteral("clipboard"), QCoreApplication::translate("PhosphorShellLauncher", "Clipboard"),
        QStringLiteral("clipboard.read"), [this](QObject* p) {
            return new PhosphorShellLauncher::ClipboardProvider(m_clipboard, p);
        });
    // Before the emoji: "lock" is the whole name of an emoji, and the user
    // finds "Lock the screen" with the same word.
    reg(QStringLiteral("shell-actions"), QCoreApplication::translate("PhosphorShellLauncher", "Actions"),
        QStringLiteral("shell.actions"), [this](QObject* p) {
            using Action = PhosphorShellLauncher::ActionsProvider::Action;
            // No action here stops work: Restart and Shut down stay in the
            // power menu, which asks for a second press.
            auto* actions = new PhosphorShellLauncher::ActionsProvider(
                {
                    Action{QStringLiteral("lock"), PhosphorI18n::tr("Lock the screen"),
                           QStringLiteral("object-locked")},
                    Action{QStringLiteral("quick-settings"), PhosphorI18n::tr("Open quick settings"),
                           QStringLiteral("configure")},
                    Action{QStringLiteral("notifications"), PhosphorI18n::tr("Open notifications"),
                           QStringLiteral("notifications")},
                    Action{QStringLiteral("appearance"), PhosphorI18n::tr("Change the appearance"),
                           QStringLiteral("color-palette")},
                    Action{QStringLiteral("shortcuts"), PhosphorI18n::tr("Show the shortcuts"),
                           QStringLiteral("input-keyboard")},
                    Action{QStringLiteral("whats-new"), PhosphorI18n::tr("What is new"),
                           QStringLiteral("dialog-information")},
                    Action{QStringLiteral("power"), PhosphorI18n::tr("Open the power menu"),
                           QStringLiteral("system-shutdown")},
                },
                p);
            connect(actions, &PhosphorShellLauncher::ActionsProvider::triggered, this,
                    &LauncherController::actionTriggered);
            return actions;
        });
    reg(QStringLiteral("emoji"), QCoreApplication::translate("PhosphorShellLauncher", "Emoji"),
        QStringLiteral("clipboard.write"), [this](QObject* p) {
            m_emoji = new PhosphorShellLauncher::EmojiProvider(p);
            m_emoji->setStateFilePath(PhosphorPaths::appConfigDir() + QStringLiteral("/emoji-state.json"));
            const QPointer<PhosphorServiceClipboard::ClipboardService> clipboard(m_clipboard);
            m_emoji->setClipboardWriter([clipboard](const QString& text) {
                if (text.isEmpty()) {
                    return false;
                }
                if (clipboard && clipboard->copyText(text)) {
                    return true;
                }
                if (auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
                    if (QClipboard* qtClipboard = gui->clipboard()) {
                        qtClipboard->setText(text);
                        return true;
                    }
                }
                return false;
            });
            return m_emoji.data();
        });
    reg(QStringLiteral("command"), QCoreApplication::translate("PhosphorShellLauncher", "Run Command"),
        QStringLiteral("process.spawn"), [this](QObject* p) {
            m_commands = new PhosphorShellLauncher::CommandProvider(p);
            return m_commands;
        });

    for (const QString& id : m_registry.ids()) {
        const auto factory = m_registry.factory(id);
        if (!factory) {
            continue;
        }
        ILauncherProvider* provider = factory->createProvider(m_model);
        if (!provider) {
            qCInfo(lcLauncher) << "provider" << id << "unavailable in this environment";
            continue;
        }
        m_model->addProvider(provider);
    }
    m_appStrip->setAppsProvider(m_apps);
    if (m_windows) {
        m_windows->setAppsProvider(m_apps);
        connect(m_windows, &PhosphorShellLauncher::WindowsProvider::nativeWindowActivated, this,
                [this](const QString& id) {
                    if (m_usingCompositorWindows && m_compositorLive && m_compositorLive->connected()) {
                        m_compositorLive->focusWindow(id);
                        return;
                    }
                    if (m_usingToplevelFallback) {
                        if (QObject* toplevel = m_toplevelFallbackObjects.value(id).data()) {
                            QMetaObject::invokeMethod(toplevel, "activate");
                        }
                        return;
                    }
                    if (auto* map = m_windowMaps.value(id)) {
                        map->activateNavigationWindow(id);
                    }
                });
    }
    connect(m_appStrip, &PhosphorShellLauncher::AppStripModel::pinnedIdsChanged, this, [this] {
        if (m_syncingPinned) {
            return;
        }
        m_pinnedIds = m_appStrip->pinnedIds();
        persistPinnedIds();
        Q_EMIT pinnedApplicationsChanged();
    });
    if (m_toplevels->isSupported()) {
        m_appStrip->setToplevelModel(m_toplevels->model());
    }
    connect(m_apps, &PhosphorShellLauncher::AppsProvider::entriesChanged, this,
            &LauncherController::pinnedApplicationsChanged);
    connect(this, &LauncherController::pinnedApplicationsChanged, this, &LauncherController::syncStartPage);
    syncStartPage();
    if (!m_toplevels->isSupported()) {
        m_placement = new PhosphorShell::PlacementMap(this);
        auto* refreshTimer = new QTimer(this);
        refreshTimer->setSingleShot(true);
        refreshTimer->setInterval(16);
        const auto schedule = [refreshTimer] {
            refreshTimer->start();
        };
        connect(refreshTimer, &QTimer::timeout, this, &LauncherController::refreshNativeWindows);
        auto* desktops = m_placement->workspaces();
        connect(desktops, &PhosphorShell::Workspaces::countChanged, this, schedule);
        connect(desktops, &PhosphorShell::Workspaces::activeChanged, this, schedule);
        connect(desktops->model(), &QAbstractItemModel::dataChanged, this, schedule);
        connect(qGuiApp, &QGuiApplication::screenAdded, this, schedule);
        connect(qGuiApp, &QGuiApplication::screenRemoved, this, schedule);
        connect(m_appStrip, &PhosphorShellLauncher::AppStripModel::nativeWindowActivateRequested, this,
                [this](const QString& id) {
                    if (auto* map = m_windowMaps.value(id)) {
                        map->activateNavigationWindow(id);
                    }
                });
        refreshTimer->start();
    }
    qCDebug(lcLauncher) << "launcher ready with" << m_model->providerObjects().size() << "provider(s)";
}

LauncherController::~LauncherController()
{
    m_usingCompositorWindows = false;
    m_usingToplevelFallback = false;
    if (m_compositorLive) {
        disconnect(m_compositorLive, nullptr, this, nullptr);
        if (m_placement) {
            m_compositorLive->detachPlacementMap(m_placement);
        }
        m_compositorLive.clear();
    }
}

PhosphorShellLauncher::LauncherModel* LauncherController::model() const
{
    return m_model;
}

PhosphorShellLauncher::AppStripModel* LauncherController::appStrip() const
{
    return m_appStrip;
}

const PhosphorShellLauncher::AppsProvider& LauncherController::apps() const
{
    return *m_apps;
}

PhosphorShellLauncher::EmojiProvider* LauncherController::emojiProvider() const
{
    return m_emoji.data();
}

PhosphorShellLauncher::WindowsProvider* LauncherController::windowsProvider() const
{
    return m_windows;
}

PhosphorServiceClipboard::ClipboardService* LauncherController::clipboard() const
{
    return m_clipboard;
}

PhosphorShell::PlacementMap* LauncherController::placementMap() const
{
    return m_placement;
}

void LauncherController::attachCompositorLive(PhosphorLiveController* compositorLive)
{
    if (m_compositorLive == compositorLive) {
        return;
    }
    if (m_compositorLive) {
        disconnect(m_compositorLive, nullptr, this, nullptr);
        if (m_placement) {
            m_compositorLive->detachPlacementMap(m_placement);
        }
    }
    m_compositorLive = compositorLive;
    if (m_compositorLive) {
        if (m_placement) {
            m_compositorLive->attachPlacementMap(m_placement);
        }
        connect(m_compositorLive, &PhosphorLiveController::connectedChanged, this,
                &LauncherController::syncCompositorWindows);
        connect(m_compositorLive, &PhosphorLiveController::windowsChanged, this,
                &LauncherController::syncCompositorWindows);
        connect(m_compositorLive, &PhosphorLiveController::workspacesChanged, this,
                &LauncherController::syncCompositorWindows);
        connect(m_compositorLive, &PhosphorLiveController::snapshotChanged, this,
                &LauncherController::syncCompositorWindows);
        connect(m_compositorLive, &QObject::destroyed, this, [this] {
            m_compositorLive.clear();
            if (m_placement) {
                m_placement->setWindowMetadataSnapshot({});
            }
            syncCompositorWindows();
        });
    }
    syncCompositorWindows();
}

void LauncherController::attachAppearanceStore(PhosphorTheme::AppearanceStore* store)
{
    if (m_appearance == store) {
        return;
    }
    if (m_appearance) {
        disconnect(m_appearance, nullptr, this, nullptr);
    }
    m_appearance = store;
    if (!m_appearance) {
        return;
    }
    syncFromAppearance();
    connect(m_appearance, &PhosphorTheme::AppearanceStore::changed, this, &LauncherController::syncFromAppearance);
}

void LauncherController::syncFromAppearance()
{
    if (!m_appearance) {
        return;
    }
    const QVariantMap vals = m_appearance->values();
    m_appStrip->setScope(vals.value(QStringLiteral("appsScope")).toString());
    m_appStrip->setGrouping(vals.value(QStringLiteral("appsGrouping")).toString());
    QStringList nextPinned;
    for (const QVariant& item : vals.value(QStringLiteral("pinnedApps")).toList()) {
        const QString id = item.toString().trimmed();
        if (!id.isEmpty() && !nextPinned.contains(id)) {
            nextPinned.append(id);
        }
    }
    m_syncingPinned = true;
    m_appStrip->setPinnedIds(nextPinned);
    m_syncingPinned = false;
    if (m_pinnedIds != nextPinned) {
        m_pinnedIds = std::move(nextPinned);
        Q_EMIT pinnedApplicationsChanged();
    }
}

// The start page has the pinned apps and then the windows.
void LauncherController::syncStartPage()
{
    m_apps->setPinnedIds(m_pinnedIds);
    m_model->setPinnedApps(m_pinnedIds);
}

void LauncherController::persistPinnedIds()
{
    if (!m_appearance) {
        return;
    }
    QVariantList list;
    list.reserve(m_pinnedIds.size());
    for (const QString& id : std::as_const(m_pinnedIds)) {
        list.append(id);
    }
    if (!m_appearance->setValue(QStringLiteral("pinnedApps"), list)) {
        syncFromAppearance();
    }
}

bool LauncherController::knowsApp(const QString& id) const
{
    // The same match as AppStripModel, which keeps its own to itself.
    static const QString suffix = QStringLiteral(".desktop");
    QString wanted = id.trimmed();
    if (wanted.endsWith(suffix, Qt::CaseInsensitive)) {
        wanted.chop(suffix.size());
    }
    if (wanted.isEmpty()) {
        return false;
    }
    const auto lastPart = [](const QString& name) {
        return name.sliced(name.lastIndexOf(u'.') + 1);
    };
    const auto entries = m_apps->entries();
    for (const auto& entry : entries) {
        if (entry.id.compare(wanted, Qt::CaseInsensitive) == 0
            || entry.startupWMClass.compare(wanted, Qt::CaseInsensitive) == 0
            || lastPart(entry.id).compare(lastPart(wanted), Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    // An app with no desktop file that has a window.
    return m_appStrip->appById(wanted).value(QStringLiteral("running")).toBool();
}

QString LauncherController::appName(const QString& id) const
{
    if (id.isEmpty()) {
        return {};
    }
    // Not by the last part, as above: a wrong name is worse than none.
    const auto entries = m_apps->entries();
    for (const auto& entry : entries) {
        if (entry.id.compare(id, Qt::CaseInsensitive) == 0
            || entry.startupWMClass.compare(id, Qt::CaseInsensitive) == 0) {
            return entry.name;
        }
    }
    return {};
}

QVariantList LauncherController::pinnedApplications() const
{
    QVariantList result;
    const auto entries = m_apps->entries();
    for (const auto& id : m_pinnedIds) {
        for (const auto& entry : entries) {
            if (entry.id.compare(id, Qt::CaseInsensitive) == 0) {
                result.append(QVariantMap{{QStringLiteral("id"), entry.id},
                                          {QStringLiteral("name"), entry.name},
                                          {QStringLiteral("iconName"), entry.icon}});
                break;
            }
        }
    }
    return result;
}

bool LauncherController::isPinned(const QString& id) const
{
    return m_appStrip->isPinned(id);
}

void LauncherController::togglePinned(const QString& id)
{
    const auto entries = m_apps->entries();
    const auto it = std::find_if(entries.cbegin(), entries.cend(), [&id](const auto& entry) {
        return entry.id.compare(id, Qt::CaseInsensitive) == 0;
    });
    if (it == entries.cend()) {
        return;
    }
    m_appStrip->togglePinned(it->id);
}

void LauncherController::attachAppStarter(AppStarter* starter)
{
    m_starter = starter;
    connect(starter, &AppStarter::lookedUp, this, [this](quint64 number, bool canStart) {
        if (number != m_start) {
            return;
        }
        m_start = 0;
        if (canStart) {
            Q_EMIT appStarted();
        }
    });
    m_apps->setLaunchCallback([this](const PhosphorShellLauncher::DesktopEntry& entry) {
        startForLauncher(entry);
        return false;
    });
    m_appStrip->setLaunchCallback([this](const PhosphorShellLauncher::DesktopEntry& entry) {
        if (m_isForLauncher) {
            startForLauncher(entry);
            return false;
        }
        m_starter->start(entry);
        return true;
    });
    m_commands->setTerminalCommand(starter->options().terminalCommand);
    m_commands->setRemovedVariables(starter->options().removedVariables);
}

void LauncherController::startForLauncher(const PhosphorShellLauncher::DesktopEntry& entry)
{
    const quint64 number = m_starter->start(entry);
    // The launcher starts one app. Another choice takes the place of one that still waits.
    if (number != m_start) {
        cancelStart();
    }
    m_start = number;
}

void LauncherController::cancelStart()
{
    if (m_start != 0) {
        m_starter->cancel(std::exchange(m_start, 0));
    }
}

bool LauncherController::launchPinned(const QString& id)
{
    if (!isPinned(id)) {
        return false;
    }
    const QScopedValueRollback isForLauncher(m_isForLauncher, true);
    return m_appStrip->launchApp(id);
}

void LauncherController::refreshNativeWindows()
{
    if (!m_placement) {
        return;
    }
    QVariantList windows;
    m_windowMaps.clear();
    auto* desktops = m_placement->workspaces();
    for (auto* screen : QGuiApplication::screens()) {
        for (int desktop = 0; desktop < desktops->count(); ++desktop) {
            auto* map = m_placement->forScreenDesktop(screen->name(), desktop);
            if (!m_watchedMaps.contains(map)) {
                m_watchedMaps.insert(map);
                connect(map, &PhosphorShell::PlacementMapScreen::windowsChanged, this,
                        &LauncherController::refreshNativeWindows, Qt::QueuedConnection);
            }
            const QString workspace =
                desktops->model()
                    ->data(desktops->model()->index(desktop, 0), PhosphorShell::WorkspaceListModel::NameRole)
                    .toString();
            for (const QVariant& value : map->windows()) {
                QVariantMap window = value.toMap();
                const QString id = window.value(QStringLiteral("windowId")).toString();
                if (id.isEmpty() || m_windowMaps.contains(id)) {
                    continue;
                }
                m_windowMaps.insert(id, map);
                QString app = window.value(QStringLiteral("appId")).toString().section(u'.', -1);
                if (!app.isEmpty()) {
                    app[0] = app[0].toUpper();
                }
                window.insert(QStringLiteral("subtitle"), QString(app + QStringLiteral(" · ") + workspace));
                window.insert(QStringLiteral("workspace"), desktop);
                windows.append(window);
            }
        }
    }
    if (!m_usingCompositorWindows && m_windows) {
        m_windows->setNativeWindows(windows);
    }
    const int activeWs = desktops->activeIndex() > 0 ? desktops->activeIndex() - 1 : -1;
    m_appStrip->setActiveWorkspace(activeWs);
    m_appStrip->setNativeWindows(windows);
}

void LauncherController::syncCompositorWindows()
{
    if (!m_windows) {
        return;
    }
    if (!m_compositorLive || !m_compositorLive->connected() || !m_compositorLive->hasSnapshot()) {
        if (!m_usingCompositorWindows) {
            return;
        }
        m_usingCompositorWindows = false;
        if (m_placement) {
            refreshNativeWindows();
        } else {
            m_usingToplevelFallback = true;
            ensureToplevelFallbackConnected();
            refreshToplevelFallbackWindows();
        }
        return;
    }

    QHash<int, QString> workspaceNames;
    const QVariantList workspaces = m_compositorLive->workspaces();
    for (const QVariant& item : workspaces) {
        const QVariantMap ws = item.toMap();
        const int number = ws.value(QStringLiteral("number")).toInt();
        if (number <= 0) {
            continue;
        }
        const QString name = ws.value(QStringLiteral("name")).toString().trimmed();
        workspaceNames.insert(number, name.isEmpty() ? QString::number(number) : name);
    }

    QVariantList nativeWindows;
    QSet<QString> seenIds;
    const QVariantList compositorWindows = m_compositorLive->windows();
    nativeWindows.reserve(compositorWindows.size());
    for (const QVariant& item : compositorWindows) {
        const QVariantMap win = item.toMap();
        if (win.contains(QStringLiteral("mapped")) && !win.value(QStringLiteral("mapped")).toBool()) {
            continue;
        }
        const QString windowId = PhosphorLiveController::resolveWindowId(win);
        if (windowId.isEmpty() || seenIds.contains(windowId)) {
            continue;
        }
        seenIds.insert(windowId);

        const QString appId = win.value(QStringLiteral("appId")).toString();
        const QString title = win.value(QStringLiteral("title")).toString();
        const QString iconName = win.value(QStringLiteral("iconName")).toString();
        const int wsNum = win.value(QStringLiteral("workspace")).toInt();
        const QString wsName = workspaceNames.value(wsNum);

        const QString app = displayAppName(appId);
        QString subtitle = app;
        if (!wsName.isEmpty()) {
            subtitle = subtitle.isEmpty() ? wsName : QString(subtitle + QStringLiteral(" · ") + wsName);
        }

        QVariantMap entry{
            {QStringLiteral("windowId"), windowId},
            {QStringLiteral("title"), title},
            {QStringLiteral("appId"), appId},
            {QStringLiteral("subtitle"), subtitle},
            {QStringLiteral("focused"), win.value(QStringLiteral("focused")).toBool()},
        };
        if (!iconName.isEmpty()) {
            entry.insert(QStringLiteral("iconName"), iconName);
        }
        if (wsNum > 0) {
            entry.insert(QStringLiteral("workspace"), wsNum - 1);
        }
        nativeWindows.append(std::move(entry));
    }

    m_usingToplevelFallback = false;
    m_toplevelFallbackObjects.clear();
    m_usingCompositorWindows = true;
    m_windows->setNativeWindows(nativeWindows);
}

void LauncherController::ensureToplevelFallbackConnected()
{
    if (m_toplevelFallbackConnected || !m_toplevels || !m_toplevels->model()) {
        return;
    }
    m_toplevelFallbackConnected = true;
    auto* model = m_toplevels->model();
    const auto refresh = [this] {
        if (m_usingToplevelFallback) {
            refreshToplevelFallbackWindows();
        }
    };
    connect(model, &QAbstractItemModel::rowsInserted, this, refresh);
    connect(model, &QAbstractItemModel::rowsRemoved, this, refresh);
    connect(model, &QAbstractItemModel::modelReset, this, refresh);
    connect(model, &QAbstractItemModel::dataChanged, this, refresh);
    connect(model, &QAbstractItemModel::rowsMoved, this, refresh);
    connect(model, &QAbstractItemModel::layoutChanged, this, refresh);
}

void LauncherController::refreshToplevelFallbackWindows()
{
    if (!m_windows || !m_usingToplevelFallback) {
        return;
    }
    m_toplevelFallbackObjects.clear();
    QVariantList fallbackWindows;
    QAbstractItemModel* model = m_toplevels ? m_toplevels->model() : nullptr;
    if (model) {
        const int rows = model->rowCount();
        fallbackWindows.reserve(rows);
        for (int row = 0; row < rows; ++row) {
            QObject* obj =
                model->data(model->index(row, 0), PhosphorShell::ToplevelListModel::ToplevelRole).value<QObject*>();
            if (!obj || obj->property("closed").toBool()) {
                continue;
            }
            if (!m_watchedFallbackToplevels.contains(obj)) {
                m_watchedFallbackToplevels.insert(obj);
                connect(obj, &QObject::destroyed, this, [this, obj] {
                    m_watchedFallbackToplevels.remove(obj);
                });
                const QMetaObject* meta = obj->metaObject();
                const QMetaMethod refreshSlot =
                    metaObject()->method(metaObject()->indexOfSlot("refreshToplevelFallbackWindows()"));
                const auto connectIfPresent = [this, obj, meta, &refreshSlot](const char* sig) {
                    const int idx = meta->indexOfSignal(sig);
                    if (idx >= 0 && refreshSlot.isValid()) {
                        connect(obj, meta->method(idx), this, refreshSlot);
                    }
                };
                connectIfPresent("titleChanged()");
                connectIfPresent("appIdChanged()");
                connectIfPresent("iconNameChanged()");
                connectIfPresent("closedChanged()");
            }
            const QString id = QString::number(reinterpret_cast<quintptr>(obj));
            const QString appId = obj->property("appId").toString();
            const QString title = obj->property("title").toString();
            const QString iconName = obj->property("iconName").toString();
            m_toplevelFallbackObjects.insert(id, obj);
            QVariantMap entry{
                {QStringLiteral("windowId"), id},
                {QStringLiteral("title"), title},
                {QStringLiteral("appId"), appId},
                {QStringLiteral("subtitle"), appId},
            };
            if (!iconName.isEmpty()) {
                entry.insert(QStringLiteral("iconName"), iconName);
            }
            fallbackWindows.append(std::move(entry));
        }
    }
    m_windows->setNativeWindows(fallbackWindows);
}

} // namespace PhosphorShellApp
