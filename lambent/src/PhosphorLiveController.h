// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorIpc/IpcClient.h>

#include <QFuture>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <expected>
#include <functional>
#include <optional>

namespace PhosphorShell {
class PlacementMap;
class Workspaces;
}

namespace PhosphorShellApp {

/**
 * @brief Optional live Phosphor compositor IPC bridge for Lambent bars and shells.
 *
 * Connects to `PHOSPHOR_SOCKET` (when set to an absolute path) through
 * `PhosphorIpc::IpcClient`. Subscribes to `workspaces`, `windows`, `effects`,
 * and `binds` events and reads `workspaces.liveSnapshot()`,
 * `effects.overviewState()`, `session.status()`, and `binds.list()`. QML
 * widgets read live layout modes, active tags, tab group counts, scratchpads,
 * PiP portals, native overview state, session sleep/logout capabilities, and
 * compositor keybinds. The controller stays inert on compositors without
 * `PHOSPHOR_SOCKET`.
 */
class PhosphorLiveController final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(bool hasSnapshot READ hasSnapshot NOTIFY snapshotChanged)
    Q_PROPERTY(int activeWorkspace READ activeWorkspace NOTIFY workspacesChanged)
    Q_PROPERTY(QString activeProject READ activeProject NOTIFY workspacesChanged)
    Q_PROPERTY(QString activeLayoutMode READ activeLayoutMode NOTIFY workspacesChanged)
    Q_PROPERTY(QStringList activeTags READ activeTags NOTIFY tagsChanged)
    Q_PROPERTY(QStringList knownTags READ knownTags NOTIFY tagsChanged)
    Q_PROPERTY(bool tagViewActive READ tagViewActive NOTIFY tagsChanged)
    Q_PROPERTY(QVariantList workspaces READ workspaces NOTIFY workspacesChanged)
    Q_PROPERTY(QVariantList windows READ windows NOTIFY windowsChanged)
    Q_PROPERTY(QVariantList tabGroups READ tabGroups NOTIFY tabGroupsChanged)
    Q_PROPERTY(QVariantList portals READ portals NOTIFY portalsChanged)
    Q_PROPERTY(QVariantList scratchpads READ scratchpads NOTIFY scratchpadsChanged)
    /// The names of the outputs that show a fullscreen window now, from the
    /// compositor. Read it only while fullscreenOutputsKnown is true: a
    /// Phosphor that does not send the list leaves it unknown.
    Q_PROPERTY(QStringList fullscreenOutputs READ fullscreenOutputs NOTIFY fullscreenOutputsChanged)
    Q_PROPERTY(bool fullscreenOutputsKnown READ fullscreenOutputsKnown NOTIFY fullscreenOutputsChanged)
    Q_PROPERTY(int tabGroupCount READ tabGroupCount NOTIFY tabGroupsChanged)
    Q_PROPERTY(int portalCount READ portalCount NOTIFY portalsChanged)
    Q_PROPERTY(int scratchpadCount READ scratchpadCount NOTIFY scratchpadsChanged)
    Q_PROPERTY(bool overviewActive READ overviewActive NOTIFY overviewActiveChanged)
    Q_PROPERTY(bool sessionStatusKnown READ sessionStatusKnown NOTIFY sessionStatusChanged)
    Q_PROPERTY(bool sessionLockBeforeSleep READ sessionLockBeforeSleep NOTIFY sessionStatusChanged)
    Q_PROPERTY(bool sessionSleepInhibitorHeld READ sessionSleepInhibitorHeld NOTIFY sessionStatusChanged)
    Q_PROPERTY(bool sessionLocked READ sessionLocked NOTIFY sessionLockedChanged)
    Q_PROPERTY(bool compositorOwnsSleepLock READ compositorOwnsSleepLock NOTIFY sessionStatusChanged)
    Q_PROPERTY(int compositorIdleLockTimeoutSec READ compositorIdleLockTimeoutSec NOTIFY sessionStatusChanged)
    Q_PROPERTY(int compositorIdleDpmsTimeoutSec READ compositorIdleDpmsTimeoutSec NOTIFY sessionStatusChanged)
    Q_PROPERTY(QVariantList binds READ binds NOTIFY bindsChanged)
    Q_PROPERTY(QVariantList shortcutRows READ shortcutRows NOTIFY bindsChanged)
    Q_PROPERTY(QVariantMap shellBindings READ shellBindings NOTIFY bindsChanged)

public:
    static constexpr int InitialReconnectDelayMs = 500;
    static constexpr int MaxReconnectDelayMs = 5000;
    static constexpr int RefreshCoalesceMs = 16;
    static constexpr int FramesSettleMs = 120;
    static constexpr int SessionStatusRetryMs = 250;
    static constexpr int MaxSessionStatusRetries = 4;

