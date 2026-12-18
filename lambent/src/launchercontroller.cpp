// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "LauncherController.h"

#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorServiceClipboard/ClipboardService.h>
#include <PhosphorShell/Toplevels.h>
#include <PhosphorShell/PlacementMap.h>
#include <PhosphorShell/Workspaces.h>
#include <PhosphorShellLauncher/AppStripModel.h>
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
#include <QScreen>
#include <QTimer>
#include <QLoggingCategory>

#include <memory>
#include <algorithm>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcLauncher, "phosphorshell.launcher")
}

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
        QStringLiteral("process.spawn"), [](QObject* p) {
            return new PhosphorShellLauncher::CommandProvider(p);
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
        connect(m_windows, &PhosphorShellLauncher::WindowsProvider::nativeWindowActivated, this,
                [this](const QString& id) {
                    if (auto* map = m_windowMaps.value(id)) {
                        map->activateNavigationWindow(id);
                    }
                });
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

LauncherController::~LauncherController() = default;

PhosphorShellLauncher::LauncherModel* LauncherController::model() const
{
    return m_model;
}

PhosphorShellLauncher::AppStripModel* LauncherController::appStrip() const
{
    return m_appStrip;
}

PhosphorShellLauncher::EmojiProvider* LauncherController::emojiProvider() const
{
    return m_emoji.data();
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

bool LauncherController::launchPinned(const QString& id)
{
    if (!isPinned(id)) {
        return false;
    }
    return m_appStrip->launchApp(id);
}

void LauncherController::refreshNativeWindows()
{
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
    m_windows->setNativeWindows(windows);
    const int activeWs = desktops->activeIndex() > 0 ? desktops->activeIndex() - 1 : -1;
    m_appStrip->setActiveWorkspace(activeWs);
    m_appStrip->setNativeWindows(windows);
}

} // namespace PhosphorShellApp
