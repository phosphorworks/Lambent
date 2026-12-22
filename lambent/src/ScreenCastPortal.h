// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorWayland/CompositorLost.h>
#include <PhosphorWayland/ExtForeignToplevelList.h>
#include <PhosphorWayland/ExtImageCaptureSource.h>
#include <PhosphorWayland/ExtImageCopyCapture.h>
#include <PhosphorWayland/ShmBuffer.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QElapsedTimer>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

struct wl_callback;
struct wl_display;
struct wl_output;
struct wl_registry;

namespace PhosphorShellApp {

/// Integer 2D coordinate or size tuple (`(ii)`) for `org.freedesktop.impl.portal.ScreenCast`
/// stream properties (`position` and `size`).
struct PortalPoint
{
    qint32 x = 0;
    qint32 y = 0;

    [[nodiscard]] bool operator==(const PortalPoint&) const = default;
};

/// Stream entry `(ua{sv})` in `org.freedesktop.impl.portal.ScreenCast.Start` results.
struct ScreenCastStreamInfo
{
    quint32 nodeId = 0u;
    QVariantMap properties;

    [[nodiscard]] bool operator==(const ScreenCastStreamInfo&) const = default;
};

using ScreenCastStreamList = QList<ScreenCastStreamInfo>;

/// Backend restore-data tuple (`(suv)`) for `org.freedesktop.impl.portal.ScreenCast` v4.
struct PortalRestoreData
{
    QString vendor;
    quint32 version = 0u;
    QDBusVariant data;

    [[nodiscard]] bool operator==(const PortalRestoreData& other) const
    {
        return vendor == other.vendor && version == other.version && data.variant() == other.data.variant();
    }
};

QDBusArgument& operator<<(QDBusArgument& argument, const PortalPoint& point);
const QDBusArgument& operator>>(const QDBusArgument& argument, PortalPoint& point);

QDBusArgument& operator<<(QDBusArgument& argument, const ScreenCastStreamInfo& info);
const QDBusArgument& operator>>(const QDBusArgument& argument, ScreenCastStreamInfo& info);

QDBusArgument& operator<<(QDBusArgument& argument, const PortalRestoreData& restoreData);
const QDBusArgument& operator>>(const QDBusArgument& argument, PortalRestoreData& restoreData);

/// Negotiated raw video format published to a screen cast stream backend.
struct ScreenCastVideoFormat
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t wlShmFormat = 0;
    uint32_t framerateNum = 60;
    uint32_t framerateDen = 1;

    [[nodiscard]] bool isValid() const noexcept
    {
        return width > 0 && height > 0;
    }

    [[nodiscard]] bool operator==(const ScreenCastVideoFormat&) const = default;
};

/// Single captured SHM video frame handed to a `ScreenCastStream`.
struct ScreenCastFrameData
{
    const uint8_t* data = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    uint32_t wlShmFormat = 0;
    PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform transform =
        PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform::Normal;
    int64_t ptsNs = -1;
    QList<QRect> damageRects;
};

/// Abstract video publishing stream (implemented by PipeWire in production and fakes in tests).
class ScreenCastStream : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Connecting,
        Paused,
        Streaming,
        Error,
    };
    Q_ENUM(State)

    explicit ScreenCastStream(QObject* parent = nullptr)
        : QObject(parent)
    {
    }
    ~ScreenCastStream() override = default;

    [[nodiscard]] virtual quint32 nodeId() const = 0;
    [[nodiscard]] virtual quint64 pipewireSerial() const
    {
        return 0u;
    }
    [[nodiscard]] virtual State state() const = 0;
    virtual void updateFormat(const ScreenCastVideoFormat& format) = 0;
    virtual bool pushFrame(const ScreenCastFrameData& frame) = 0;
    virtual void stop() = 0;

Q_SIGNALS:
    void nodeIdReady(quint32 nodeId);
    void stateChanged(PhosphorShellApp::ScreenCastStream::State state);
    void errorOccurred(const QString& message);
};

/// Factory interface creating `ScreenCastStream` instances.
class ScreenCastStreamBackend
{
public:
    virtual ~ScreenCastStreamBackend() = default;

