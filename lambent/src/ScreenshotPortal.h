// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "PortalColor.h"

#include <PhosphorWayland/CompositorLost.h>
#include <PhosphorWayland/ExtForeignToplevelList.h>
#include <PhosphorWayland/ExtImageCaptureSource.h>
#include <PhosphorWayland/ExtImageCopyCapture.h>
#include <PhosphorWayland/ShmBuffer.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServiceWatcher>
#include <QImage>
#include <QMetaType>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

struct wl_callback;
struct wl_display;
struct wl_output;
struct wl_registry;

namespace PhosphorShellApp {

/// D-Bus `org.freedesktop.impl.portal.Screenshot` backend (version 3).
///
/// Implements `Screenshot` (v3 `AvailableTargets` and `target` for screen,
/// window, area, and active window) and `PickColor` over
/// `ext-image-copy-capture-v1`, `ext-image-capture-source-v1`, and
/// `ext-foreign-toplevel-list-v1`. Supports `org.freedesktop.impl.portal.Request`
/// cancellation (`Close`), lazy Wayland binding, multi-output compositing, and
/// inverse `wl_output.transform` correction.
class ScreenshotPortal final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registeredChanged)
    Q_PROPERTY(int activeRequestCount READ activeRequestCount NOTIFY activeRequestCountChanged)

public:
    static constexpr const char* kDefaultServiceName = "org.freedesktop.impl.portal.desktop.lambent";
    static constexpr const char* kDesktopObjectPath = "/org/freedesktop/portal/desktop";
    static constexpr const char* kScreenshotInterface = "org.freedesktop.impl.portal.Screenshot";
    static constexpr const char* kRequestInterface = "org.freedesktop.impl.portal.Request";
    static constexpr const char* kPropertiesInterface = "org.freedesktop.DBus.Properties";

    static constexpr quint32 kScreenshotVersion = 3u;
    static constexpr quint32 kTargetScreen = 1u;
    static constexpr quint32 kTargetWindow = 2u;
    static constexpr quint32 kTargetArea = 4u;
    static constexpr quint32 kTargetActiveWindow = 8u;
    static constexpr quint32 kAvailableTargets = kTargetScreen | kTargetWindow | kTargetArea | kTargetActiveWindow;

    static constexpr std::size_t kMaxPendingRequests = 16;
    static constexpr int kDefaultCaptureTimeoutMs = 5000;
    static constexpr int kMaxConstraintRetries = 4;
    static constexpr int kMaxCompositeDimension = 32768;
    static constexpr qint64 kMaxCompositePixels = 64LL * 1024LL * 1024LL;

    struct InteractiveRequest
    {
        QString handlePath;
        QString appId;
        QString parentWindow;
        bool modal = true;
        bool permissionStoreChecked = false;
        QImage image;
        QRect logicalBounds;
        quint32 target = 0u;
    };

    struct WindowCandidate
    {
        QString id;
        QString title;
        QString appId;
    };

    struct WindowPickRequest
    {
        QString handlePath;
        QString appId;
        QString parentWindow;
        bool modal = true;
        bool interactive = false;
        bool permissionStoreChecked = false;
        std::vector<WindowCandidate> candidates;
    };

    struct OutputImage
    {
        QImage image;
        QRect logicalRect;
        qreal scale = 1.0;
    };

    using InteractiveCancel = std::function<void()>;
    using InteractiveScreenshotFinish = std::function<void(quint32 responseCode, const QImage& finalImage)>;
    using InteractiveScreenshotHandler =
        std::function<InteractiveCancel(const InteractiveRequest& request, InteractiveScreenshotFinish finish)>;
    using WindowPickerFinish = std::function<void(quint32 responseCode, const QString& selectedWindowId)>;
    using WindowPickerHandler =
        std::function<InteractiveCancel(const WindowPickRequest& request, WindowPickerFinish finish)>;
    using ActiveWindowProvider = std::function<QString()>;
    using InteractiveColorFinish = std::function<void(quint32 responseCode, const PortalColor& color)>;
    using InteractiveColorHandler = std::function<InteractiveCancel(
        const QString& handlePath, const QString& appId, const QString& parentWindow, InteractiveColorFinish finish)>;
    using CursorPositionProvider = std::function<QPoint()>;

    explicit ScreenshotPortal(QObject* parent = nullptr);
    ScreenshotPortal(QDBusConnection connection, QString serviceName, QObject* parent = nullptr);
    ~ScreenshotPortal() override;

    static void registerDBusTypes();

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

    [[nodiscard]] int activeRequestCount() const noexcept
    {
        return static_cast<int>(m_requests.size());
    }

    /// Cancel and fail all in-flight requests (`response = 2`).
    void abortAll();

    /// Override the PNG save directory (used by tests for isolation). Empty restores XDG defaults.
    void setOutputDirectory(QString directory);
    [[nodiscard]] QString outputDirectory() const;

    /// Set the bounded per-request capture timeout in milliseconds (clamped to `[10, 60000]`).
    void setCaptureTimeoutMs(int timeoutMs);
    [[nodiscard]] int captureTimeoutMs() const noexcept
    {
        return m_captureTimeoutMs;
    }

    /// Use an explicit Wayland display instead of Qt's display (for in-process mock compositor tests).
    void setWaylandDisplay(struct wl_display* display);

    /// Lazily bind Wayland capture managers (no-op when already bound or off Wayland without an explicit display).
    void ensureWaylandInitialized();
    [[nodiscard]] bool isWaylandInitialized() const noexcept
    {
        return m_waylandInitialized;
    }
    [[nodiscard]] bool canCaptureOutputs() const;
    [[nodiscard]] bool canCaptureToplevels() const;

    void setInteractiveScreenshotHandler(InteractiveScreenshotHandler handler);
    void setWindowPickerHandler(WindowPickerHandler handler);
    void setActiveWindowProvider(ActiveWindowProvider provider);
    void setInteractiveColorHandler(InteractiveColorHandler handler);
    void setCursorPositionProvider(CursorPositionProvider provider);

    /// Apply the inverse of a compositor `wl_output.transform` so captured buffers are upright.
    [[nodiscard]] static QImage
    applyInverseTransform(const QImage& image, PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform transform);

    /// Composite one or more upright output captures into one desktop image using logical geometry.
    [[nodiscard]] static QImage compositeOutputs(const std::vector<OutputImage>& outputs,
                                                 QRect* outLogicalBounds = nullptr);