    explicit PhosphorLiveController(QObject* parent = nullptr);
    ~PhosphorLiveController() override;

    /// Overrides `PHOSPHOR_SOCKET` (empty disables, `std::nullopt` reads env).
    void setSocketPathOverride(std::optional<QString> path);
    [[nodiscard]] QString effectiveSocketPath() const;

    void start();
    void stop();

    /// Attach a PlacementMap instance to receive live window metadata (`appId`,
    /// `title`, `iconName`, and `frameGeometry`) from Phosphor IPC snapshots
    /// and window events. Destroyed maps detach automatically via QPointer.
    void attachPlacementMap(PhosphorShell::PlacementMap* map);
    void detachPlacementMap(PhosphorShell::PlacementMap* map);

    /// Lets @p workspaces rename a workspace while the compositor is connected. ext-workspace-v1 has no request for it.
    void attachWorkspaces(PhosphorShell::Workspaces* workspaces);
    /// Gives the workspace with the ext-workspace id @p id a name. @p done gets an empty text, or the reason of the
    /// failure for the user. It is called once, unless this object is destroyed first. No answer within
    /// @p timeLimitMs is a failure.
    void renameWorkspace(const QString& id, const QString& name, const std::function<void(const QString&)>& done,
                         int timeLimitMs = 5000);

    [[nodiscard]] bool available() const noexcept
    {
        return m_available;
    }
    [[nodiscard]] bool connected() const noexcept
    {
        return m_connected;
    }
    [[nodiscard]] bool hasSnapshot() const noexcept
    {
        return m_hasSnapshot;
    }
    [[nodiscard]] int activeWorkspace() const noexcept
    {
        return m_activeWorkspace;
    }
    [[nodiscard]] QString activeProject() const
    {
        return m_activeProject;
    }
    [[nodiscard]] QString activeLayoutMode() const
    {
        return m_activeLayoutMode;
    }
    [[nodiscard]] QStringList activeTags() const
    {
        return m_activeTags;
    }
    [[nodiscard]] QStringList knownTags() const
    {
        return m_knownTags;
    }
    [[nodiscard]] bool tagViewActive() const noexcept
    {
        return m_tagViewActive;
    }
    [[nodiscard]] QVariantList workspaces() const
    {
        return m_workspaces;
    }
    [[nodiscard]] QVariantList windows() const
    {
        return m_windows;
    }
    [[nodiscard]] QVariantList tabGroups() const
    {
        return m_tabGroups;
    }
    [[nodiscard]] QVariantList portals() const
    {
        return m_portals;
    }
    [[nodiscard]] QVariantList scratchpads() const
    {
        return m_scratchpads;
    }
    /// The output that the user works on: that of the focused window, or else
    /// the one that Phosphor names. Empty when neither is known.
    [[nodiscard]] QString focusedOutput() const;
    [[nodiscard]] QStringList fullscreenOutputs() const
    {
        return m_fullscreenOutputs.value_or(QStringList{});
    }
    [[nodiscard]] bool fullscreenOutputsKnown() const noexcept
    {
        return m_fullscreenOutputs.has_value();
    }
    [[nodiscard]] int tabGroupCount() const noexcept
    {
        return static_cast<int>(m_tabGroups.size());
    }
    [[nodiscard]] int portalCount() const noexcept
    {
        return static_cast<int>(m_portals.size());
    }
    [[nodiscard]] int scratchpadCount() const noexcept
    {
        return static_cast<int>(m_scratchpads.size());
    }
    [[nodiscard]] bool overviewActive() const noexcept
    {
        return m_overviewActive;
    }
    /// Phosphor runs the desktop of this computer, and not a window in another session. False until it tells.
    [[nodiscard]] bool isFullSession() const noexcept
    {
        return m_isFullSession;
    }
    [[nodiscard]] bool sessionStatusKnown() const noexcept
    {
        return m_sessionStatusKnown;
    }
    [[nodiscard]] bool sessionLockBeforeSleep() const noexcept
    {
        return m_sessionLockBeforeSleep;
    }
    [[nodiscard]] bool sessionSleepInhibitorHeld() const noexcept
    {
        return m_sessionSleepInhibitorHeld;
    }
    /// The compositor holds the lock of the session. False until it tells. When
    /// the connection ends, the last state stays until the next one tells, so a
    /// lost connection does not read as an unlocked session.
    [[nodiscard]] bool sessionLocked() const noexcept
    {
        return m_sessionLocked;
    }
    [[nodiscard]] bool compositorOwnsSleepLock() const noexcept
    {
        return m_connected && m_sessionStatusKnown && m_sessionLockBeforeSleep && m_sessionSleepInhibitorHeld;
    }
    [[nodiscard]] int compositorIdleLockTimeoutSec() const noexcept
    {
        return m_compositorIdleLockTimeoutSec;
    }
    [[nodiscard]] int compositorIdleDpmsTimeoutSec() const noexcept
    {
        return m_compositorIdleDpmsTimeoutSec;
    }
    [[nodiscard]] QVariantList binds() const
    {
        return m_binds;
    }
    [[nodiscard]] QVariantList shortcutRows() const
    {
        return m_shortcutRows;
    }
    [[nodiscard]] QVariantMap shellBindings() const
    {
        return m_shellBindings;
    }

