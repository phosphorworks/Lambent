// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhosphorLiveController.h"

#include <PhosphorIdentity/WindowId.h>
#include <PhosphorShell/PlacementMap.h>

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QPointer>
#include <QSet>

#include <algorithm>
#include <array>
#include <utility>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcPhosphorLive, "lambent.phosphorlive", QtWarningMsg)

constexpr std::array<QLatin1String, 8> kShellActionIds{{
    QLatin1String("launcher.toggle"),
    QLatin1String("dashboard.toggle"),
    QLatin1String("control-center.toggle"),
    QLatin1String("notify.toggle"),
    QLatin1String("power.toggle"),
    QLatin1String("picker.toggle"),
    QLatin1String("lock.lock"),
    QLatin1String("cheatsheet.toggle"),
}};

[[nodiscard]] QString humanizeIdentifier(const QString& raw)
{
    QString text = raw.trimmed();
    text.replace(QLatin1Char('_'), QLatin1Char(' '));
    text.replace(QLatin1Char('-'), QLatin1Char(' '));
    text.replace(QLatin1Char('.'), QLatin1Char(' '));
    text = text.simplified();
    if (!text.isEmpty()) {
        text[0] = text[0].toUpper();
    }
    return text;
}

[[nodiscard]] QString normalizeKeyToken(const QString& rawToken)
{
    const QString token = rawToken.trimmed();
    if (token.isEmpty()) {
        return {};
    }
    if (token.compare(QLatin1String("Super"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("Super_L"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("Super_R"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("Mod4"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Meta");
    }
    if (token.compare(QLatin1String("Control"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("Ctrl"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Ctrl");
    }
    if (token.compare(QLatin1String("Alt"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("Mod1"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Alt");
    }
    if (token.compare(QLatin1String("Shift"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Shift");
    }
    if (token.compare(QLatin1String("space"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Space");
    }
    if (token.compare(QLatin1String("Return"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("KP_Enter"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Return");
    }
    if (token.compare(QLatin1String("Escape"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Escape");
    }
    if (token.compare(QLatin1String("Tab"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Tab");
    }
    if (token.compare(QLatin1String("ISO_Left_Tab"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Backtab");
    }
    if (token.compare(QLatin1String("BackSpace"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("Backspace");
    }
    if (token.compare(QLatin1String("Prior"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("Page_Up"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("PgUp");
    }
    if (token.compare(QLatin1String("Next"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("Page_Down"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("PgDown");
    }
    if (token.compare(QLatin1String("plus"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("+");
    }
    if (token.compare(QLatin1String("minus"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("-");
    }
    if (token.compare(QLatin1String("equal"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("=");
    }
    if (token.compare(QLatin1String("slash"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("/");
    }
    if (token.compare(QLatin1String("grave"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("`");
    }
    if (token.size() == 1 && token[0].isLetter() && token[0].isLower()) {
        return token.toUpper();
    }
    return token;
}

[[nodiscard]] QString canonicalShellVerb(const QString& verb)
{
    const QString lowered = verb.trimmed().toLower();
    if (lowered == QLatin1String("launcher.toggle") || lowered == QLatin1String("launcher.show")) {
        return QStringLiteral("launcher.toggle");
    }
    if (lowered == QLatin1String("dashboard.toggle") || lowered == QLatin1String("dashboard.show")) {
        return QStringLiteral("dashboard.toggle");
    }
    if (lowered == QLatin1String("control-center.toggle") || lowered == QLatin1String("control-center.show")) {
        return QStringLiteral("control-center.toggle");
    }
    if (lowered == QLatin1String("notify.toggle") || lowered == QLatin1String("notify.show")) {
        return QStringLiteral("notify.toggle");
    }
    if (lowered == QLatin1String("power.toggle") || lowered == QLatin1String("power.show")) {
        return QStringLiteral("power.toggle");
    }
    if (lowered == QLatin1String("picker.toggle") || lowered == QLatin1String("picker.show")) {
        return QStringLiteral("picker.toggle");
    }
    if (lowered == QLatin1String("lock.lock")) {
        return QStringLiteral("lock.lock");
    }
    if (lowered == QLatin1String("cheatsheet.toggle") || lowered == QLatin1String("cheatsheet.show")
        || lowered == QLatin1String("cheatsheet.toggleforscreen")) {
        return QStringLiteral("cheatsheet.toggle");
    }
    return {};
}

[[nodiscard]] QStringList jsonOrVariantToStringList(const QVariant& value)
{
    QStringList out;
    if (value.typeId() == QMetaType::QStringList) {
        return value.toStringList();
    }
    const QVariantList list = value.toList();
    out.reserve(list.size());
    for (const QVariant& item : list) {
        const QString s = item.toString();
        if (!s.isEmpty()) {
            out.append(s);
        }
    }
    return out;
}

} // namespace

PhosphorLiveController::PhosphorLiveController(QObject* parent)
    : QObject(parent)
{
    m_client.setConnectTimeout(1000);

    m_reconnectTimer.setSingleShot(true);
    QObject::connect(&m_reconnectTimer, &QTimer::timeout, this, &PhosphorLiveController::attemptConnect);

    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(RefreshCoalesceMs);
    QObject::connect(&m_refreshTimer, &QTimer::timeout, this, &PhosphorLiveController::requestLiveSnapshot);

    m_sessionStatusRetryTimer.setSingleShot(true);
    m_sessionStatusRetryTimer.setInterval(SessionStatusRetryMs);
    QObject::connect(&m_sessionStatusRetryTimer, &QTimer::timeout, this, &PhosphorLiveController::requestSessionStatus);

    QObject::connect(&m_client, &PhosphorIpc::IpcClient::connected, this, [this]() {
        ++m_connectionGeneration;
        m_reconnectDelayMs = InitialReconnectDelayMs;
        m_reconnectTimer.stop();
        m_sessionStatusRetryTimer.stop();
        m_sessionStatusRetries = 0;
        if (!m_connected) {
            m_connected = true;
            Q_EMIT connectedChanged();
        }
        subscribeEvents();
        requestLiveSnapshot();
        requestOverviewState();
        requestSessionStatus();
        requestBindsList();
    });

    QObject::connect(&m_client, &PhosphorIpc::IpcClient::closed, this, [this](const QString& reason) {
        // Ignore superseded queued closed() signals after a new connection has started.
        if (m_client.state() != PhosphorIpc::IpcClient::State::Unconnected) {
            return;
        }
        qCDebug(lcPhosphorLive) << "Phosphor IPC closed:" << reason;
        ++m_connectionGeneration;
        m_refreshTimer.stop();
        m_sessionStatusRetryTimer.stop();
        m_sessionStatusRetries = 0;
        m_snapshotInFlight = false;
        m_snapshotPendingAfterFlight = false;
        if (m_connected) {
            m_connected = false;
            Q_EMIT connectedChanged();
        }
        resetSnapshotState();
        if (m_started && m_available) {
            scheduleReconnect();
        }
    });

    QObject::connect(&m_client, &PhosphorIpc::IpcClient::eventReceived, this, &PhosphorLiveController::handleEvent);
    updateAvailability();
}

PhosphorLiveController::~PhosphorLiveController()
{
    // Tear down silently without emitting signals from inside the destructor.
    m_started = false;
    m_connected = false;
    m_hasSnapshot = false;
    ++m_connectionGeneration;
    m_reconnectTimer.stop();
    m_refreshTimer.stop();
    m_sessionStatusRetryTimer.stop();
    m_client.disconnect(this);
}

void PhosphorLiveController::setSocketPathOverride(std::optional<QString> path)
{
    if (m_socketOverride == path) {
        return;
    }
    const bool wasStarted = m_started;
    if (wasStarted) {
        stop();
    }
    m_socketOverride = std::move(path);
    updateAvailability();
    if (wasStarted) {
        start();
    }
}

QString PhosphorLiveController::effectiveSocketPath() const
{
    const QString raw = m_socketOverride.has_value() ? *m_socketOverride : qEnvironmentVariable("PHOSPHOR_SOCKET");
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || !QDir::isAbsolutePath(trimmed)) {
        return {};
    }
    return trimmed;
}

void PhosphorLiveController::updateAvailability()
{
    const bool next = !effectiveSocketPath().isEmpty();
    if (m_available == next) {
        return;
    }
    m_available = next;
    Q_EMIT availableChanged();
}

void PhosphorLiveController::start()
{
    m_started = true;
    m_reconnectTimer.stop();
    updateAvailability();
    if (!m_available) {
        return;
    }
    m_reconnectDelayMs = InitialReconnectDelayMs;
    attemptConnect();
}

void PhosphorLiveController::stop()
{
    m_started = false;
    ++m_connectionGeneration;
    m_reconnectTimer.stop();
    m_refreshTimer.stop();
    m_sessionStatusRetryTimer.stop();
    m_sessionStatusRetries = 0;
    m_snapshotInFlight = false;
    m_snapshotPendingAfterFlight = false;
    m_client.close();
    if (m_connected) {
        m_connected = false;
        Q_EMIT connectedChanged();
    }
    resetSnapshotState();
}

void PhosphorLiveController::attachPlacementMap(PhosphorShell::PlacementMap* map)
{
    if (!map) {
        return;
    }
    prunePlacementMaps();
    const bool alreadyAttached = std::any_of(m_placementMaps.cbegin(), m_placementMaps.cend(),
                                             [map](const QPointer<PhosphorShell::PlacementMap>& entry) {
                                                 return entry.data() == map;
                                             });
    if (!alreadyAttached) {
        m_placementMaps.append(map);
        QObject::connect(map, &QObject::destroyed, this, [this, map](QObject*) {
            m_placementMaps.removeIf([map](const QPointer<PhosphorShell::PlacementMap>& entry) {
                return entry.isNull() || entry.data() == map;
            });
        });
    }
    if (m_connected && !m_windows.isEmpty()) {
        map->setWindowMetadataSnapshot(buildWindowMetadataSnapshot(m_windows));
    }
}

void PhosphorLiveController::detachPlacementMap(PhosphorShell::PlacementMap* map)
{
    if (!map) {
        return;
    }
    bool removed = false;
    for (qsizetype i = m_placementMaps.size() - 1; i >= 0; --i) {
        if (!m_placementMaps[i] || m_placementMaps[i].data() == map) {
            if (m_placementMaps[i].data() == map) {
                removed = true;
            }
            m_placementMaps.removeAt(i);
        }
    }
    if (removed) {
        QObject::disconnect(map, &QObject::destroyed, this, nullptr);
        map->setWindowMetadataSnapshot({});
    }
}

void PhosphorLiveController::prunePlacementMaps()
{
    m_placementMaps.removeIf([](const QPointer<PhosphorShell::PlacementMap>& entry) {
        return entry.isNull();
    });
}

void PhosphorLiveController::attemptConnect()
{
    if (!m_started) {
        return;
    }
    const QString path = effectiveSocketPath();
    if (path.isEmpty()) {
        return;
    }
    if (m_client.state() != PhosphorIpc::IpcClient::State::Unconnected) {
        return;
    }
    if (!m_client.connectToServer(path)) {
        scheduleReconnect();
    }
}

void PhosphorLiveController::scheduleReconnect()
{
    if (!m_started || !m_available || m_reconnectTimer.isActive()) {
        return;
    }
    m_reconnectTimer.start(m_reconnectDelayMs);
    m_reconnectDelayMs = std::min(m_reconnectDelayMs * 2, MaxReconnectDelayMs);
}

void PhosphorLiveController::subscribeEvents()
{
    auto sub = [this](const QString& target, const QString& sig) {
        m_client.subscribe(target, sig, [target, sig](const PhosphorIpc::IpcReply& reply) {
            if (reply.isError()) {
                qCDebug(lcPhosphorLive) << "Subscribe failed for" << target << sig << ":" << reply.errorCode;
            }
        });
    };
    sub(QStringLiteral("workspaces"), QStringLiteral("workspaceChanged"));
    sub(QStringLiteral("workspaces"), QStringLiteral("workspacesUpdated"));
    sub(QStringLiteral("windows"), QStringLiteral("windowOpened"));
    sub(QStringLiteral("windows"), QStringLiteral("windowClosed"));
    sub(QStringLiteral("windows"), QStringLiteral("windowFocused"));
    sub(QStringLiteral("windows"), QStringLiteral("windowMetadataChanged"));
    sub(QStringLiteral("windows"), QStringLiteral("windowStateChanged"));
    sub(QStringLiteral("windows"), QStringLiteral("tabGroupsChanged"));
    sub(QStringLiteral("windows"), QStringLiteral("portalsChanged"));
    sub(QStringLiteral("windows"), QStringLiteral("scratchpadsChanged"));
    sub(QStringLiteral("effects"), QStringLiteral("overviewChanged"));
    sub(QStringLiteral("binds"), QStringLiteral("reloaded"));
    sub(QStringLiteral("session"), QStringLiteral("lockedChanged"));
}

void PhosphorLiveController::scheduleSnapshotRefresh()
{
    if (!m_connected) {
        return;
    }
    if (!m_refreshTimer.isActive()) {
        m_refreshTimer.start();
    }
}

void PhosphorLiveController::refreshNow()
{
    if (!m_connected) {
        return;
    }
    m_refreshTimer.stop();
    m_sessionStatusRetryTimer.stop();
    m_sessionStatusRetries = 0;
    requestLiveSnapshot();
    requestOverviewState();
    requestSessionStatus();
    requestBindsList();
}

void PhosphorLiveController::refreshBinds()
{
    if (!m_connected) {
        return;
    }
    requestBindsList();
}

void PhosphorLiveController::refreshSessionStatus()
{
    if (!m_connected) {
        return;
    }
    m_sessionStatusRetryTimer.stop();
    m_sessionStatusRetries = 0;
    requestSessionStatus();
}

void PhosphorLiveController::requestLiveSnapshot()
{
    if (!m_connected) {
        return;
    }
    if (m_snapshotInFlight) {
        m_snapshotPendingAfterFlight = true;
        return;
    }
    m_snapshotInFlight = true;
    const QPointer<PhosphorLiveController> self(this);
    const quint64 gen = m_connectionGeneration;
    const qint64 id = m_client.call(
        QStringLiteral("workspaces"), QStringLiteral("liveSnapshot"), {},
        [self, gen](const PhosphorIpc::IpcReply& reply) {
            if (!self || self->m_connectionGeneration != gen || !self->m_connected) {
                return;
            }
            self->m_snapshotInFlight = false;
            if (!reply.isError() && reply.result.isObject()) {
                self->applyLiveSnapshot(reply.result.toObject().toVariantMap());
            } else if (reply.isError()) {
                qCDebug(lcPhosphorLive) << "workspaces.liveSnapshot failed:" << reply.errorCode << reply.errorMessage;
            }
            if (self->m_snapshotPendingAfterFlight && self->m_connected && self->m_connectionGeneration == gen) {
                self->m_snapshotPendingAfterFlight = false;
                self->requestLiveSnapshot();
            }
        });
    if (id == 0) {
        m_snapshotInFlight = false;
    }
}

void PhosphorLiveController::requestOverviewState()
{
    if (!m_connected) {
        return;
    }
    const QPointer<PhosphorLiveController> self(this);
    const quint64 gen = m_connectionGeneration;
    m_client.call(QStringLiteral("effects"), QStringLiteral("overviewState"), {},
                  [self, gen](const PhosphorIpc::IpcReply& reply) {
                      if (!self || self->m_connectionGeneration != gen || !self->m_connected) {
                          return;
                      }
                      if (!reply.isError() && reply.result.isObject()) {
                          self->applyOverviewState(reply.result.toObject().toVariantMap());
                      } else if (reply.isError()) {
                          qCDebug(lcPhosphorLive)
                              << "effects.overviewState failed:" << reply.errorCode << reply.errorMessage;
                      }
                  });
}

void PhosphorLiveController::requestSessionStatus()
{
    if (!m_connected) {
        return;
    }
    const QPointer<PhosphorLiveController> self(this);
    const quint64 gen = m_connectionGeneration;
    m_client.call(QStringLiteral("session"), QStringLiteral("status"), {},
                  [self, gen](const PhosphorIpc::IpcReply& reply) {
                      if (!self || self->m_connectionGeneration != gen || !self->m_connected) {
                          return;
                      }
                      if (!reply.isError() && reply.result.isObject()) {
                          self->applySessionStatus(reply.result.toObject().toVariantMap());
                      } else if (reply.isError()) {
                          qCDebug(lcPhosphorLive) << "session.status failed:" << reply.errorCode << reply.errorMessage;
                      }
                  });
}

void PhosphorLiveController::requestBindsList()
{
    if (!m_connected) {
        return;
    }
    const QPointer<PhosphorLiveController> self(this);
    const quint64 gen = m_connectionGeneration;
    m_client.call(QStringLiteral("binds"), QStringLiteral("list"), {}, [self, gen](const PhosphorIpc::IpcReply& reply) {
        if (!self || self->m_connectionGeneration != gen || !self->m_connected) {
            return;
        }
        if (!reply.isError() && reply.result.isArray()) {
            self->applyBinds(reply.result.toArray().toVariantList());
        } else if (reply.isError()) {
            qCDebug(lcPhosphorLive) << "binds.list failed:" << reply.errorCode << reply.errorMessage;
        }
    });
}

QString PhosphorLiveController::resolveActiveLayoutMode(const QVariantList& workspaces, int activeWorkspace)
{
    if (activeWorkspace > 0) {
        for (const QVariant& item : workspaces) {
            const QVariantMap ws = item.toMap();
            if (ws.value(QStringLiteral("number")).toInt() == activeWorkspace) {
                return ws.value(QStringLiteral("layoutMode")).toString();
            }
        }
    }
    for (const QVariant& item : workspaces) {
        const QVariantMap ws = item.toMap();
        if (ws.value(QStringLiteral("active")).toBool()) {
            return ws.value(QStringLiteral("layoutMode")).toString();
        }
    }
    return {};
}

void PhosphorLiveController::applyLiveSnapshot(const QVariantMap& snapshot)
{
    const int nextActiveWs = snapshot.value(QStringLiteral("activeWorkspace")).toInt();
    const QString nextProject = snapshot.value(QStringLiteral("activeProject")).toString();
    const QVariantList nextWorkspaces = snapshot.value(QStringLiteral("workspaces")).toList();
    const QVariantMap tagsMap = snapshot.value(QStringLiteral("tags")).toMap();
    const QStringList nextActiveTags = jsonOrVariantToStringList(tagsMap.value(QStringLiteral("activeTags")));
    const QStringList nextKnownTags = jsonOrVariantToStringList(tagsMap.value(QStringLiteral("tags")));
    const bool nextTagViewActive = tagsMap.value(QStringLiteral("tagViewActive")).toBool();
    const QVariantList nextWindows = snapshot.value(QStringLiteral("windows")).toList();
    const QVariantList nextTabGroups = snapshot.value(QStringLiteral("tabGroups")).toList();
    const QVariantList nextPortals = snapshot.value(QStringLiteral("portals")).toList();
    const QVariantList nextScratchpads = snapshot.value(QStringLiteral("scratchpads")).toList();
    const QString nextLayoutMode = resolveActiveLayoutMode(nextWorkspaces, nextActiveWs);

    const bool wsChanged = (m_activeWorkspace != nextActiveWs) || (m_activeProject != nextProject)
        || (m_activeLayoutMode != nextLayoutMode) || (m_workspaces != nextWorkspaces);
    const bool tgChanged =
        (m_activeTags != nextActiveTags) || (m_knownTags != nextKnownTags) || (m_tagViewActive != nextTagViewActive);
    const bool winChanged = (m_windows != nextWindows);
    const bool grpChanged = (m_tabGroups != nextTabGroups);
    const bool prtChanged = (m_portals != nextPortals);
    const bool padChanged = (m_scratchpads != nextScratchpads);

    const bool firstSnapshot = !m_hasSnapshot;
    m_hasSnapshot = true;

    if (!firstSnapshot && !wsChanged && !tgChanged && !winChanged && !grpChanged && !prtChanged && !padChanged) {
        return;
    }

    m_activeWorkspace = nextActiveWs;
    m_activeProject = nextProject;
    m_activeLayoutMode = nextLayoutMode;
    m_activeTags = nextActiveTags;
    m_knownTags = nextKnownTags;
    m_tagViewActive = nextTagViewActive;
    m_workspaces = nextWorkspaces;
    m_windows = nextWindows;
    m_tabGroups = nextTabGroups;
    m_portals = nextPortals;
    m_scratchpads = nextScratchpads;

    if (winChanged) {
        rebuildWindowMetadataKeys();
        syncPlacementMapsFromWindows();
    }

    if (wsChanged) {
        Q_EMIT workspacesChanged();
    }
    if (tgChanged) {
        Q_EMIT tagsChanged();
    }
    if (winChanged) {
        Q_EMIT windowsChanged();
    }
    if (grpChanged) {
        Q_EMIT tabGroupsChanged();
    }
    if (prtChanged) {
        Q_EMIT portalsChanged();
    }
    if (padChanged) {
        Q_EMIT scratchpadsChanged();
    }
    Q_EMIT snapshotChanged();
}

void PhosphorLiveController::applyOverviewState(const QVariantMap& state)
{
    const bool next = state.contains(QLatin1String("active")) ? state.value(QStringLiteral("active")).toBool()
                                                              : state.value(QStringLiteral("overviewActive")).toBool();
    if (m_overviewActive == next) {
        return;
    }
    m_overviewActive = next;
    Q_EMIT overviewActiveChanged();
}

void PhosphorLiveController::applySessionStatus(const QVariantMap& status)
{
    const bool hasRequiredKeys =
        status.contains(QLatin1String("lockBeforeSleep")) && status.contains(QLatin1String("sleepInhibitorHeld"));
    const bool nextKnown = hasRequiredKeys;
    const bool nextLockBeforeSleep = hasRequiredKeys && status.value(QStringLiteral("lockBeforeSleep"), false).toBool();
    const bool nextSleepInhibitorHeld =
        hasRequiredKeys && status.value(QStringLiteral("sleepInhibitorHeld"), false).toBool();
    const int nextIdleLock =
        hasRequiredKeys ? std::max(0, status.value(QStringLiteral("idleLockTimeoutSec"), 0).toInt()) : 0;
    const int nextIdleDpms =
        hasRequiredKeys ? std::max(0, status.value(QStringLiteral("idleDpmsTimeoutSec"), 0).toInt()) : 0;

    const bool changed = m_sessionStatusKnown != nextKnown || m_sessionLockBeforeSleep != nextLockBeforeSleep
        || m_sessionSleepInhibitorHeld != nextSleepInhibitorHeld || m_compositorIdleLockTimeoutSec != nextIdleLock
        || m_compositorIdleDpmsTimeoutSec != nextIdleDpms;
    if (changed) {
        m_sessionStatusKnown = nextKnown;
        m_sessionLockBeforeSleep = nextLockBeforeSleep;
        m_sessionSleepInhibitorHeld = nextSleepInhibitorHeld;
        m_compositorIdleLockTimeoutSec = nextIdleLock;
        m_compositorIdleDpmsTimeoutSec = nextIdleDpms;
        Q_EMIT sessionStatusChanged();
    }

    if (m_connected && m_sessionStatusKnown && m_sessionLockBeforeSleep && !m_sessionSleepInhibitorHeld) {
        if (m_sessionStatusRetries < MaxSessionStatusRetries && !m_sessionStatusRetryTimer.isActive()) {
            ++m_sessionStatusRetries;
            m_sessionStatusRetryTimer.start();
        }
    } else {
        m_sessionStatusRetryTimer.stop();
        m_sessionStatusRetries = 0;
    }
}

void PhosphorLiveController::applyBinds(const QVariantList& binds)
{
    QVariantMap nextShellBindings;
    const QVariantList nextRows = buildShortcutRowsFromBinds(binds, &nextShellBindings);
    if (m_binds == binds && m_shortcutRows == nextRows && m_shellBindings == nextShellBindings) {
        return;
    }
    m_binds = binds;
    m_shortcutRows = nextRows;
    m_shellBindings = nextShellBindings;
    Q_EMIT bindsChanged();
}

void PhosphorLiveController::handleEvent(qint64 /*subscriptionId*/, const QString& target, const QString& signalName,
                                         const QJsonArray& args)
{
    if (!m_connected) {
        return;
    }

    if (target == QLatin1String("effects") && signalName == QLatin1String("overviewChanged")) {
        if (!args.isEmpty()) {
            const bool next = args.first().toBool();
            if (m_overviewActive != next) {
                m_overviewActive = next;
                Q_EMIT overviewActiveChanged();
            }
        } else {
            requestOverviewState();
        }
        return;
    }

    if (target == QLatin1String("binds") && signalName == QLatin1String("reloaded")) {
        if (!args.isEmpty() && args.first().isArray()) {
            applyBinds(args.first().toArray().toVariantList());
        } else {
            requestBindsList();
        }
        m_sessionStatusRetryTimer.stop();
        m_sessionStatusRetries = 0;
        requestSessionStatus();
        return;
    }

    if (target == QLatin1String("session") && signalName == QLatin1String("lockedChanged")) {
        refreshSessionStatus();
        return;
    }

    bool wsChanged = false;
    bool winChanged = false;
    bool grpChanged = false;
    bool prtChanged = false;
    bool padChanged = false;

    if (target == QLatin1String("workspaces") && signalName == QLatin1String("workspacesUpdated") && !args.isEmpty()
        && args.first().isArray()) {
        const QVariantList next = args.first().toArray().toVariantList();
        const QString nextMode = resolveActiveLayoutMode(next, m_activeWorkspace);
        if (m_workspaces != next || m_activeLayoutMode != nextMode) {
            m_workspaces = next;
            m_activeLayoutMode = nextMode;
            wsChanged = true;
        }
    } else if (target == QLatin1String("windows")
               && (signalName == QLatin1String("windowOpened") || signalName == QLatin1String("windowMetadataChanged"))
               && !args.isEmpty() && args.first().isObject()) {
        winChanged = applyWindowUpsert(args.first().toObject().toVariantMap());
    } else if (target == QLatin1String("windows") && signalName == QLatin1String("windowClosed") && !args.isEmpty()) {
        winChanged = applyWindowRemoved(args.first().toString());
    } else if (target == QLatin1String("windows") && signalName == QLatin1String("tabGroupsChanged") && !args.isEmpty()
               && args.first().isArray()) {
        const QVariantList next = args.first().toArray().toVariantList();
        if (m_tabGroups != next) {
            m_tabGroups = next;
            grpChanged = true;
        }
    } else if (target == QLatin1String("windows") && signalName == QLatin1String("portalsChanged") && !args.isEmpty()
               && args.first().isArray()) {
        const QVariantList next = args.first().toArray().toVariantList();
        if (m_portals != next) {
            m_portals = next;
            prtChanged = true;
        }
    } else if (target == QLatin1String("windows") && signalName == QLatin1String("scratchpadsChanged")
               && !args.isEmpty() && args.first().isArray()) {
        const QVariantList next = args.first().toArray().toVariantList();
        if (m_scratchpads != next) {
            m_scratchpads = next;
            padChanged = true;
        }
    }

    // Schedule refresh before emitting signals so slots calling refreshNow() override the timer.
    scheduleSnapshotRefresh();

    if (wsChanged) {
        Q_EMIT workspacesChanged();
    }
    if (winChanged) {
        Q_EMIT windowsChanged();
    }
    if (grpChanged) {
        Q_EMIT tabGroupsChanged();
    }
    if (prtChanged) {
        Q_EMIT portalsChanged();
    }
    if (padChanged) {
        Q_EMIT scratchpadsChanged();
    }
    if (wsChanged || winChanged || grpChanged || prtChanged || padChanged) {
        Q_EMIT snapshotChanged();
    }
}

void PhosphorLiveController::resetSnapshotState()
{
    const bool wsChanged = (m_activeWorkspace != 0) || !m_activeProject.isEmpty() || !m_activeLayoutMode.isEmpty()
        || !m_workspaces.isEmpty();
    const bool tgChanged = !m_activeTags.isEmpty() || !m_knownTags.isEmpty() || m_tagViewActive;
    const bool winChanged = !m_windows.isEmpty();
    const bool hadMetadata = !m_windowMetadataKeys.isEmpty();
    const bool hadSnapshot = m_hasSnapshot;
    const bool grpChanged = !m_tabGroups.isEmpty();
    const bool prtChanged = !m_portals.isEmpty();
    const bool padChanged = !m_scratchpads.isEmpty();
    const bool overviewChanged = m_overviewActive;
    const bool sessionChanged = m_sessionStatusKnown || m_sessionLockBeforeSleep || m_sessionSleepInhibitorHeld
        || (m_compositorIdleLockTimeoutSec != 0) || (m_compositorIdleDpmsTimeoutSec != 0);
    const bool bindsListChanged = !m_binds.isEmpty() || !m_shortcutRows.isEmpty() || !m_shellBindings.isEmpty();
    if (!wsChanged && !tgChanged && !winChanged && !hadMetadata && !hadSnapshot && !grpChanged && !prtChanged
        && !padChanged && !overviewChanged && !sessionChanged && !bindsListChanged) {
        return;
    }
    m_activeWorkspace = 0;
    m_activeProject.clear();
    m_activeLayoutMode.clear();
    m_activeTags.clear();
    m_knownTags.clear();
    m_tagViewActive = false;
    m_workspaces.clear();
    m_windows.clear();
    m_windowMetadataKeys.clear();
    m_hasSnapshot = false;
    m_tabGroups.clear();
    m_portals.clear();
    m_scratchpads.clear();
    m_overviewActive = false;
    m_sessionStatusKnown = false;
    m_sessionLockBeforeSleep = false;
    m_sessionSleepInhibitorHeld = false;
    m_compositorIdleLockTimeoutSec = 0;
    m_compositorIdleDpmsTimeoutSec = 0;
    m_binds.clear();
    m_shortcutRows.clear();
    m_shellBindings.clear();
    if (winChanged || hadMetadata) {
        syncPlacementMapsFromWindows();
    }
    if (wsChanged) {
        Q_EMIT workspacesChanged();
    }
    if (tgChanged) {
        Q_EMIT tagsChanged();
    }
    if (winChanged) {
        Q_EMIT windowsChanged();
    }
    if (grpChanged) {
        Q_EMIT tabGroupsChanged();
    }
    if (prtChanged) {
        Q_EMIT portalsChanged();
    }
    if (padChanged) {
        Q_EMIT scratchpadsChanged();
    }
    if (overviewChanged) {
        Q_EMIT overviewActiveChanged();
    }
    if (sessionChanged) {
        Q_EMIT sessionStatusChanged();
    }
    if (bindsListChanged) {
        Q_EMIT bindsChanged();
    }
    if (wsChanged || tgChanged || winChanged || hadSnapshot || grpChanged || prtChanged || padChanged) {
        Q_EMIT snapshotChanged();
    }
}

void PhosphorLiveController::cycleLayoutMode(const QString& workspace)
{
    if (!m_connected) {
        return;
    }
    const QJsonArray args = workspace.isEmpty() ? QJsonArray{} : QJsonArray{workspace};
    m_client.call(QStringLiteral("workspaces"), QStringLiteral("cycleLayoutMode"), args);
}

void PhosphorLiveController::toggleActiveTag(const QString& tag)
{
    if (!m_connected || tag.isEmpty()) {
        return;
    }
    m_client.call(QStringLiteral("workspaces"), QStringLiteral("toggleActiveTag"), QJsonArray{tag});
}

void PhosphorLiveController::clearActiveTags()
{
    if (!m_connected) {
        return;
    }
    m_client.call(QStringLiteral("workspaces"), QStringLiteral("clearActiveTags"), {});
}

void PhosphorLiveController::activateWorkspace(const QString& workspace)
{
    if (!m_connected || workspace.isEmpty()) {
        return;
    }
    m_client.call(QStringLiteral("workspaces"), QStringLiteral("activate"), QJsonArray{workspace});
}

void PhosphorLiveController::toggleScratchpad(const QString& name)
{
    if (!m_connected || name.isEmpty()) {
        return;
    }
    m_client.call(QStringLiteral("windows"), QStringLiteral("toggleScratchpad"), QJsonArray{name});
}

void PhosphorLiveController::togglePortal(const QString& windowId)
{
    if (!m_connected || windowId.isEmpty()) {
        return;
    }
    m_client.call(QStringLiteral("windows"), QStringLiteral("togglePortal"), QJsonArray{windowId});
}

void PhosphorLiveController::focusWindow(const QString& windowId)
{
    if (!m_connected || windowId.isEmpty()) {
        return;
    }
    m_client.call(QStringLiteral("windows"), QStringLiteral("focus"), QJsonArray{windowId});
}

bool PhosphorLiveController::setOverview(bool active)
{
    if (!m_connected) {
        return false;
    }
    return m_client.call(QStringLiteral("effects"), QStringLiteral("setOverview"), QJsonArray{active}) != 0;
}

bool PhosphorLiveController::toggleOverview()
{
    if (!m_connected) {
        return false;
    }
    return m_client.call(QStringLiteral("effects"), QStringLiteral("toggleOverview"), {}) != 0;
}

bool PhosphorLiveController::requestLogout()
{
    if (!m_connected) {
        return false;
    }
    const QPointer<PhosphorLiveController> self(this);
    const quint64 gen = m_connectionGeneration;
    const qint64 id = m_client.call(
        QStringLiteral("session"), QStringLiteral("quit"), {}, [self, gen](const PhosphorIpc::IpcReply& reply) {
            if (!self || self->m_connectionGeneration != gen) {
                return;
            }
            if (reply.fromClient && reply.errorCode == QLatin1String(PhosphorIpc::ClientErrorCode::ConnectionClosed)) {
                return;
            }
            if (reply.isError() || (reply.result.isBool() && !reply.result.toBool())) {
                const QString reason =
                    reply.errorMessage.isEmpty() ? QStringLiteral("session.quit failed") : reply.errorMessage;
                qCWarning(lcPhosphorLive) << "session.quit failed:" << reply.errorCode << reason;
                Q_EMIT self->logoutFailed(reason);
            }
        });
    return id != 0;
}

QString PhosphorLiveController::normalizeBindCombo(const QString& combo)
{
    const QString trimmed = combo.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (trimmed == QLatin1String("+")) {
        return QStringLiteral("+");
    }

    QStringList parts;
    const bool trailingPlusKey = trimmed.endsWith(QLatin1String("++"));
    const QString body = trailingPlusKey ? trimmed.chopped(2) : trimmed;
    const QStringList rawParts = body.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    parts.reserve(rawParts.size() + (trailingPlusKey ? 1 : 0));
    for (const QString& raw : rawParts) {
        const QString norm = normalizeKeyToken(raw);
        if (!norm.isEmpty()) {
            parts.append(norm);
        }
    }
    if (trailingPlusKey) {
        parts.append(QStringLiteral("+"));
    }
    return parts.join(QLatin1Char('+'));
}

QString PhosphorLiveController::resolveShellActionId(const QVariantMap& bind)
{
    const QStringList command = jsonOrVariantToStringList(bind.value(QStringLiteral("command")));
    if (!command.isEmpty()) {
        const QString exe = QFileInfo(command.first()).fileName();
        if (exe == QLatin1String("lambentctl")) {
            for (qsizetype i = 1; i + 1 < command.size(); ++i) {
                if (command[i] == QLatin1String("call")) {
                    const QString verb = canonicalShellVerb(command[i + 1]);
                    if (!verb.isEmpty()) {
                        return verb;
                    }
                    break;
                }
            }
        } else if (exe == QLatin1String("phosphorctl")) {
            for (qsizetype i = 1; i + 1 < command.size(); ++i) {
                if (command[i] == QLatin1String("call")) {
                    const QString verb = command[i + 1].trimmed().toLower();
                    if (verb == QLatin1String("effects.toggleoverview")
                        || verb == QLatin1String("effects.setoverview")) {
                        return QStringLiteral("dashboard.toggle");
                    }
                    if (verb == QLatin1String("session.lock")) {
                        return QStringLiteral("lock.lock");
                    }
                    break;
                }
            }
        }
    }

    QString action = bind.value(QStringLiteral("action")).toString().trimmed().toLower();
    action.replace(QLatin1Char('_'), QLatin1Char('-'));
    if (action == QLatin1String("toggle-overview") || action == QLatin1String("overview")) {
        return QStringLiteral("dashboard.toggle");
    }
    if (action == QLatin1String("lock") || action == QLatin1String("lock-session")) {
        return QStringLiteral("lock.lock");
    }
    return {};
}

QVariantList PhosphorLiveController::buildShortcutRowsFromBinds(const QVariantList& binds,
                                                                QVariantMap* outShellBindings)
{
    QHash<QString, QStringList> shellTriggers;
    QHash<QString, QStringList> extraTriggers;
    QHash<QString, QVariantMap> extraMeta;
    QStringList extraOrder;

    for (const QVariant& item : binds) {
        const QVariantMap bind = item.toMap();
        if (!bind.value(QStringLiteral("submap")).toString().trimmed().isEmpty()) {
            continue;
        }
        const QString triggerKind = bind.value(QStringLiteral("trigger")).toString();
        if (!triggerKind.isEmpty() && triggerKind != QLatin1String("key")
            && triggerKind != QLatin1String("modifier-tap")) {
            continue;
        }
        const QString combo = normalizeBindCombo(bind.value(QStringLiteral("combo")).toString());
        if (combo.isEmpty()) {
            continue;
        }

        const QString shellId = resolveShellActionId(bind);
        if (!shellId.isEmpty()) {
            QStringList& triggers = shellTriggers[shellId];
            if (!triggers.contains(combo)) {
                triggers.append(combo);
            }
            continue;
        }

        const QString kind = bind.value(QStringLiteral("kind")).toString();
        if (kind == QLatin1String("shortcut")) {
            // Placement daemon shortcuts are already served by ShortcutCatalog.
            continue;
        }

        const QString action = bind.value(QStringLiteral("action")).toString().trimmed();
        const QString bindId = bind.value(QStringLiteral("id")).toString().trimmed();
        const QStringList command = jsonOrVariantToStringList(bind.value(QStringLiteral("command")));
        const QString key = !action.isEmpty() ? action : (!bindId.isEmpty() ? bindId : command.join(QLatin1Char(' ')));
        if (key.isEmpty()) {
            continue;
        }
        const QString rowId = QStringLiteral("compositor:%1").arg(key);
        if (!extraMeta.contains(rowId)) {
            extraOrder.append(rowId);
            const QString label = !action.isEmpty()
                ? humanizeIdentifier(action)
                : (!bindId.isEmpty() ? humanizeIdentifier(bindId) : QFileInfo(command.first()).fileName());
            const QString descTarget = !action.isEmpty() ? action : (!label.isEmpty() ? label : key);
            const QString desc = !command.isEmpty() ? QStringLiteral("Runs %1.").arg(command.join(QLatin1Char(' ')))
                                                    : QStringLiteral("Compositor action %1.").arg(descTarget);
            extraMeta.insert(rowId,
                             QVariantMap{
                                 {QStringLiteral("id"), rowId},
                                 {QStringLiteral("label"), label},
                                 {QStringLiteral("description"), desc},
                                 {QStringLiteral("mode"), QStringLiteral("general")},
                                 {QStringLiteral("category"), QStringLiteral("Compositor")},
                             });
        }
        QStringList& triggers = extraTriggers[rowId];
        if (!triggers.contains(combo)) {
            triggers.append(combo);
        }
    }

    if (outShellBindings) {
        outShellBindings->clear();
        for (const QLatin1String specId : kShellActionIds) {
            const QString id(specId);
            const QStringList triggers = shellTriggers.value(id);
            if (!triggers.isEmpty()) {
                outShellBindings->insert(id, triggers);
            }
        }
    }

    QVariantList rows;
    rows.reserve(extraOrder.size());
    for (const QString& rowId : extraOrder) {
        QVariantMap row = extraMeta.value(rowId);
        const QStringList triggers = extraTriggers.value(rowId);
        row.insert(QStringLiteral("triggers"), triggers);
        row.insert(QStringLiteral("assigned"), !triggers.isEmpty());
        rows.append(row);
    }
    return rows;
}

QVariantList PhosphorLiveController::mergeShortcutCatalog(const QVariantList& daemonRows) const
{
    if (m_shortcutRows.isEmpty()) {
        return daemonRows;
    }
    QSet<QString> existingIds;
    existingIds.reserve(daemonRows.size());
    QVariantList merged = daemonRows;
    for (const QVariant& item : daemonRows) {
        const QString id = item.toMap().value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) {
            existingIds.insert(id);
        }
    }
    for (const QVariant& item : m_shortcutRows) {
        const QVariantMap row = item.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || existingIds.contains(id)) {
            continue;
        }
        existingIds.insert(id);
        merged.append(row);
    }
    return merged;
}

QString PhosphorLiveController::logicalWindowKey(const QVariantMap& window)
{
    const QString stableId = window.value(QStringLiteral("stableId")).toString().trimmed();
    if (!stableId.isEmpty()) {
        return stableId;
    }
    const QString foreignId = window.value(QStringLiteral("foreignToplevelId")).toString().trimmed();
    if (!foreignId.isEmpty()) {
        return foreignId;
    }
    const QString windowId = window.value(QStringLiteral("windowId")).toString().trimmed();
    if (!windowId.isEmpty()) {
        return windowId;
    }
    return window.value(QStringLiteral("id")).toString().trimmed();
}

QString PhosphorLiveController::resolveWindowId(const QVariantMap& window)
{
    const QString foreignId = window.value(QStringLiteral("foreignToplevelId")).toString().trimmed();
    const QString stableId = window.value(QStringLiteral("stableId")).toString().trimmed();
    const QString explicitId = window.value(QStringLiteral("windowId")).toString().trimmed();
    const QString rawId = window.value(QStringLiteral("id")).toString().trimmed();
    const QString appId = window.value(QStringLiteral("appId")).toString().trimmed();

    const QString base = !foreignId.isEmpty()
        ? foreignId
        : (!stableId.isEmpty() ? stableId : (!explicitId.isEmpty() ? explicitId : rawId));
    if (base.isEmpty()) {
        return {};
    }
    if (base.contains(QLatin1Char('|')) || appId.isEmpty()) {
        return base;
    }
    return PhosphorIdentity::WindowId::buildCompositeId(appId, base);
}

QStringList PhosphorLiveController::windowMetadataKeysFor(const QVariantMap& window)
{
    QStringList keys;
    const auto addKey = [&keys](const QString& key) {
        if (!key.isEmpty() && !keys.contains(key)) {
            keys.append(key);
        }
    };
    const QString appId = window.value(QStringLiteral("appId")).toString().trimmed();
    const auto addWithComposite = [&addKey, &appId](const QString& id) {
        if (id.isEmpty()) {
            return;
        }
        if (id.contains(QLatin1Char('|'))) {
            addKey(id);
            const QString instanceId = PhosphorIdentity::WindowId::extractInstanceId(id).trimmed();
            if (!instanceId.isEmpty()) {
                if (!appId.isEmpty()) {
                    addKey(PhosphorIdentity::WindowId::buildCompositeId(appId, instanceId));
                }
                addKey(instanceId);
            }
            return;
        }
        if (!appId.isEmpty()) {
            addKey(PhosphorIdentity::WindowId::buildCompositeId(appId, id));
        }
        addKey(id);
    };

    const QString stableId = window.value(QStringLiteral("stableId")).toString().trimmed();
    const QString foreignId = window.value(QStringLiteral("foreignToplevelId")).toString().trimmed();
    const QString explicitId = window.value(QStringLiteral("windowId")).toString().trimmed();
    const QString rawId = window.value(QStringLiteral("id")).toString().trimmed();

    addWithComposite(stableId);
    addWithComposite(foreignId);
    addWithComposite(explicitId);
    if (keys.isEmpty()) {
        addWithComposite(rawId);
    }
    return keys;
}

QVariantList PhosphorLiveController::buildWindowMetadataSnapshot(const QVariantList& windows)
{
    static const QString kWindowId = QStringLiteral("windowId");
    static const QString kAppId = QStringLiteral("appId");
    static const QString kTitle = QStringLiteral("title");
    static const QString kIconName = QStringLiteral("iconName");

    QVariantList snapshot;
    QSet<QString> emittedKeys;
    snapshot.reserve(windows.size() * 2);
    for (const QVariant& item : windows) {
        const QVariantMap win = item.toMap();
        const QString appId = win.value(kAppId).toString();
        const QString title = win.value(kTitle).toString();
        const QString iconName = win.value(kIconName).toString();
        if (appId.isEmpty() && title.isEmpty() && iconName.isEmpty()) {
            continue;
        }
        const QStringList keys = windowMetadataKeysFor(win);
        for (const QString& key : keys) {
            if (emittedKeys.contains(key)) {
                continue;
            }
            emittedKeys.insert(key);
            QVariantMap entry{{kWindowId, key}};
            if (!appId.isEmpty()) {
                entry.insert(kAppId, appId);
            }
            if (!title.isEmpty()) {
                entry.insert(kTitle, title);
            }
            if (!iconName.isEmpty()) {
                entry.insert(kIconName, iconName);
            }
            snapshot.append(std::move(entry));
        }
    }
    return snapshot;
}

bool PhosphorLiveController::matchesWindowId(const QVariantMap& window, const QString& windowId)
{
    const QString trimmed = windowId.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    const QString instanceId = PhosphorIdentity::WindowId::extractInstanceId(trimmed).trimmed();
    const auto matchesPart = [&trimmed, &instanceId](const QString& candidate) {
        if (candidate.isEmpty()) {
            return false;
        }
        if (candidate == trimmed || (!instanceId.isEmpty() && candidate == instanceId)) {
            return true;
        }
        const QString candidateInstance = PhosphorIdentity::WindowId::extractInstanceId(candidate).trimmed();
        return !candidateInstance.isEmpty()
            && (candidateInstance == trimmed || (!instanceId.isEmpty() && candidateInstance == instanceId));
    };
    if (matchesPart(window.value(QStringLiteral("stableId")).toString().trimmed())
        || matchesPart(window.value(QStringLiteral("foreignToplevelId")).toString().trimmed())
        || matchesPart(window.value(QStringLiteral("windowId")).toString().trimmed())
        || matchesPart(window.value(QStringLiteral("id")).toString().trimmed())) {
        return true;
    }
    return windowMetadataKeysFor(window).contains(trimmed);
}

bool PhosphorLiveController::applyWindowUpsert(const QVariantMap& window)
{
    QStringList incomingIds;
    const auto collectId = [&incomingIds](const QString& raw) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) {
            return;
        }
        if (!incomingIds.contains(trimmed)) {
            incomingIds.append(trimmed);
        }
        const QString instanceId = PhosphorIdentity::WindowId::extractInstanceId(trimmed).trimmed();
        if (!instanceId.isEmpty() && !incomingIds.contains(instanceId)) {
            incomingIds.append(instanceId);
        }
    };
    collectId(window.value(QStringLiteral("stableId")).toString());
    collectId(window.value(QStringLiteral("foreignToplevelId")).toString());
    collectId(window.value(QStringLiteral("windowId")).toString());
    collectId(window.value(QStringLiteral("id")).toString());
    if (incomingIds.isEmpty()) {
        return false;
    }

    const QString logicalKey = logicalWindowKey(window);
    qsizetype existingIdx = -1;
    for (qsizetype i = 0; i < m_windows.size(); ++i) {
        const QVariantMap existing = m_windows[i].toMap();
        if (!logicalKey.isEmpty() && logicalWindowKey(existing) == logicalKey) {
            existingIdx = i;
            break;
        }
        const bool matched = std::any_of(incomingIds.cbegin(), incomingIds.cend(), [&existing](const QString& id) {
            return matchesWindowId(existing, id);
        });
        if (matched) {
            existingIdx = i;
            break;
        }
    }

    if (existingIdx >= 0 && m_windows[existingIdx].toMap() == window) {
        if (!m_hasSnapshot) {
            m_hasSnapshot = true;
            return true;
        }
        return false;
    }

    if (existingIdx >= 0) {
        m_windows[existingIdx] = window;
    } else {
        m_windows.append(window);
    }
    m_hasSnapshot = true;
    rebuildWindowMetadataKeys();
    syncPlacementMapsFromWindows();
    return true;
}

bool PhosphorLiveController::applyWindowRemoved(const QString& closedId)
{
    const QString trimmed = closedId.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    const QString instanceId = PhosphorIdentity::WindowId::extractInstanceId(trimmed).trimmed();

    bool removed = false;
    for (qsizetype i = m_windows.size() - 1; i >= 0; --i) {
        const QVariantMap entry = m_windows[i].toMap();
        if (!matchesWindowId(entry, trimmed)) {
            continue;
        }
        m_windows.removeAt(i);
        removed = true;
    }

    bool removedMetadataKey = false;
    for (auto it = m_windowMetadataKeys.begin(); it != m_windowMetadataKeys.end();) {
        const bool matchKey = it.key() == trimmed || (!instanceId.isEmpty() && it.key() == instanceId)
            || it.value().contains(trimmed) || (!instanceId.isEmpty() && it.value().contains(instanceId));
        if (matchKey) {
            it = m_windowMetadataKeys.erase(it);
            removedMetadataKey = true;
        } else {
            ++it;
        }
    }

    if (removed || removedMetadataKey) {
        m_hasSnapshot = true;
        rebuildWindowMetadataKeys();
        syncPlacementMapsFromWindows();
    }
    return removed;
}

void PhosphorLiveController::rebuildWindowMetadataKeys()
{
    m_windowMetadataKeys.clear();
    m_windowMetadataKeys.reserve(m_windows.size());
    for (const QVariant& item : std::as_const(m_windows)) {
        const QVariantMap win = item.toMap();
        const QString lk = logicalWindowKey(win);
        if (!lk.isEmpty()) {
            const QStringList keys = windowMetadataKeysFor(win);
            if (!keys.isEmpty()) {
                m_windowMetadataKeys.insert(lk, keys);
            }
        }
    }
}

void PhosphorLiveController::syncPlacementMapsFromWindows()
{
    prunePlacementMaps();
    if (m_placementMaps.isEmpty()) {
        return;
    }
    const QVariantList snapshot = buildWindowMetadataSnapshot(m_windows);
    for (const QPointer<PhosphorShell::PlacementMap>& map : std::as_const(m_placementMaps)) {
        if (map) {
            map->setWindowMetadataSnapshot(snapshot);
        }
    }
}

} // namespace PhosphorShellApp