    [[nodiscard]] virtual std::unique_ptr<ScreenCastStream>
    createStream(const QString& name, const ScreenCastVideoFormat& initialFormat, QObject* parent = nullptr) = 0;
};

/// D-Bus `org.freedesktop.impl.portal.ScreenCast` backend (version 6).
///
/// Implements `CreateSession`, `SelectSources`, and `Start` alongside per-call
/// `org.freedesktop.impl.portal.Request` (`Close`) and per-session
/// `org.freedesktop.impl.portal.Session` (`Close`, `Closed`, `version`).
/// Captures outputs and foreign toplevel windows via `ext-image-copy-capture-v1`
/// and publishes raw video frames through a `ScreenCastStreamBackend` (default:
/// `libpipewire-0.3` `pw_stream`).
class ScreenCastPortal final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registeredChanged)
    Q_PROPERTY(int sessionCount READ sessionCount NOTIFY sessionCountChanged)

public:
    static constexpr const char* kDefaultServiceName = "org.freedesktop.impl.portal.desktop.lambent";
    static constexpr const char* kDesktopObjectPath = "/org/freedesktop/portal/desktop";
    static constexpr const char* kScreenCastInterface = "org.freedesktop.impl.portal.ScreenCast";
    static constexpr const char* kRequestInterface = "org.freedesktop.impl.portal.Request";
    static constexpr const char* kSessionInterface = "org.freedesktop.impl.portal.Session";
    static constexpr const char* kPropertiesInterface = "org.freedesktop.DBus.Properties";

    static constexpr quint32 kScreenCastVersion = 6u;
    static constexpr quint32 kSessionVersion = 1u;

    static constexpr quint32 kSourceTypeMonitor = 1u;
    static constexpr quint32 kSourceTypeWindow = 2u;
    static constexpr quint32 kAvailableSourceTypes = kSourceTypeMonitor | kSourceTypeWindow;

    static constexpr quint32 kCursorModeHidden = 1u;
    static constexpr quint32 kCursorModeEmbedded = 2u;
    static constexpr quint32 kAvailableCursorModes = kCursorModeHidden | kCursorModeEmbedded;

    static constexpr quint32 kPersistModeNone = 0u;
    static constexpr quint32 kPersistModeApplication = 1u;
    static constexpr quint32 kPersistModeExplicit = 2u;

    static constexpr std::size_t kMaxSessions = 16;
    static constexpr std::size_t kMaxRestoreTokens = 64;
    static constexpr int kDefaultStartTimeoutMs = 5000;
    static constexpr int kDefaultFrameIntervalMs = 16;
    static constexpr int kMaxConstraintRetries = 4;
    static constexpr int kMaxFrameDimension = 16384;
    static constexpr qint64 kMaxFramePixels = 64LL * 1024LL * 1024LL;

    struct AvailableSource
    {
        quint32 sourceType = kSourceTypeMonitor;
        QString id;
        QString label;
        QString appId;
        QRect geometry;
    };

    struct SourcePickRequest
    {
        QString handlePath;
        QString sessionHandle;
        QString appId;
        QString parentWindow;
        quint32 allowedTypes = kSourceTypeMonitor;
        bool multiple = false;
        quint32 cursorMode = kCursorModeHidden;
        quint32 persistMode = kPersistModeNone;
        QString restoreToken;
        std::vector<AvailableSource> candidates;
    };

    struct SelectedSource
    {
        quint32 sourceType = kSourceTypeMonitor;
        QString id;

        [[nodiscard]] bool operator==(const SelectedSource&) const = default;
    };

    using SourcePickerCancel = std::function<void()>;
    using SourcePickerFinish = std::function<void(quint32 responseCode, const std::vector<SelectedSource>& selected)>;
    using SourcePickerHandler =
        std::function<SourcePickerCancel(const SourcePickRequest& request, SourcePickerFinish finish)>;

    explicit ScreenCastPortal(QObject* parent = nullptr);
    ScreenCastPortal(QDBusConnection connection, QString serviceName, QObject* parent = nullptr);
    ~ScreenCastPortal() override;

    static void registerDBusTypes();

    /// Stable per-source `mapping_id` (`s`) published on ScreenCast v5+ streams.
    [[nodiscard]] static QString mappingIdForSource(quint32 sourceType, const QString& sourceId);

    /// Create the default `libpipewire-0.3` stream backend.
    [[nodiscard]] static std::unique_ptr<ScreenCastStreamBackend> createPipeWireStreamBackend();

    /// Register standalone on `m_serviceName` and `/org/freedesktop/portal/desktop`.
    bool registerPortal();
    void unregisterPortal();
    [[nodiscard]] bool isRegistered() const noexcept
    {
        return m_registered;
    }

    /// Introspection XML fragment, properties, and message dispatcher for a shared `PortalDesktopHost`.
    [[nodiscard]] static QString desktopIntrospectionXml();
    [[nodiscard]] static QVariantMap desktopProperties();
    bool handleDesktopMessage(const QDBusMessage& message);
    void setExternallyRegistered(bool registered);

    [[nodiscard]] int sessionCount() const noexcept
    {
        return static_cast<int>(m_sessions.size());
    }

    /// Close all active sessions and fail any pending `Start` requests.
    void abortAll();

    /// Set the bounded `Start` setup timeout in milliseconds (clamped to `[10, 60000]`).
    void setStartTimeoutMs(int timeoutMs);
    [[nodiscard]] int startTimeoutMs() const noexcept
    {
        return m_startTimeoutMs;
    }

    /// Set the target frame pacing interval in milliseconds (clamped to `[0, 1000]`).
    void setFrameIntervalMs(int intervalMs);
    [[nodiscard]] int frameIntervalMs() const noexcept
    {
        return m_frameIntervalMs;
    }

    /// Inject a custom stream backend. Passing null restores the lazy PipeWire default.
    void setStreamBackend(std::unique_ptr<ScreenCastStreamBackend> backend);

    /// Install an interactive source-chooser hook for `Start`. Passing an empty handler restores deterministic
    /// fallback.
    void setSourcePicker(SourcePickerHandler handler);

    /// Use an explicit Wayland display instead of Qt's display (for in-process mock compositor tests).
    void setWaylandDisplay(struct wl_display* display);

    /// Lazily bind Wayland capture and toplevel managers.
    void ensureWaylandInitialized();
    [[nodiscard]] bool isWaylandInitialized() const noexcept
    {
        return m_waylandInitialized;
    }
    [[nodiscard]] bool canCapture() const;