Q_SIGNALS:
    void registeredChanged();
    void activeRequestCountChanged();

private:
    class DesktopVirtualObject;
    class RequestVirtualObject;

    enum class RequestKind {
        Screenshot,
        PickColor,
    };

    struct BoundOutput
    {
        ScreenshotPortal* owner = nullptr;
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

    struct OutputCapture
    {
        QString outputName;
        QRect logicalRect;
        qreal scale = 1.0;
        PhosphorWayland::ExtImageCaptureSource source;
        std::unique_ptr<PhosphorWayland::ExtImageCopyCaptureSession> session;
        PhosphorWayland::ShmBuffer shmBuffer;
        std::unique_ptr<PhosphorWayland::ExtImageCopyCaptureFrame> frame;
        quint64 constraintsGeneration = 0;
        quint64 bufferConstraintsGeneration = 0;
        int constraintRetries = 0;
        bool completed = false;
        QImage capturedImage;
    };

    struct WaylandSyncState
    {
        QPointer<ScreenshotPortal> owner;
        quint64 requestId = 0;
        int remainingRounds = 0;
        struct wl_callback* callback = nullptr;

        ~WaylandSyncState();
    };

    struct PendingRequest
    {
        quint64 id = 0;
        RequestKind kind = RequestKind::Screenshot;
        QString handlePath;
        QString ownerService;
        QString appId;
        QString parentWindow;
        bool interactive = false;
        bool modal = true;
        bool permissionStoreChecked = false;
        std::optional<quint32> target;
        QPoint targetLogicalPos;
        QDBusMessage message;
        QPointer<RequestVirtualObject> requestObject;
        std::unique_ptr<QTimer> timeoutTimer;
        std::unique_ptr<WaylandSyncState> waylandSync;
        InteractiveCancel interactiveCancel;
        std::vector<std::unique_ptr<OutputCapture>> captures;
        bool finished = false;
    };

    bool handlePropertiesCall(const QDBusMessage& message);
    bool handleScreenshotCall(const QDBusMessage& message);
    bool handlePickColorCall(const QDBusMessage& message);
    void handleRequestClose(const QString& handlePath, const QDBusMessage& message);
    void handlePeerDisconnected(const QString& serviceName);

private Q_SLOTS:
    void handleCompositorLost();

private:
    [[nodiscard]] bool hasActiveHandle(const QString& handlePath) const;
    [[nodiscard]] PendingRequest* findRequestById(quint64 requestId) const;
    [[nodiscard]] std::unique_ptr<PendingRequest> takeRequestById(quint64 requestId);
    void watchPeer(const QString& serviceName);
    void unwatchPeerIfUnused(const QString& serviceName);

    void sendPortalReply(const QDBusMessage& message, quint32 responseCode, const QVariantMap& results = {}) const;
    void finishRequest(quint64 requestId, quint32 responseCode, const QVariantMap& results, bool sendReply = true,
                       bool synchronous = false, bool emitSignals = true);
    void cleanupRequestResources(PendingRequest& request, bool synchronous);
    void abortAllRequests(bool synchronous, bool emitSignals);
    void unregisterPortalInternal(bool emitSignals);

    [[nodiscard]] struct wl_display* activeWaylandDisplay() const;
    void beginInitialWaylandSync(int remainingRounds);
    void beginAsyncWaylandSyncForRequest(quint64 requestId, int remainingRounds);
    void continueRequestAfterWaylandReady(quint64 requestId);
    [[nodiscard]] std::vector<WindowCandidate> collectAvailableWindows() const;
    [[nodiscard]] QString resolveDefaultWindowId(bool activeOnly) const;

    bool beginOutputCaptures(PendingRequest& request, bool singleCursorOutput);
    bool beginToplevelCapture(PendingRequest& request, const QString& windowId);
    void wireOutputCapture(PendingRequest& request, std::size_t captureIndex);
    void onSessionConstraintsUpdated(quint64 requestId, std::size_t captureIndex);
    void startFrameCapture(quint64 requestId, std::size_t captureIndex);
    void onFrameReady(quint64 requestId, std::size_t captureIndex);
    void onFrameFailed(quint64 requestId, std::size_t captureIndex,
                       PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason reason);
    void onSessionStopped(quint64 requestId, std::size_t captureIndex);
    void onAllOutputsCaptured(quint64 requestId);

    [[nodiscard]] bool saveScreenshotPng(const QImage& image, QString* outPath) const;
    [[nodiscard]] QString resolveOutputDirectory() const;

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
    std::vector<std::unique_ptr<PendingRequest>> m_requests;
    quint64 m_nextRequestId = 1;

    QString m_outputDirectory;
    int m_captureTimeoutMs = kDefaultCaptureTimeoutMs;
    bool m_registered = false;
    bool m_ownsDesktopRegistration = false;

    bool m_useQtDisplay = true;
    struct wl_display* m_explicitDisplay = nullptr;
    bool m_waylandInitialized = false;
    bool m_waylandSynced = false;
    bool m_compositorLost = false;
    bool m_quitting = false;
    PhosphorWayland::CompositorLostCookie m_compositorLostCookie = 0;
    std::unique_ptr<WaylandSyncState> m_initSync;
    std::unique_ptr<PhosphorWayland::ExtImageCaptureSourceManager> m_sourceManager;
    std::unique_ptr<PhosphorWayland::ExtImageCopyCaptureManager> m_captureManager;
    std::unique_ptr<PhosphorWayland::ExtForeignToplevelList> m_toplevelList;
    struct wl_registry* m_outputRegistry = nullptr;
    std::vector<std::unique_ptr<BoundOutput>> m_boundOutputs;

    InteractiveScreenshotHandler m_interactiveScreenshotHandler;
    WindowPickerHandler m_windowPickerHandler;
    ActiveWindowProvider m_activeWindowProvider;
    InteractiveColorHandler m_interactiveColorHandler;
    CursorPositionProvider m_cursorPositionProvider;
};

} // namespace PhosphorShellApp
