// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorIpc/IpcClient.h>

#include <QJsonArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

namespace PhosphorShellApp {

/**
 * @brief Optional live Phosphor compositor IPC bridge for Lambent bars and shells.
 *
 * Connects to `PHOSPHOR_SOCKET` (when set to an absolute path) through
 * `PhosphorIpc::IpcClient`. Subscribes to `workspaces` and `windows` events
 * and reads `workspaces.liveSnapshot()`. QML widgets read live layout modes,
 * active tags, tab group counts, scratchpads, and PiP portals. The controller
 * stays inert on compositors without `PHOSPHOR_SOCKET`.
 */
class PhosphorLiveController final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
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
    Q_PROPERTY(int tabGroupCount READ tabGroupCount NOTIFY tabGroupsChanged)
    Q_PROPERTY(int portalCount READ portalCount NOTIFY portalsChanged)
    Q_PROPERTY(int scratchpadCount READ scratchpadCount NOTIFY scratchpadsChanged)

public:
    static constexpr int InitialReconnectDelayMs = 500;
    static constexpr int MaxReconnectDelayMs = 5000;
    static constexpr int RefreshCoalesceMs = 16;

    explicit PhosphorLiveController(QObject* parent = nullptr);
    ~PhosphorLiveController() override;

    /// Overrides `PHOSPHOR_SOCKET` (empty disables, `std::nullopt` reads env).
    void setSocketPathOverride(std::optional<QString> path);
    [[nodiscard]] QString effectiveSocketPath() const;

    void start();
    void stop();

    [[nodiscard]] bool available() const noexcept
    {
        return m_available;
    }
    [[nodiscard]] bool connected() const noexcept
    {
        return m_connected;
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

    Q_INVOKABLE void refreshNow();
    Q_INVOKABLE void cycleLayoutMode(const QString& workspace = {});
    Q_INVOKABLE void toggleActiveTag(const QString& tag);
    Q_INVOKABLE void clearActiveTags();
    Q_INVOKABLE void activateWorkspace(const QString& workspace);
    Q_INVOKABLE void toggleScratchpad(const QString& name);
    Q_INVOKABLE void togglePortal(const QString& windowId);
    Q_INVOKABLE void focusWindow(const QString& windowId);

Q_SIGNALS:
    void availableChanged();
    void connectedChanged();
    void workspacesChanged();
    void tagsChanged();
    void windowsChanged();
    void tabGroupsChanged();
    void portalsChanged();
    void scratchpadsChanged();
    void snapshotChanged();

private:
    void updateAvailability();
    void attemptConnect();
    void scheduleReconnect();
    void subscribeEvents();
    void scheduleSnapshotRefresh();
    void requestLiveSnapshot();
    void applyLiveSnapshot(const QVariantMap& snapshot);
    void handleEvent(qint64 subscriptionId, const QString& target, const QString& signalName, const QJsonArray& args);
    void resetSnapshotState();
    [[nodiscard]] static QString resolveActiveLayoutMode(const QVariantList& workspaces, int activeWorkspace);

    PhosphorIpc::IpcClient m_client;
    QTimer m_reconnectTimer;
    QTimer m_refreshTimer;
    std::optional<QString> m_socketOverride;
    quint64 m_connectionGeneration = 0;
    int m_reconnectDelayMs = InitialReconnectDelayMs;
    bool m_started = false;
    bool m_available = false;
    bool m_connected = false;
    bool m_snapshotInFlight = false;
    bool m_snapshotPendingAfterFlight = false;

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
};

} // namespace PhosphorShellApp