Q_SIGNALS:
    void registeredChanged();
    void sessionCountChanged();

private:
    class DesktopVirtualObject;
    class RequestVirtualObject;
    class SessionVirtualObject;

    enum class SessionState {
        Created,
        SourcesSelected,
        Starting,
        Active,
        Closed,
    };

    struct BoundOutput
    {
        ScreenCastPortal* owner = nullptr;
        struct wl_output* proxy = nullptr;
        uint32_t globalName = 0;
        uint32_t version = 0;
        QString name;
        int32_t x = 0;
        int32_t y = 0;
        int32_t modeWidth = 0;
        int32_t modeHeight = 0;
        int32_t scale = 1;
        int32_t transform = 0;
        bool done = false;

        [[nodiscard]] QRect logicalRect() const noexcept;
    };

    struct StreamEntry
    {
        quint32 sourceType = kSourceTypeMonitor;
        QString sourceId;
        QString mappingId;
        QString streamName;
        QRect logicalRect;
        QSize reportedSize;
        PhosphorWayland::ExtImageCaptureSource source;
        std::unique_ptr<PhosphorWayland::ExtImageCopyCaptureSession> captureSession;
        PhosphorWayland::ShmBuffer shmBuffer;
        std::unique_ptr<PhosphorWayland::ExtImageCopyCaptureFrame> frame;
        std::unique_ptr<ScreenCastStream> stream;
        std::unique_ptr<QTimer> nextFrameTimer;
        QElapsedTimer lastFrameTimer;
        ScreenCastVideoFormat currentFormat;
        quint64 constraintsGeneration = 0;
        quint64 bufferConstraintsGeneration = 0;
        int constraintRetries = 0;
        bool waitingForConstraints = false;
        quint32 nodeId = 0u;
        quint64 pipewireSerial = 0u;
    };

    struct StartSyncState
    {
        QPointer<ScreenCastPortal> owner;
        quint64 sessionId = 0u;
        quint64 startGeneration = 0u;
        int remainingRounds = 0;
        struct wl_callback* callback = nullptr;

        ~StartSyncState();
    };

    struct SessionEntry
    {
        quint64 id = 0u;
        QString sessionHandle;
        QString sessionId;
        QString ownerService;
        QString appId;
        SessionState state = SessionState::Created;
        quint32 allowedTypes = kSourceTypeMonitor;
        bool multiple = false;
        quint32 cursorMode = kCursorModeHidden;
        quint32 persistMode = kPersistModeNone;
        QString restoreToken;
        std::vector<SelectedSource> restoredSourcesFromData;
        QPointer<SessionVirtualObject> sessionObject;

        // Pending Start state
        quint64 startGeneration = 0u;
        QString startHandlePath;
        QString parentWindow;
        QDBusMessage startMessage;
        QPointer<RequestVirtualObject> startRequestObject;
        std::unique_ptr<QTimer> startTimeoutTimer;
        std::unique_ptr<StartSyncState> startSync;
        SourcePickerCancel pickerCancel;

        // Active / starting streams
        std::vector<SelectedSource> selectedSources;
        std::vector<std::unique_ptr<StreamEntry>> streams;
    };

    struct RestoreRecord
    {
        QString token;
        QString appId;
        std::vector<SelectedSource> sources;
    };

    bool handlePropertiesCall(const QDBusMessage& message);
    bool handleCreateSessionCall(const QDBusMessage& message);
    bool handleSelectSourcesCall(const QDBusMessage& message);
    bool handleStartCall(const QDBusMessage& message);
    void handleRequestClose(const QString& handlePath, const QDBusMessage& message);
    void handleSessionClose(const QString& sessionHandle, const QDBusMessage& message);
    void handlePeerDisconnected(const QString& serviceName);

