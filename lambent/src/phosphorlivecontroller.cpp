// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhosphorLiveController.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QPointer>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcPhosphorLive, "lambent.phosphorlive", QtWarningMsg)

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

    QObject::connect(&m_client, &PhosphorIpc::IpcClient::connected, this, [this]() {
        ++m_connectionGeneration;
        m_reconnectDelayMs = InitialReconnectDelayMs;
        m_reconnectTimer.stop();
        if (!m_connected) {
            m_connected = true;
            Q_EMIT connectedChanged();
        }
        subscribeEvents();
        requestLiveSnapshot();
    });

    QObject::connect(&m_client, &PhosphorIpc::IpcClient::closed, this, [this](const QString& reason) {
        // Ignore superseded queued closed() signals after a new connection has started.
        if (m_client.state() != PhosphorIpc::IpcClient::State::Unconnected) {
            return;
        }
        qCDebug(lcPhosphorLive) << "Phosphor IPC closed:" << reason;
        ++m_connectionGeneration;
        m_refreshTimer.stop();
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
    ++m_connectionGeneration;
    m_reconnectTimer.stop();
    m_refreshTimer.stop();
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
    m_snapshotInFlight = false;
    m_snapshotPendingAfterFlight = false;
    m_client.close();
    if (m_connected) {
        m_connected = false;
        Q_EMIT connectedChanged();
    }
    resetSnapshotState();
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
    requestLiveSnapshot();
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

    if (!wsChanged && !tgChanged && !winChanged && !grpChanged && !prtChanged && !padChanged) {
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

void PhosphorLiveController::handleEvent(qint64 /*subscriptionId*/, const QString& target, const QString& signalName,
                                         const QJsonArray& args)
{
    if (!m_connected) {
        return;
    }

    bool wsChanged = false;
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
    if (grpChanged) {
        Q_EMIT tabGroupsChanged();
    }
    if (prtChanged) {
        Q_EMIT portalsChanged();
    }
    if (padChanged) {
        Q_EMIT scratchpadsChanged();
    }
    if (wsChanged || grpChanged || prtChanged || padChanged) {
        Q_EMIT snapshotChanged();
    }
}

void PhosphorLiveController::resetSnapshotState()
{
    const bool wsChanged = (m_activeWorkspace != 0) || !m_activeProject.isEmpty() || !m_activeLayoutMode.isEmpty()
        || !m_workspaces.isEmpty();
    const bool tgChanged = !m_activeTags.isEmpty() || !m_knownTags.isEmpty() || m_tagViewActive;
    const bool winChanged = !m_windows.isEmpty();
    const bool grpChanged = !m_tabGroups.isEmpty();
    const bool prtChanged = !m_portals.isEmpty();
    const bool padChanged = !m_scratchpads.isEmpty();
    if (!wsChanged && !tgChanged && !winChanged && !grpChanged && !prtChanged && !padChanged) {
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
    m_tabGroups.clear();
    m_portals.clear();
    m_scratchpads.clear();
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

} // namespace PhosphorShellApp