    Q_INVOKABLE void refreshNow();
    Q_INVOKABLE void refreshBinds();
    /// What Phosphor tells of the idle time.
    struct IdleState
    {
        bool idle = false;
        /// Something stops the idle time: the shell, another app or a window.
        bool inhibited = false;

        bool operator==(const IdleState&) const = default;
    };
    [[nodiscard]] const IdleState& idleState() const noexcept
    {
        return m_idleState;
    }
    /// Stops the idle time of Phosphor until releaseIdle() or the end of the
    /// connection. @p done gets the ID, or the message of the error. It gets
    /// nothing when the connection closes first.
    void inhibitIdle(const QString& reason, std::function<void(std::expected<QString, QString>)> done);
    /// Phosphor lets this program run the idle times, on the present connection. Phosphor runs them in each other case:
    /// before its answer, after an error, and without a connection.
    [[nodiscard]] bool idleClaimed() const noexcept
    {
        return m_idleClaimed;
    }
    /// False while the shell has no scene, so it cannot lock. Phosphor then runs the idle times. A claim ends only with
    /// its connection, so this connects again.
    void setClaimsIdle(bool claims);
    void releaseIdle(const QString& id);

    Q_INVOKABLE void refreshSessionStatus();
    Q_INVOKABLE void cycleLayoutMode(const QString& workspace = {});
    Q_INVOKABLE void toggleActiveTag(const QString& tag);
    Q_INVOKABLE void clearActiveTags();
    Q_INVOKABLE void activateWorkspace(const QString& workspace);
    Q_INVOKABLE void toggleScratchpad(const QString& name);
    Q_INVOKABLE void togglePortal(const QString& windowId);
    Q_INVOKABLE void focusWindow(const QString& windowId);
    Q_INVOKABLE bool setOverview(bool active);
    Q_INVOKABLE bool toggleOverview();
    Q_INVOKABLE bool requestLogout();
    /// The activation token of a command, for the app @p appId. A click has an input event that shows the user acted. A
    /// command has none, so the compositor makes its token. The text is empty when the compositor gives none.
    [[nodiscard]] QFuture<QString> requestCommandToken(const QString& appId);
    [[nodiscard]] Q_INVOKABLE QVariantList mergeShortcutCatalog(const QVariantList& daemonRows) const;