private Q_SLOTS:
    void handleCompositorLost();

private:
    [[nodiscard]] bool hasObjectPathInUse(const QString& path) const;
    [[nodiscard]] SessionEntry* findSessionById(quint64 sessionId) const;
    [[nodiscard]] SessionEntry* findSessionByHandle(const QString& sessionHandle) const;
    [[nodiscard]] std::unique_ptr<SessionEntry> takeSessionById(quint64 sessionId);

    void watchPeer(const QString& serviceName);
    void unwatchPeerIfUnused(const QString& serviceName);
    void sendPortalReply(const QDBusMessage& message, quint32 responseCode, const QVariantMap& results = {}) const;

    [[nodiscard]] ScreenCastStreamBackend* ensureStreamBackend();
    [[nodiscard]] std::vector<AvailableSource> collectAvailableSources(quint32 allowedTypes) const;
    [[nodiscard]] std::vector<SelectedSource>
    matchSelectedSources(const std::vector<SelectedSource>& requested, quint32 allowedTypes, bool multiple,
                         const std::vector<AvailableSource>& candidates) const;
    [[nodiscard]] std::vector<SelectedSource>
    resolveRestoredSources(const QString& appId, const QString& token, quint32 allowedTypes, bool multiple,
                           const std::vector<AvailableSource>& candidates) const;
    [[nodiscard]] QString storeRestoreSources(const QString& appId, const std::vector<SelectedSource>& sources);

    [[nodiscard]] struct wl_display* activeWaylandDisplay() const;
    void beginInitialWaylandSync(int remainingRounds);
    void beginAsyncWaylandSyncForStart(quint64 sessionId, quint64 startGen, int remainingRounds);
    void continueStartAfterWaylandReady(quint64 sessionId, quint64 startGen);
    void beginSessionStreams(quint64 sessionId, const std::vector<SelectedSource>& selected);
    void wireStreamEntry(SessionEntry& session, std::size_t streamIndex);
    void onCaptureConstraintsUpdated(quint64 sessionId, std::size_t streamIndex);
    void onStreamNodeIdReady(quint64 sessionId, std::size_t streamIndex, quint32 nodeId);
    void onStreamStateChanged(quint64 sessionId, std::size_t streamIndex, ScreenCastStream::State state);
    void onStreamError(quint64 sessionId, std::size_t streamIndex, const QString& errorMessage);
    void onCaptureSessionStopped(quint64 sessionId, std::size_t streamIndex);

    void scheduleNextFrame(quint64 sessionId, std::size_t streamIndex, bool backpressure = false);
    void captureNextFrame(quint64 sessionId, std::size_t streamIndex);
    void onFrameReady(quint64 sessionId, std::size_t streamIndex);
    void onFrameFailed(quint64 sessionId, std::size_t streamIndex,
                       PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason reason);

    void checkStartCompleted(quint64 sessionId);
    void finishPendingStart(quint64 sessionId, quint32 responseCode, const QVariantMap& results, bool sendReply = true,
                            bool synchronous = false);
    void cleanupSessionStreams(SessionEntry& session, bool synchronous);
    void cleanupPendingStartResources(SessionEntry& session, bool synchronous);
    void closeSession(quint64 sessionId, bool emitClosedSignal, bool sendStartFailureReply, bool synchronous,
                      bool emitQtSignals);
    void closeAllSessions(bool emitClosedSignals, bool synchronous, bool emitQtSignals);
    void unregisterPortalInternal(bool emitSignals);

    void teardownWayland();
    void setupOutputRegistry();
    void teardownOutputRegistry();
    void flushExplicitDisplay() const;
    void bindOutputGlobal(uint32_t name, uint32_t version);
    void removeOutputGlobal(uint32_t name);

    static void handleRegistryGlobal(void* data, struct wl_registry* registry, uint32_t name, const char* interface,
                                     uint32_t version);
    static void handleRegistryGlobalRemove(void* data, struct wl_registry* registry, uint32_t name);
    static void handleOutputGeometry(void* data, struct wl_output* output, int32_t x, int32_t y, int32_t physicalWidth,
                                     int32_t physicalHeight, int32_t subpixel, const char* make, const char* model,
                                     int32_t transform);
    static void handleOutputMode(void* data, struct wl_output* output, uint32_t flags, int32_t width, int32_t height,
                                 int32_t refresh);
    static void handleOutputDone(void* data, struct wl_output* output);
    static void handleOutputScale(void* data, struct wl_output* output, int32_t factor);
    static void handleOutputName(void* data, struct wl_output* output, const char* name);
    static void handleOutputDescription(void* data, struct wl_output* output, const char* description);

    QDBusConnection m_connection;
    QString m_serviceName;
    QDBusServiceWatcher m_serviceWatcher;
    QSet<QString> m_watchedPeers;
    std::unique_ptr<DesktopVirtualObject> m_desktopObject;
    std::vector<std::unique_ptr<SessionEntry>> m_sessions;
    std::deque<RestoreRecord> m_restoreStore;
    quint64 m_nextSessionId = 1u;

    int m_startTimeoutMs = kDefaultStartTimeoutMs;
    int m_frameIntervalMs = kDefaultFrameIntervalMs;
    bool m_registered = false;
    bool m_ownsDesktopRegistration = false;

    bool m_useQtDisplay = true;
    struct wl_display* m_explicitDisplay = nullptr;
    bool m_waylandInitialized = false;
    bool m_waylandSynced = false;
    bool m_compositorLost = false;
    bool m_quitting = false;
    PhosphorWayland::CompositorLostCookie m_compositorLostCookie = 0;
    std::unique_ptr<StartSyncState> m_initSync;
    std::unique_ptr<PhosphorWayland::ExtImageCaptureSourceManager> m_sourceManager;
    std::unique_ptr<PhosphorWayland::ExtImageCopyCaptureManager> m_captureManager;
    std::unique_ptr<PhosphorWayland::ExtForeignToplevelList> m_toplevelList;
    struct wl_registry* m_outputRegistry = nullptr;
    std::vector<std::unique_ptr<BoundOutput>> m_boundOutputs;

    std::unique_ptr<ScreenCastStreamBackend> m_streamBackend;
    SourcePickerHandler m_sourcePicker;
};

} // namespace PhosphorShellApp

Q_DECLARE_METATYPE(PhosphorShellApp::PortalPoint)
Q_DECLARE_METATYPE(PhosphorShellApp::ScreenCastStreamInfo)
Q_DECLARE_METATYPE(PhosphorShellApp::ScreenCastStreamList)
Q_DECLARE_METATYPE(PhosphorShellApp::PortalRestoreData)
Q_DECLARE_METATYPE(PhosphorShellApp::ScreenCastStream::State)