    /// Normalizes a compositor combo string (e.g. "Super+Return") into
    /// portable Qt/cheatsheet trigger syntax ("Meta+Return").
    [[nodiscard]] static QString normalizeBindCombo(const QString& combo);
    /// Resolves a Phosphor `binds.list` entry to one of the canonical shell
    /// action IDs (`launcher.toggle`, `dashboard.toggle`, etc.), or empty.
    [[nodiscard]] static QString resolveShellActionId(const QVariantMap& bind);
    /// Converts Phosphor `binds.list` entries into cheatsheet catalog rows.
    [[nodiscard]] static QVariantList buildShortcutRowsFromBinds(const QVariantList& binds,
                                                                 QVariantMap* outShellBindings = nullptr);
    /// Resolves a Phosphor IPC window entry to its canonical composite windowId
    /// (`appId|foreignToplevelId` or `appId|stableId`, else bare identifier) so
    /// WindowThumbnail matches the foreign-toplevel identifier via
    /// `PhosphorIdentity::WindowId::extractInstanceId`.
    [[nodiscard]] static QString resolveWindowId(const QVariantMap& window);
    /// Collects deduplicated PlacementMap metadata keys (canonical composite
    /// and bare forms of `stableId`, `foreignToplevelId`, `windowId`, or `id`).
    [[nodiscard]] static QStringList windowMetadataKeysFor(const QVariantMap& window);
    /// Builds a `PlacementMap::setWindowMetadataSnapshot` payload from Phosphor
    /// IPC window entries, including validated global logical frame geometry
    /// (`frameX`, `frameY`, `frameWidth`, `frameHeight`) and the keyboard focus
    /// (`focused`), which the placement service does not have for a snapping screen.
    [[nodiscard]] static QVariantList buildWindowMetadataSnapshot(const QVariantList& windows);

Q_SIGNALS:
    void availableChanged();
    void connectedChanged();
    void workspacesChanged();
    void tagsChanged();
    void windowsChanged();
    /// The frames in `windows` changed and now rest. A move or a resize sends no
    /// `windowsChanged`, because it would come for each step of the pointer.
    void windowFramesSettled();
    void tabGroupsChanged();
    void portalsChanged();
    void scratchpadsChanged();
    void fullscreenOutputsChanged();
    /// Phosphor names another output for focusedOutput().
    void activeOutputChanged();
    void snapshotChanged();
    void overviewActiveChanged();
    void sessionStatusChanged();
    void sessionLockedChanged();
    void bindsChanged();
    void idleStateChanged();
    void idleClaimedChanged();
    void logoutFailed(const QString& error);
    void systemBellRequested(const QVariantMap& event);

private:
    void updateAvailability();
    void attemptConnect();
    void scheduleReconnect();
    void subscribeEvents();
    void scheduleSnapshotRefresh();
    void requestLiveSnapshot();
    void requestOverviewState();
    void requestSessionStatus();
    void requestBindsList();
    void applyLiveSnapshot(const QVariantMap& snapshot);
    void applyOverviewState(const QVariantMap& state);
    void applySessionStatus(const QVariantMap& status);
    void setSessionLocked(bool locked);
    void setIdleState(IdleState state);
    void claimIdle();
    void setIdleClaimed(bool claimed);
    void applyBinds(const QVariantList& binds);
    bool applyWindowUpsert(const QVariantMap& window, bool allowPureGeometryFastPath = false,
                           bool* outPureGeometryUpdate = nullptr);
    bool applyWindowRemoved(const QString& closedId);
    void rebuildWindowMetadataKeys();
    void syncPlacementMapsFromWindows();
    void pushWindowFrameGeometry(const QStringList& keys, const std::optional<QRectF>& frameGeometry);
    void prunePlacementMaps();
    void handleEvent(qint64 subscriptionId, const QString& target, const QString& signalName, const QJsonArray& args);
    void resetSnapshotState();
    [[nodiscard]] static QString resolveActiveLayoutMode(const QVariantList& workspaces, int activeWorkspace);
    [[nodiscard]] static QString logicalWindowKey(const QVariantMap& window);
    [[nodiscard]] static bool matchesWindowId(const QVariantMap& window, const QString& windowId);

    PhosphorIpc::IpcClient m_client;
    QTimer m_reconnectTimer;
    QTimer m_refreshTimer;
    QTimer m_framesTimer;
    QTimer m_sessionStatusRetryTimer;
    std::optional<QString> m_socketOverride;
    quint64 m_connectionGeneration = 0;
    int m_reconnectDelayMs = InitialReconnectDelayMs;
    int m_sessionStatusRetries = 0;
    bool m_started = false;
    bool m_available = false;
    bool m_connected = false;
    bool m_hasSnapshot = false;
    bool m_snapshotInFlight = false;
    bool m_snapshotPendingAfterFlight = false;
    /// Phosphor refused the list of binds because the session was locked.
    bool m_bindsRefused = false;

    int m_activeWorkspace = 0;
    QString m_activeProject;
    QString m_activeLayoutMode;
    QStringList m_activeTags;
    QStringList m_knownTags;
    bool m_tagViewActive = false;
    QVariantList m_workspaces;
    QVariantList m_windows;
    QVariantList m_tabGroups;
    QVariantList m_portals;
    QVariantList m_scratchpads;
    std::optional<QStringList> m_fullscreenOutputs;
    /// Empty with a Phosphor that does not name it.
    QString m_activeOutput;
    bool m_overviewActive = false;
    bool m_sessionStatusKnown = false;
    bool m_isFullSession = false;
    bool m_sessionLocked = false;
    IdleState m_idleState;
    bool m_idleClaimed = false;
    bool m_claimsIdle = true;
    bool m_sessionLockBeforeSleep = false;
    bool m_sessionSleepInhibitorHeld = false;
    int m_compositorIdleLockTimeoutSec = 0;
    int m_compositorIdleDpmsTimeoutSec = 0;
    QVariantList m_binds;
    QVariantList m_shortcutRows;
    QVariantMap m_shellBindings;
    QList<QPointer<PhosphorShell::PlacementMap>> m_placementMaps;
    QHash<QString, QStringList> m_windowMetadataKeys;
    QVariantMap m_lastPlacementMetadata;
    bool m_placementMetadataCacheValid = false;
};

} // namespace PhosphorShellApp
