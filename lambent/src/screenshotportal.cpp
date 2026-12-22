// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ScreenshotPortal.h"

#include <QColor>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QDBusError>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QPainter>
#include <QRandomGenerator>
#include <QScreen>
#include <QStandardPaths>
#include <QTransform>
#include <QUrl>
#if QT_CONFIG(wayland)
#include <QtGui/qguiapplication_platform.h>
#endif

#include <wayland-client-protocol.h>
#include <wayland-client.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

Q_LOGGING_CATEGORY(lcScreenshotPortal, "phosphorshell.screenshot")

namespace {

constexpr uint32_t kMaxOutputVersion = 4;
constexpr int kMaxFilenameAttempts = 16;

bool isValidScreenshotObjectPath(const QString& path)
{
    if (path.size() < 2 || !path.startsWith(QLatin1Char('/')) || path.endsWith(QLatin1Char('/'))) {
        return false;
    }
    if (path == QLatin1String(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath)) {
        return false;
    }
    bool prevSlash = false;
    for (const QChar ch : path) {
        if (ch == QLatin1Char('/')) {
            if (prevSlash) {
                return false;
            }
            prevSlash = true;
            continue;
        }
        prevSlash = false;
        const ushort code = ch.unicode();
        const bool isAsciiAlnum =
            (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') || (code >= '0' && code <= '9') || code == '_';
        if (!isAsciiAlnum) {
            return false;
        }
    }
    return true;
}

bool demarshalPortalOptions(const QVariant& raw, QVariantMap* out)
{
    if (!out) {
        return false;
    }
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        *out = raw.toMap();
        return true;
    }
    if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("a{sv}")) {
            return false;
        }
        *out = qdbus_cast<QVariantMap>(arg);
        return true;
    }
    return false;
}

bool isRunningOnWayland()
{
    const auto* guiApp = qobject_cast<const QGuiApplication*>(QCoreApplication::instance());
    if (!guiApp) {
        return false;
    }
    return guiApp->platformName().startsWith(QLatin1String("wayland"), Qt::CaseInsensitive);
}

bool isWithinImageBudget(const QSize& size) noexcept
{
    if (!size.isValid() || size.width() <= 0 || size.height() <= 0) {
        return false;
    }
    if (size.width() > PhosphorShellApp::ScreenshotPortal::kMaxCompositeDimension
        || size.height() > PhosphorShellApp::ScreenshotPortal::kMaxCompositeDimension) {
        return false;
    }
    const qint64 pixels = static_cast<qint64>(size.width()) * static_cast<qint64>(size.height());
    return pixels > 0 && pixels <= PhosphorShellApp::ScreenshotPortal::kMaxCompositePixels;
}

double clampChannel(double value) noexcept
{
    if (!std::isfinite(value)) {
        return 0.0;
    }
    return std::clamp(value, 0.0, 1.0);
}

PhosphorShellApp::PortalColor sanitizeColor(const PhosphorShellApp::PortalColor& color) noexcept
{
    return PhosphorShellApp::PortalColor{
        .red = clampChannel(color.red),
        .green = clampChannel(color.green),
        .blue = clampChannel(color.blue),
    };
}

bool ensurePrivateDirectory(const QString& path)
{
    const QByteArray encoded = QFile::encodeName(path);
    if (::mkdir(encoded.constData(), S_IRWXU) != 0 && errno != EEXIST) {
        return false;
    }
    const int dirFd = ::open(encoded.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dirFd < 0) {
        return false;
    }
    struct stat st{};
    const bool ok = (::fstat(dirFd, &st) == 0) && S_ISDIR(st.st_mode) && (st.st_uid == ::geteuid())
        && (::fchmod(dirFd, S_IRWXU) == 0);
    ::close(dirFd);
    return ok;
}

QString screenshotInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Screenshot\">"
        "  <method name=\"Screenshot\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"PickColor\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <property name=\"AvailableTargets\" type=\"u\" access=\"read\"/>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

QString screenshotRequestInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Request\">"
        "  <method name=\"Close\"/>"
        "</interface>");
}

constexpr struct wl_registry_listener makeRegistryListener(void (*onGlobal)(void*, struct wl_registry*, uint32_t,
                                                                            const char*, uint32_t),
                                                           void (*onGlobalRemove)(void*, struct wl_registry*, uint32_t))
{
    struct wl_registry_listener listener{};
    listener.global = onGlobal;
    listener.global_remove = onGlobalRemove;
    return listener;
}

constexpr struct wl_output_listener
makeOutputListener(void (*onGeometry)(void*, struct wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t,
                                      const char*, const char*, int32_t),
                   void (*onMode)(void*, struct wl_output*, uint32_t, int32_t, int32_t, int32_t),
                   void (*onDone)(void*, struct wl_output*), void (*onScale)(void*, struct wl_output*, int32_t),
                   void (*onName)(void*, struct wl_output*, const char*),
                   void (*onDescription)(void*, struct wl_output*, const char*))
{
    struct wl_output_listener listener{};
    listener.geometry = onGeometry;
    listener.mode = onMode;
    listener.done = onDone;
    listener.scale = onScale;
    listener.name = onName;
    listener.description = onDescription;
    return listener;
}

} // namespace

namespace PhosphorShellApp {

class ScreenshotPortal::DesktopVirtualObject final : public QDBusVirtualObject
{
public:
    explicit DesktopVirtualObject(ScreenshotPortal* owner)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return screenshotInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        return m_owner && m_owner->handleDesktopMessage(message);
    }

private:
    QPointer<ScreenshotPortal> m_owner;
};

class ScreenshotPortal::RequestVirtualObject final : public QDBusVirtualObject
{
public:
    RequestVirtualObject(ScreenshotPortal* owner, QString handlePath)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_handlePath(std::move(handlePath))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return screenshotRequestInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        if (message.interface() == QLatin1String(kRequestInterface) && message.member() == QLatin1String("Close")) {
            if (!m_owner) {
                return false;
            }
            const QString handlePath = m_handlePath;
            m_owner->handleRequestClose(handlePath, message);
            return true;
        }
        return false;
    }

private:
    QPointer<ScreenshotPortal> m_owner;
    QString m_handlePath;
};

ScreenshotPortal::WaylandSyncState::~WaylandSyncState()
{
    if (callback) {
        wl_proxy_set_user_data(reinterpret_cast<struct wl_proxy*>(callback), nullptr);
        wl_callback_destroy(callback);
        callback = nullptr;
    }
}

QRect ScreenshotPortal::BoundOutput::logicalRect() const noexcept
{
    if (modeWidth <= 0 || modeHeight <= 0) {
        return QRect(x, y, 0, 0);
    }
    const bool swapped =
        (transform == WL_OUTPUT_TRANSFORM_90 || transform == WL_OUTPUT_TRANSFORM_270
         || transform == WL_OUTPUT_TRANSFORM_FLIPPED_90 || transform == WL_OUTPUT_TRANSFORM_FLIPPED_270);
    const qint64 physW = swapped ? static_cast<qint64>(modeHeight) : static_cast<qint64>(modeWidth);
    const qint64 physH = swapped ? static_cast<qint64>(modeWidth) : static_cast<qint64>(modeHeight);
    const qint64 effScale = std::max<qint64>(scale, 1);
    const qint64 logicalW = std::clamp<qint64>((physW + effScale - 1) / effScale, 1, std::numeric_limits<int>::max());
    const qint64 logicalH = std::clamp<qint64>((physH + effScale - 1) / effScale, 1, std::numeric_limits<int>::max());
    return QRect(x, y, static_cast<int>(logicalW), static_cast<int>(logicalH));
}

void ScreenshotPortal::registerDBusTypes()
{
    static std::once_flag once;
    std::call_once(once, []() {
        qDBusRegisterMetaType<PortalColor>();
    });
}

ScreenshotPortal::ScreenshotPortal(QObject* parent)
    : ScreenshotPortal(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), parent)
{
}

ScreenshotPortal::ScreenshotPortal(QDBusConnection connection, QString serviceName, QObject* parent)
    : QObject(parent)
    , m_connection(std::move(connection))
    , m_serviceName(std::move(serviceName))
{
    registerDBusTypes();

    m_serviceWatcher.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    if (m_connection.isConnected()) {
        m_serviceWatcher.setConnection(m_connection);
    }
    QObject::connect(&m_serviceWatcher, &QDBusServiceWatcher::serviceUnregistered, this,
                     &ScreenshotPortal::handlePeerDisconnected);

    if (QCoreApplication* app = QCoreApplication::instance()) {
        QObject::connect(app, &QCoreApplication::aboutToQuit, this, [this]() {
            m_quitting = true;
            abortAllRequests(true, false);
            teardownWayland();
        });
    }
}

ScreenshotPortal::~ScreenshotPortal()
{
    m_quitting = true;
    abortAllRequests(true, false);
    teardownWayland();
    unregisterPortalInternal(false);
}

QString ScreenshotPortal::desktopIntrospectionXml()
{
    return screenshotInterfaceXml();
}

QVariantMap ScreenshotPortal::desktopProperties()
{
    return QVariantMap{
        {QStringLiteral("AvailableTargets"), kAvailableTargets},
        {QStringLiteral("version"), kScreenshotVersion},
    };
}

bool ScreenshotPortal::registerPortal()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcScreenshotPortal) << "D-Bus connection is not open. Screenshot portal stays inert.";
        return false;
    }
    m_serviceWatcher.setConnection(m_connection);
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcScreenshotPortal) << "Could not register D-Bus service" << m_serviceName
                                      << m_connection.lastError().message();
        return false;
    }
    m_desktopObject = std::make_unique<DesktopVirtualObject>(this);
    if (!m_connection.registerVirtualObject(QString::fromLatin1(kDesktopObjectPath), m_desktopObject.get(),
                                            QDBusConnection::SingleNode)) {
        qCWarning(lcScreenshotPortal) << "Could not register D-Bus object" << kDesktopObjectPath
                                      << m_connection.lastError().message();
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        return false;
    }
    m_ownsDesktopRegistration = true;
    m_registered = true;
    Q_EMIT registeredChanged();
    return true;
}

void ScreenshotPortal::unregisterPortal()
{
    const QPointer<ScreenshotPortal> guard(this);
    abortAllRequests(false, true);
    if (guard) {
        unregisterPortalInternal(true);
    }
}

void ScreenshotPortal::setExternallyRegistered(bool registered)
{
    if (m_ownsDesktopRegistration || m_registered == registered) {
        return;
    }
    const QPointer<ScreenshotPortal> guard(this);
    m_registered = registered;
    if (registered) {
        if (m_connection.isConnected()) {
            m_serviceWatcher.setConnection(m_connection);
        }
    } else {
        abortAllRequests(false, true);
    }
    if (guard) {
        Q_EMIT registeredChanged();
    }
}

void ScreenshotPortal::unregisterPortalInternal(bool emitSignals)
{
    if (!m_registered) {
        return;
    }
    if (m_ownsDesktopRegistration) {
        m_connection.unregisterObject(QString::fromLatin1(kDesktopObjectPath));
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        m_ownsDesktopRegistration = false;
    }
    m_registered = false;
    if (emitSignals) {
        Q_EMIT registeredChanged();
    }
}

void ScreenshotPortal::abortAll()
{
    abortAllRequests(false, true);
}

void ScreenshotPortal::setOutputDirectory(QString directory)
{
    m_outputDirectory = std::move(directory);
}

QString ScreenshotPortal::outputDirectory() const
{
    return m_outputDirectory;
}

void ScreenshotPortal::setCaptureTimeoutMs(int timeoutMs)
{
    m_captureTimeoutMs = std::clamp(timeoutMs, 10, 60000);
}

void ScreenshotPortal::setWaylandDisplay(struct wl_display* display)
{
    if ((m_useQtDisplay && display == nullptr) || (!m_useQtDisplay && m_explicitDisplay == display)) {
        return;
    }
    const QPointer<ScreenshotPortal> guard(this);
    abortAllRequests(false, true);
    if (!guard) {
        return;
    }
    teardownWayland();
    m_explicitDisplay = display;
    m_useQtDisplay = (display == nullptr);
    if (display != nullptr) {
        m_compositorLost = false;
    }
}

void ScreenshotPortal::ensureWaylandInitialized()
{
    if (m_waylandInitialized || m_quitting || QCoreApplication::closingDown()) {
        return;
    }
    if (m_useQtDisplay) {
        if (m_compositorLost || !isRunningOnWayland()) {
            return;
        }
        m_waylandInitialized = true;
        m_waylandSynced = false;
        m_sourceManager = std::make_unique<PhosphorWayland::ExtImageCaptureSourceManager>(this);
        m_captureManager = std::make_unique<PhosphorWayland::ExtImageCopyCaptureManager>(this);
        m_toplevelList = std::make_unique<PhosphorWayland::ExtForeignToplevelList>(this);
        const QPointer<ScreenshotPortal> guard(this);
        const PhosphorWayland::CompositorLostCookie cookie = PhosphorWayland::addCompositorLostCallback([this]() {
            handleCompositorLost();
        });
        if (guard && !m_compositorLost && m_waylandInitialized) {
            m_compositorLostCookie = cookie;
            beginInitialWaylandSync(/*remainingRounds=*/2);
        } else if (cookie != 0) {
            PhosphorWayland::removeCompositorLostCallback(cookie);
        }
        return;
    }

    if (!m_explicitDisplay) {
        return;
    }
    m_waylandInitialized = true;
    m_waylandSynced = false;
    m_sourceManager = std::make_unique<PhosphorWayland::ExtImageCaptureSourceManager>(m_explicitDisplay, this);
    m_captureManager = std::make_unique<PhosphorWayland::ExtImageCopyCaptureManager>(m_explicitDisplay, this);
    m_toplevelList = std::make_unique<PhosphorWayland::ExtForeignToplevelList>(m_explicitDisplay, this);
    setupOutputRegistry();
    beginInitialWaylandSync(/*remainingRounds=*/2);
}

bool ScreenshotPortal::canCaptureOutputs() const
{
    return m_waylandInitialized && m_sourceManager && m_sourceManager->isOutputSourceSupported() && m_captureManager
        && m_captureManager->isAvailable() && m_captureManager->hasShm();
}

bool ScreenshotPortal::canCaptureToplevels() const
{
    return m_waylandInitialized && m_sourceManager && m_sourceManager->isToplevelSourceSupported() && m_captureManager
        && m_captureManager->isAvailable() && m_captureManager->hasShm() && m_toplevelList
        && m_toplevelList->isAvailable();
}

void ScreenshotPortal::setInteractiveScreenshotHandler(InteractiveScreenshotHandler handler)
{
    m_interactiveScreenshotHandler = std::move(handler);
}

void ScreenshotPortal::setWindowPickerHandler(WindowPickerHandler handler)
{
    m_windowPickerHandler = std::move(handler);
}

void ScreenshotPortal::setActiveWindowProvider(ActiveWindowProvider provider)
{
    m_activeWindowProvider = std::move(provider);
}

void ScreenshotPortal::setInteractiveColorHandler(InteractiveColorHandler handler)
{
    m_interactiveColorHandler = std::move(handler);
}

void ScreenshotPortal::setCursorPositionProvider(CursorPositionProvider provider)
{
    m_cursorPositionProvider = std::move(provider);
}

QImage ScreenshotPortal::applyInverseTransform(const QImage& image,
                                               PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform transform)
{
    using Transform = PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform;
    if (image.isNull() || transform == Transform::Normal) {
        return image;
    }
    switch (transform) {
    case Transform::Normal:
        return image;
    case Transform::Rotated90:
        return image.transformed(QTransform().rotate(90));
    case Transform::Rotated180:
        return image.transformed(QTransform().rotate(180));
    case Transform::Rotated270:
        return image.transformed(QTransform().rotate(270));
    case Transform::Flipped:
        return image.flipped(Qt::Horizontal);
    case Transform::Flipped90:
        return image.transformed(QTransform().rotate(90)).flipped(Qt::Horizontal);
    case Transform::Flipped180:
        return image.flipped(Qt::Vertical);
    case Transform::Flipped270:
        return image.transformed(QTransform().rotate(270)).flipped(Qt::Horizontal);
    }
    return image;
}

QImage ScreenshotPortal::compositeOutputs(const std::vector<OutputImage>& outputs, QRect* outLogicalBounds)
{
    if (outputs.empty()) {
        return {};
    }

    auto resolveLogicalRect = [](const OutputImage& entry) -> QRect {
        if (!entry.logicalRect.isEmpty()) {
            return entry.logicalRect;
        }
        const qreal safeScale = (std::isfinite(entry.scale) && entry.scale > 0.0) ? entry.scale : 1.0;
        const int logicalW = std::max(1, qRound(static_cast<qreal>(entry.image.width()) / safeScale));
        const int logicalH = std::max(1, qRound(static_cast<qreal>(entry.image.height()) / safeScale));
        return QRect(entry.logicalRect.topLeft(), QSize(logicalW, logicalH));
    };

    if (outputs.size() == 1) {
        const OutputImage& single = outputs.front();
        if (single.image.isNull() || !isWithinImageBudget(single.image.size())) {
            return {};
        }
        if (outLogicalBounds) {
            *outLogicalBounds = resolveLogicalRect(single);
        }
        return single.image;
    }

    qint64 minX = std::numeric_limits<qint64>::max();
    qint64 minY = std::numeric_limits<qint64>::max();
    qint64 maxX = std::numeric_limits<qint64>::min();
    qint64 maxY = std::numeric_limits<qint64>::min();
    double maxScale = 1.0;

    std::vector<QRect> resolvedRects;
    resolvedRects.reserve(outputs.size());
    for (const OutputImage& entry : outputs) {
        if (entry.image.isNull() || entry.image.width() <= 0 || entry.image.height() <= 0) {
            return {};
        }
        const QRect rect = resolveLogicalRect(entry);
        resolvedRects.push_back(rect);

        const qint64 left = rect.x();
        const qint64 top = rect.y();
        const qint64 right = left + rect.width();
        const qint64 bottom = top + rect.height();
        minX = std::min(minX, left);
        minY = std::min(minY, top);
        maxX = std::max(maxX, right);
        maxY = std::max(maxY, bottom);

        const double scaleX = static_cast<double>(entry.image.width()) / static_cast<double>(std::max(1, rect.width()));
        const double scaleY =
            static_cast<double>(entry.image.height()) / static_cast<double>(std::max(1, rect.height()));
        const double effectiveScale = std::max(scaleX, scaleY);
        if (std::isfinite(effectiveScale) && effectiveScale > maxScale) {
            maxScale = effectiveScale;
        }
    }

    const qint64 logicalW = maxX - minX;
    const qint64 logicalH = maxY - minY;
    if (logicalW <= 0 || logicalH <= 0) {
        return {};
    }

    double canvasScale = std::clamp(maxScale, 1.0, 4.0);
    double rawW = static_cast<double>(logicalW) * canvasScale;
    double rawH = static_cast<double>(logicalH) * canvasScale;
    bool scaledDown = false;
    if (rawW > kMaxCompositeDimension || rawH > kMaxCompositeDimension) {
        const double dimFit = std::min(static_cast<double>(kMaxCompositeDimension) / rawW,
                                       static_cast<double>(kMaxCompositeDimension) / rawH);
        canvasScale *= dimFit;
        rawW = static_cast<double>(logicalW) * canvasScale;
        rawH = static_cast<double>(logicalH) * canvasScale;
        scaledDown = true;
    }
    if (rawW * rawH > static_cast<double>(kMaxCompositePixels)) {
        const double areaFit = std::sqrt(static_cast<double>(kMaxCompositePixels) / (rawW * rawH));
        canvasScale *= areaFit;
        rawW = static_cast<double>(logicalW) * canvasScale;
        rawH = static_cast<double>(logicalH) * canvasScale;
        scaledDown = true;
    }

    int canvasW =
        std::clamp(static_cast<int>(scaledDown ? std::floor(rawW) : std::llround(rawW)), 1, kMaxCompositeDimension);
    int canvasH =
        std::clamp(static_cast<int>(scaledDown ? std::floor(rawH) : std::llround(rawH)), 1, kMaxCompositeDimension);
    if (static_cast<qint64>(canvasW) * static_cast<qint64>(canvasH) > kMaxCompositePixels) {
        canvasW = std::clamp(static_cast<int>(std::floor(rawW)), 1, kMaxCompositeDimension);
        canvasH = std::clamp(static_cast<int>(std::floor(rawH)), 1, kMaxCompositeDimension);
    }
    if (!isWithinImageBudget(QSize(canvasW, canvasH))) {
        return {};
    }

    QImage canvas(canvasW, canvasH, QImage::Format_ARGB32_Premultiplied);
    if (canvas.isNull()) {
        return {};
    }
    if (outLogicalBounds) {
        const int bx = static_cast<int>(
            std::clamp<qint64>(minX, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        const int by = static_cast<int>(
            std::clamp<qint64>(minY, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        const int bw = static_cast<int>(std::clamp<qint64>(logicalW, 1, std::numeric_limits<int>::max()));
        const int bh = static_cast<int>(std::clamp<qint64>(logicalH, 1, std::numeric_limits<int>::max()));
        *outLogicalBounds = QRect(bx, by, bw, bh);
    }
    canvas.fill(Qt::transparent);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        const QRect& rect = resolvedRects[i];
        const QRectF target(static_cast<double>(static_cast<qint64>(rect.x()) - minX) * canvasScale,
                            static_cast<double>(static_cast<qint64>(rect.y()) - minY) * canvasScale,
                            static_cast<double>(rect.width()) * canvasScale,
                            static_cast<double>(rect.height()) * canvasScale);
        painter.drawImage(target, outputs[i].image);
    }
    painter.end();
    return canvas;
}

bool ScreenshotPortal::handleDesktopMessage(const QDBusMessage& message)
{
    const QString iface = message.interface();
    if (iface == QLatin1String(kPropertiesInterface)) {
        return handlePropertiesCall(message);
    }
    if (iface != QLatin1String(kScreenshotInterface) && !iface.isEmpty()) {
        return false;
    }

    const QString member = message.member();
    if (member == QLatin1String("Screenshot")) {
        return handleScreenshotCall(message);
    }
    if (member == QLatin1String("PickColor")) {
        return handlePickColorCall(message);
    }
    return false;
}

bool ScreenshotPortal::handlePropertiesCall(const QDBusMessage& message)
{
    const QString member = message.member();
    const QVariantList args = message.arguments();
    const QVariantMap props = desktopProperties();

    if (member == QLatin1String("Get")) {
        if (args.size() != 2 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Get arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        const QString propName = args.at(1).toString();
        if (targetIface == QLatin1String(kScreenshotInterface)) {
            if (!props.contains(propName)) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown Screenshot property")));
                return true;
            }
            QDBusMessage reply = message.createReply();
            reply << QVariant::fromValue(QDBusVariant(props.value(propName)));
            m_connection.send(reply);
            return true;
        }
        if (targetIface.isEmpty()) {
            if (props.contains(propName)) {
                QDBusMessage reply = message.createReply();
                reply << QVariant::fromValue(QDBusVariant(props.value(propName)));
                m_connection.send(reply);
                return true;
            }
            if (m_ownsDesktopRegistration) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                return true;
            }
            return false;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    if (member == QLatin1String("GetAll")) {
        if (args.size() != 1 || args.at(0).metaType().id() != QMetaType::QString) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("Invalid Properties.GetAll arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        if (targetIface == QLatin1String(kScreenshotInterface)
            || (targetIface.isEmpty() && m_ownsDesktopRegistration)) {
            QDBusMessage reply = message.createReply();
            reply << props;
            m_connection.send(reply);
            return true;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    if (member == QLatin1String("Set")) {
        if (args.size() != 3 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Set arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        const QString propName = args.at(1).toString();
        if (targetIface == QLatin1String(kScreenshotInterface)) {
            if (!props.contains(propName)) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown Screenshot property")));
                return true;
            }
            m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                       QStringLiteral("Screenshot properties are read-only")));
            return true;
        }
        if (targetIface.isEmpty()) {
            if (props.contains(propName)) {
                m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                           QStringLiteral("Screenshot properties are read-only")));
                return true;
            }
            if (m_ownsDesktopRegistration) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                return true;
            }
            return false;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    return false;
}

bool ScreenshotPortal::handleScreenshotCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 4 || args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != QMetaType::QString || args.at(2).metaType().id() != QMetaType::QString) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid arguments for Screenshot")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    if (!isValidScreenshotObjectPath(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid request handle path")));
        return true;
    }

    QVariantMap options;
    if (!demarshalPortalOptions(args.at(3), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    std::optional<quint32> requestedTarget;
    if (options.contains(QStringLiteral("target"))) {
        const QVariant raw = options.value(QStringLiteral("target"));
        if (raw.metaType().id() != QMetaType::UInt) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Option 'target' must be uint32")));
            return true;
        }
        const quint32 value = raw.toUInt();
        const bool isSingleTarget = value != 0u && (value & (value - 1u)) == 0u;
        if (!isSingleTarget || (value & kAvailableTargets) == 0u) {
            m_connection.send(message.createErrorReply(
                QDBusError::InvalidArgs, QStringLiteral("Option 'target' must be a single available target")));
            return true;
        }
        requestedTarget = value;
    }

    if (m_quitting || QCoreApplication::closingDown() || hasActiveHandle(handlePath)
        || m_requests.size() >= kMaxPendingRequests) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto request = std::make_unique<PendingRequest>();
    request->id = m_nextRequestId++;
    request->kind = RequestKind::Screenshot;
    request->handlePath = handlePath;
    request->ownerService = message.service();
    request->appId = args.at(1).toString();
    request->parentWindow = args.at(2).toString();
    request->target = requestedTarget;
    if (const QVariant v = options.value(QStringLiteral("interactive")); v.metaType().id() == QMetaType::Bool) {
        request->interactive = v.toBool();
    }
    if (const QVariant v = options.value(QStringLiteral("modal")); v.metaType().id() == QMetaType::Bool) {
        request->modal = v.toBool();
    }
    if (const QVariant v = options.value(QStringLiteral("permission_store_checked"));
        v.metaType().id() == QMetaType::Bool) {
        request->permissionStoreChecked = v.toBool();
    }
    request->message = message;
    request->message.setDelayedReply(true);
    reqObj->setParent(this);
    request->requestObject = reqObj.release();

    const quint64 requestId = request->id;
    const QString ownerService = request->ownerService;
    request->timeoutTimer = std::make_unique<QTimer>(this);
    request->timeoutTimer->setSingleShot(true);
    QObject::connect(request->timeoutTimer.get(), &QTimer::timeout, this, [this, requestId]() {
        finishRequest(requestId, 2u, {});
    });

    const QPointer<ScreenshotPortal> guard(this);
    m_requests.push_back(std::move(request));
    watchPeer(ownerService);
    Q_EMIT activeRequestCountChanged();
    if (!guard) {
        return true;
    }

    ensureWaylandInitialized();
    if (!guard) {
        return true;
    }

    PendingRequest* live = findRequestById(requestId);
    if (!live || live->finished) {
        return true;
    }
    if (m_waylandInitialized && !m_waylandSynced && activeWaylandDisplay() != nullptr) {
        beginAsyncWaylandSyncForRequest(requestId, /*remainingRounds=*/2);
        return true;
    }
    continueRequestAfterWaylandReady(requestId);
    return true;
}

bool ScreenshotPortal::handlePickColorCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 4 || args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != QMetaType::QString || args.at(2).metaType().id() != QMetaType::QString) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid arguments for PickColor")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    if (!isValidScreenshotObjectPath(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid request handle path")));
        return true;
    }

    QVariantMap options;
    if (!demarshalPortalOptions(args.at(3), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    if (m_quitting || QCoreApplication::closingDown() || hasActiveHandle(handlePath)
        || m_requests.size() >= kMaxPendingRequests) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto request = std::make_unique<PendingRequest>();
    request->id = m_nextRequestId++;
    request->kind = RequestKind::PickColor;
    request->handlePath = handlePath;
    request->ownerService = message.service();
    request->appId = args.at(1).toString();
    request->parentWindow = args.at(2).toString();
    request->targetLogicalPos = m_cursorPositionProvider ? m_cursorPositionProvider() : QCursor::pos();
    request->message = message;
    request->message.setDelayedReply(true);
    reqObj->setParent(this);
    request->requestObject = reqObj.release();

    const quint64 requestId = request->id;
    const QString ownerService = request->ownerService;
    request->timeoutTimer = std::make_unique<QTimer>(this);
    request->timeoutTimer->setSingleShot(true);
    QObject::connect(request->timeoutTimer.get(), &QTimer::timeout, this, [this, requestId]() {
        finishRequest(requestId, 2u, {});
    });

    const QPointer<ScreenshotPortal> guard(this);
    m_requests.push_back(std::move(request));
    watchPeer(ownerService);
    Q_EMIT activeRequestCountChanged();
    if (!guard) {
        return true;
    }

    PendingRequest* live = findRequestById(requestId);
    if (!live || live->finished) {
        return true;
    }

    if (m_interactiveColorHandler) {
        const QString appId = live->appId;
        const QString parentWindow = live->parentWindow;
        auto cancelFn = m_interactiveColorHandler(
            handlePath, appId, parentWindow, [guard, requestId](quint32 responseCode, const PortalColor& color) {
                if (!guard) {
                    return;
                }
                PendingRequest* active = guard->findRequestById(requestId);
                if (!active || active->finished) {
                    return;
                }
                active->interactiveCancel = {};
                if (responseCode == 0u) {
                    const QVariantMap results{{QStringLiteral("color"), QVariant::fromValue(sanitizeColor(color))}};
                    guard->finishRequest(requestId, 0u, results);
                } else {
                    const quint32 normalized = (responseCode == 1u) ? 1u : 2u;
                    guard->finishRequest(requestId, normalized, {});
                }
            });
        if (guard) {
            if (PendingRequest* stillLive = guard->findRequestById(requestId); stillLive && !stillLive->finished) {
                stillLive->interactiveCancel = std::move(cancelFn);
            }
        }
        return true;
    }

    ensureWaylandInitialized();
    if (!guard) {
        return true;
    }

    live = findRequestById(requestId);
    if (!live || live->finished) {
        return true;
    }
    if (m_waylandInitialized && !m_waylandSynced && activeWaylandDisplay() != nullptr) {
        beginAsyncWaylandSyncForRequest(requestId, /*remainingRounds=*/2);
        return true;
    }
    continueRequestAfterWaylandReady(requestId);
    return true;
}

void ScreenshotPortal::handleRequestClose(const QString& handlePath, const QDBusMessage& message)
{
    for (const std::unique_ptr<PendingRequest>& entry : m_requests) {
        if (!entry || entry->handlePath != handlePath) {
            continue;
        }
        if (message.service() != entry->ownerService) {
            m_connection.send(
                message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this request")));
            return;
        }
        m_connection.send(message.createReply());
        finishRequest(entry->id, 1u, {});
        return;
    }
    m_connection.send(message.createReply());
}

void ScreenshotPortal::handlePeerDisconnected(const QString& serviceName)
{
    if (serviceName.isEmpty()) {
        return;
    }
    const QPointer<ScreenshotPortal> guard(this);
    std::vector<quint64> matchingIds;
    for (const std::unique_ptr<PendingRequest>& entry : m_requests) {
        if (entry && entry->ownerService == serviceName) {
            matchingIds.push_back(entry->id);
        }
    }
    for (const quint64 id : matchingIds) {
        if (!guard) {
            return;
        }
        finishRequest(id, 2u, {}, /*sendReply=*/false, /*synchronous=*/false, /*emitSignals=*/true);
    }
    if (guard) {
        unwatchPeerIfUnused(serviceName);
    }
}

void ScreenshotPortal::handleCompositorLost()
{
    m_compositorLost = true;
    const QPointer<ScreenshotPortal> guard(this);
    const bool hadRequests = !m_requests.empty();
    abortAllRequests(false, false);
    if (!guard) {
        return;
    }
    teardownWayland();
    if (guard && hadRequests) {
        Q_EMIT activeRequestCountChanged();
    }
}

bool ScreenshotPortal::hasActiveHandle(const QString& handlePath) const
{
    for (const std::unique_ptr<PendingRequest>& entry : m_requests) {
        if (entry && entry->handlePath == handlePath) {
            return true;
        }
    }
    return false;
}

ScreenshotPortal::PendingRequest* ScreenshotPortal::findRequestById(quint64 requestId) const
{
    for (const std::unique_ptr<PendingRequest>& entry : m_requests) {
        if (entry && entry->id == requestId) {
            return entry.get();
        }
    }
    return nullptr;
}

std::unique_ptr<ScreenshotPortal::PendingRequest> ScreenshotPortal::takeRequestById(quint64 requestId)
{
    for (auto it = m_requests.begin(); it != m_requests.end(); ++it) {
        if (*it && (*it)->id == requestId) {
            auto taken = std::move(*it);
            m_requests.erase(it);
            return taken;
        }
    }
    return nullptr;
}

void ScreenshotPortal::watchPeer(const QString& serviceName)
{
    if (serviceName.isEmpty() || m_watchedPeers.contains(serviceName) || !m_connection.isConnected()) {
        return;
    }
    m_serviceWatcher.setConnection(m_connection);
    m_serviceWatcher.addWatchedService(serviceName);
    m_watchedPeers.insert(serviceName);

    // Close the TOCTOU window if the peer disconnected before the bus
    // registered our NameOwnerChanged match rule.
    QDBusMessage check =
        QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                       QStringLiteral("org.freedesktop.DBus"), QStringLiteral("NameHasOwner"));
    check << serviceName;
    auto* watcher = new QDBusPendingCallWatcher(m_connection.asyncCall(check), this);
    const QPointer<ScreenshotPortal> guard(this);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this,
                     [guard, serviceName](QDBusPendingCallWatcher* done) {
                         done->deleteLater();
                         if (!guard) {
                             return;
                         }
                         const QDBusPendingReply<bool> reply = *done;
                         if (!reply.isError() && !reply.value()) {
                             guard->handlePeerDisconnected(serviceName);
                         }
                     });
}

void ScreenshotPortal::unwatchPeerIfUnused(const QString& serviceName)
{
    if (serviceName.isEmpty() || !m_watchedPeers.contains(serviceName)) {
        return;
    }
    for (const std::unique_ptr<PendingRequest>& entry : m_requests) {
        if (entry && entry->ownerService == serviceName) {
            return;
        }
    }
    m_watchedPeers.remove(serviceName);
    m_serviceWatcher.removeWatchedService(serviceName);
}

void ScreenshotPortal::sendPortalReply(const QDBusMessage& message, quint32 responseCode,
                                       const QVariantMap& results) const
{
    QDBusMessage reply = message.createReply();
    reply << responseCode << results;
    m_connection.send(reply);
}

void ScreenshotPortal::cleanupRequestResources(PendingRequest& request, bool synchronous)
{
    request.waylandSync.reset();
    if (request.timeoutTimer) {
        request.timeoutTimer->stop();
        request.timeoutTimer.reset();
    }

    for (std::unique_ptr<OutputCapture>& cap : request.captures) {
        if (!cap) {
            continue;
        }
        if (cap->frame) {
            QObject::disconnect(cap->frame.get(), nullptr, this, nullptr);
            cap->frame.reset();
        }
        if (cap->session) {
            QObject::disconnect(cap->session.get(), nullptr, this, nullptr);
            cap->session.reset();
        }
        cap->shmBuffer.reset();
        cap->source.reset();
    }
    request.captures.clear();

    if (request.requestObject && !request.handlePath.isEmpty()) {
        m_connection.unregisterObject(request.handlePath);
        RequestVirtualObject* obj = request.requestObject.data();
        request.requestObject = nullptr;
        if (!synchronous && obj) {
            obj->deleteLater();
        }
    }
}

void ScreenshotPortal::finishRequest(quint64 requestId, quint32 responseCode, const QVariantMap& results,
                                     bool sendReply, bool synchronous, bool emitSignals)
{
    std::unique_ptr<PendingRequest> taken = takeRequestById(requestId);
    if (!taken || taken->finished) {
        return;
    }
    taken->finished = true;

    const QPointer<ScreenshotPortal> guard(this);
    QDBusConnection conn = m_connection;
    const QDBusMessage msg = taken->message;
    InteractiveCancel cancelFn = std::exchange(taken->interactiveCancel, {});
    const QString ownerService = taken->ownerService;

    cleanupRequestResources(*taken, synchronous);
    if (cancelFn) {
        cancelFn();
    }
    if (sendReply) {
        QDBusMessage reply = msg.createReply();
        reply << responseCode << results;
        conn.send(reply);
    }

    if (!guard) {
        return;
    }
    unwatchPeerIfUnused(ownerService);
    if (emitSignals) {
        Q_EMIT activeRequestCountChanged();
    }
}

void ScreenshotPortal::abortAllRequests(bool synchronous, bool emitSignals)
{
    if (m_requests.empty()) {
        return;
    }
    auto pending = std::move(m_requests);
    m_requests.clear();

    const QPointer<ScreenshotPortal> guard(this);
    QDBusConnection conn = m_connection;

    std::vector<std::unique_ptr<PendingRequest>> toNotify;
    toNotify.reserve(pending.size());
    for (std::unique_ptr<PendingRequest>& entry : pending) {
        if (!entry || entry->finished) {
            continue;
        }
        entry->finished = true;
        cleanupRequestResources(*entry, synchronous);
        toNotify.push_back(std::move(entry));
    }

    for (std::unique_ptr<PendingRequest>& entry : toNotify) {
        InteractiveCancel cancelFn = std::exchange(entry->interactiveCancel, {});
        if (cancelFn) {
            cancelFn();
        }
        QDBusMessage reply = entry->message.createReply();
        reply << 2u << QVariantMap{};
        conn.send(reply);
        if (guard) {
            guard->unwatchPeerIfUnused(entry->ownerService);
        }
    }

    if (guard && emitSignals) {
        Q_EMIT guard->activeRequestCountChanged();
    }
}

struct wl_display* ScreenshotPortal::activeWaylandDisplay() const
{
    if (!m_useQtDisplay) {
        return m_explicitDisplay;
    }
#if QT_CONFIG(wayland)
    if (auto* guiApp = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        if (auto* native = guiApp->nativeInterface<QNativeInterface::QWaylandApplication>()) {
            return native->display();
        }
    }
#endif
    return nullptr;
}

void ScreenshotPortal::beginInitialWaylandSync(int remainingRounds)
{
    m_initSync.reset();
    struct wl_display* display = activeWaylandDisplay();
    if (!display || wl_display_get_error(display) != 0 || remainingRounds <= 0) {
        m_waylandSynced = true;
        return;
    }
    struct wl_callback* cb = wl_display_sync(display);
    if (!cb) {
        m_waylandSynced = true;
        return;
    }

    auto syncState = std::make_unique<WaylandSyncState>();
    syncState->owner = this;
    syncState->remainingRounds = remainingRounds;
    syncState->callback = cb;

    static constexpr struct wl_callback_listener kInitSyncListener = {
        .done =
            [](void* data, struct wl_callback* callback, uint32_t) {
                auto* state = static_cast<WaylandSyncState*>(data);
                if (!state) {
                    wl_callback_destroy(callback);
                    return;
                }
                state->callback = nullptr;
                wl_callback_destroy(callback);

                const QPointer<ScreenshotPortal> owner = state->owner;
                const int nextRounds = state->remainingRounds - 1;
                if (!owner) {
                    return;
                }
                owner->m_initSync.reset();
                if (nextRounds > 0) {
                    owner->beginInitialWaylandSync(nextRounds);
                } else {
                    owner->m_waylandSynced = true;
                }
            },
    };
    wl_callback_add_listener(cb, &kInitSyncListener, syncState.get());
    m_initSync = std::move(syncState);
    wl_display_flush(display);
}

void ScreenshotPortal::beginAsyncWaylandSyncForRequest(quint64 requestId, int remainingRounds)
{
    PendingRequest* req = findRequestById(requestId);
    if (!req || req->finished) {
        return;
    }
    struct wl_display* display = activeWaylandDisplay();
    if (!display || wl_display_get_error(display) != 0 || remainingRounds <= 0) {
        continueRequestAfterWaylandReady(requestId);
        return;
    }
    struct wl_callback* cb = wl_display_sync(display);
    if (!cb) {
        continueRequestAfterWaylandReady(requestId);
        return;
    }

    auto syncState = std::make_unique<WaylandSyncState>();
    syncState->owner = this;
    syncState->requestId = requestId;
    syncState->remainingRounds = remainingRounds;
    syncState->callback = cb;

    static constexpr struct wl_callback_listener kRequestSyncListener = {
        .done =
            [](void* data, struct wl_callback* callback, uint32_t) {
                auto* state = static_cast<WaylandSyncState*>(data);
                if (!state) {
                    wl_callback_destroy(callback);
                    return;
                }
                state->callback = nullptr;
                wl_callback_destroy(callback);

                const QPointer<ScreenshotPortal> owner = state->owner;
                const quint64 rid = state->requestId;
                const int nextRounds = state->remainingRounds - 1;
                if (!owner) {
                    return;
                }
                PendingRequest* live = owner->findRequestById(rid);
                if (!live || live->finished) {
                    return;
                }
                live->waylandSync.reset();
                if (nextRounds > 0) {
                    owner->beginAsyncWaylandSyncForRequest(rid, nextRounds);
                } else {
                    owner->m_waylandSynced = true;
                    owner->continueRequestAfterWaylandReady(rid);
                }
            },
    };
    wl_callback_add_listener(cb, &kRequestSyncListener, syncState.get());
    req->waylandSync = std::move(syncState);
    if (req->timeoutTimer && !req->timeoutTimer->isActive()) {
        req->timeoutTimer->start(m_captureTimeoutMs);
    }
    wl_display_flush(display);
}

std::vector<ScreenshotPortal::WindowCandidate> ScreenshotPortal::collectAvailableWindows() const
{
    std::vector<WindowCandidate> windows;
    if (!m_waylandInitialized || !m_toplevelList || !m_toplevelList->isAvailable()) {
        return windows;
    }
    const QList<PhosphorWayland::ExtForeignToplevelHandle*> handles = m_toplevelList->toplevels();
    for (PhosphorWayland::ExtForeignToplevelHandle* handle : handles) {
        if (!handle || handle->isClosed() || handle->identifier().isEmpty()) {
            continue;
        }
        windows.push_back(WindowCandidate{
            .id = handle->identifier(),
            .title = handle->title(),
            .appId = handle->appId(),
        });
    }
    return windows;
}

QString ScreenshotPortal::resolveDefaultWindowId(bool activeOnly) const
{
    if (!m_waylandInitialized || !m_toplevelList || !m_toplevelList->isAvailable()) {
        return {};
    }
    if (m_activeWindowProvider) {
        const QString activeId = m_activeWindowProvider().trimmed();
        if (!activeId.isEmpty()) {
            PhosphorWayland::ExtForeignToplevelHandle* handle = m_toplevelList->findByIdentifier(activeId);
            if (handle && !handle->isClosed()) {
                return activeId;
            }
        }
    }
    if (activeOnly) {
        return {};
    }
    const QList<PhosphorWayland::ExtForeignToplevelHandle*> handles = m_toplevelList->toplevels();
    for (PhosphorWayland::ExtForeignToplevelHandle* handle : handles) {
        if (handle && !handle->isClosed() && !handle->identifier().isEmpty()) {
            return handle->identifier();
        }
    }
    return {};
}

void ScreenshotPortal::continueRequestAfterWaylandReady(quint64 requestId)
{
    const QPointer<ScreenshotPortal> guard(this);
    PendingRequest* live = findRequestById(requestId);
    if (!live || live->finished) {
        return;
    }
    if (live->timeoutTimer) {
        live->timeoutTimer->stop();
    }

    if (live->kind == RequestKind::PickColor) {
        if (!beginOutputCaptures(*live, /*singleCursorOutput=*/true)) {
            if (guard) {
                finishRequest(requestId, 2u, {});
            }
            return;
        }
        if (guard) {
            if (PendingRequest* armed = findRequestById(requestId); armed && !armed->finished && armed->timeoutTimer) {
                armed->timeoutTimer->start(m_captureTimeoutMs);
            }
        }
        return;
    }

    const quint32 target = live->target.value_or(kTargetScreen);
    if (target == kTargetScreen || target == kTargetArea) {
        if (!beginOutputCaptures(*live, /*singleCursorOutput=*/false)) {
            if (guard) {
                finishRequest(requestId, 2u, {});
            }
            return;
        }
        if (guard) {
            if (PendingRequest* armed = findRequestById(requestId); armed && !armed->finished && armed->timeoutTimer) {
                armed->timeoutTimer->start(m_captureTimeoutMs);
            }
        }
        return;
    }

    if (target == kTargetActiveWindow) {
        const QString windowId = resolveDefaultWindowId(/*activeOnly=*/true);
        if (windowId.isEmpty() || !beginToplevelCapture(*live, windowId)) {
            if (guard) {
                finishRequest(requestId, 2u, {});
            }
            return;
        }
        if (guard) {
            if (PendingRequest* armed = findRequestById(requestId); armed && !armed->finished && armed->timeoutTimer) {
                armed->timeoutTimer->start(m_captureTimeoutMs);
            }
        }
        return;
    }

    if (target == kTargetWindow) {
        if (!canCaptureToplevels()) {
            finishRequest(requestId, 2u, {});
            return;
        }
        const std::vector<WindowCandidate> candidates = collectAvailableWindows();
        if (candidates.empty()) {
            finishRequest(requestId, 2u, {});
            return;
        }
        if (m_windowPickerHandler) {
            const WindowPickRequest pickReq{
                .handlePath = live->handlePath,
                .appId = live->appId,
                .parentWindow = live->parentWindow,
                .modal = live->modal,
                .interactive = live->interactive,
                .permissionStoreChecked = live->permissionStoreChecked,
                .candidates = candidates,
            };
            auto cancelFn = m_windowPickerHandler(
                pickReq, [guard, requestId](quint32 responseCode, const QString& selectedWindowId) {
                    if (!guard) {
                        return;
                    }
                    PendingRequest* active = guard->findRequestById(requestId);
                    if (!active || active->finished || !active->captures.empty()) {
                        return;
                    }
                    active->interactiveCancel = {};
                    if (responseCode != 0u) {
                        const quint32 normalized = (responseCode == 1u) ? 1u : 2u;
                        guard->finishRequest(requestId, normalized, {});
                        return;
                    }
                    if (selectedWindowId.isEmpty() || !guard->beginToplevelCapture(*active, selectedWindowId)) {
                        if (guard) {
                            guard->finishRequest(requestId, 2u, {});
                        }
                        return;
                    }
                    if (guard) {
                        if (PendingRequest* armed = guard->findRequestById(requestId);
                            armed && !armed->finished && armed->timeoutTimer) {
                            armed->timeoutTimer->start(guard->m_captureTimeoutMs);
                        }
                    }
                });
            if (guard) {
                if (PendingRequest* stillLive = guard->findRequestById(requestId);
                    stillLive && !stillLive->finished && stillLive->captures.empty()) {
                    stillLive->interactiveCancel = std::move(cancelFn);
                }
            }
            return;
        }

        const QString windowId = resolveDefaultWindowId(/*activeOnly=*/false);
        if (windowId.isEmpty() || !beginToplevelCapture(*live, windowId)) {
            if (guard) {
                finishRequest(requestId, 2u, {});
            }
            return;
        }
        if (guard) {
            if (PendingRequest* armed = findRequestById(requestId); armed && !armed->finished && armed->timeoutTimer) {
                armed->timeoutTimer->start(m_captureTimeoutMs);
            }
        }
        return;
    }

    finishRequest(requestId, 2u, {});
}

bool ScreenshotPortal::beginToplevelCapture(PendingRequest& request, const QString& windowId)
{
    if (!canCaptureToplevels() || windowId.isEmpty()) {
        return false;
    }
    PhosphorWayland::ExtForeignToplevelHandle* handle = m_toplevelList->findByIdentifier(windowId);
    if (!handle || handle->isClosed()) {
        return false;
    }
    PhosphorWayland::ExtImageCaptureSource source = m_sourceManager->createToplevelSource(handle);
    if (!source.isValid()) {
        return false;
    }
    auto session = m_captureManager->createSession(source, PhosphorWayland::ExtImageCopyCaptureManager::Option::None);
    if (!session) {
        return false;
    }
    auto cap = std::make_unique<OutputCapture>();
    cap->outputName = windowId;
    cap->logicalRect = QRect();
    cap->scale = 1.0;
    cap->source = std::move(source);
    cap->session = std::move(session);
    request.captures.push_back(std::move(cap));

    const QPointer<ScreenshotPortal> guard(this);
    const quint64 requestId = request.id;
    wireOutputCapture(request, 0);
    if (!guard) {
        return false;
    }
    PendingRequest* afterWire = findRequestById(requestId);
    return afterWire != nullptr && !afterWire->finished;
}

bool ScreenshotPortal::beginOutputCaptures(PendingRequest& request, bool singleCursorOutput)
{
    if (!canCaptureOutputs()) {
        return false;
    }

    auto addCapture = [&](const QString& name, const QRect& logicalRect, qreal scale,
                          PhosphorWayland::ExtImageCaptureSource source) -> bool {
        if (!source.isValid()) {
            return false;
        }
        auto session =
            m_captureManager->createSession(source, PhosphorWayland::ExtImageCopyCaptureManager::Option::None);
        if (!session) {
            return false;
        }
        auto cap = std::make_unique<OutputCapture>();
        cap->outputName = name;
        cap->logicalRect = logicalRect;
        cap->scale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
        cap->source = std::move(source);
        cap->session = std::move(session);
        request.captures.push_back(std::move(cap));
        return true;
    };

    if (m_useQtDisplay) {
        const QList<QScreen*> screens = QGuiApplication::screens();
        if (screens.isEmpty()) {
            return false;
        }
        if (singleCursorOutput) {
            QList<QScreen*> candidates;
            auto appendUnique = [&candidates](QScreen* screen) {
                if (screen && !candidates.contains(screen)) {
                    candidates.append(screen);
                }
            };
            appendUnique(QGuiApplication::screenAt(request.targetLogicalPos));
            appendUnique(QGuiApplication::primaryScreen());
            for (QScreen* screen : screens) {
                appendUnique(screen);
            }
            bool added = false;
            for (QScreen* candidate : std::as_const(candidates)) {
                PhosphorWayland::ExtImageCaptureSource source = m_sourceManager->createOutputSource(candidate);
                if (!source.isValid()) {
                    continue;
                }
                if (!addCapture(candidate->name(), candidate->geometry(), candidate->devicePixelRatio(),
                                std::move(source))) {
                    return false;
                }
                added = true;
                break;
            }
            if (!added) {
                return false;
            }
        } else {
            for (QScreen* screen : screens) {
                if (!screen) {
                    continue;
                }
                PhosphorWayland::ExtImageCaptureSource source = m_sourceManager->createOutputSource(screen);
                if (!source.isValid()) {
                    continue;
                }
                if (!addCapture(screen->name(), screen->geometry(), screen->devicePixelRatio(), std::move(source))) {
                    return false;
                }
            }
        }
    } else {
        if (m_boundOutputs.empty()) {
            return false;
        }
        if (singleCursorOutput) {
            BoundOutput* target = nullptr;
            for (const std::unique_ptr<BoundOutput>& out : m_boundOutputs) {
                if (!out || !out->proxy) {
                    continue;
                }
                const QRect rect = out->logicalRect();
                if (!rect.isEmpty() && rect.contains(request.targetLogicalPos)) {
                    target = out.get();
                    break;
                }
                if (!target) {
                    target = out.get();
                }
            }
            if (!target || !target->proxy) {
                return false;
            }
            const QString outName =
                target->name.isEmpty() ? QStringLiteral("output-%1").arg(target->globalName) : target->name;
            if (!addCapture(outName, target->logicalRect(), static_cast<qreal>(std::max(target->scale, 1)),
                            m_sourceManager->createOutputSource(target->proxy))) {
                return false;
            }
        } else {
            for (const std::unique_ptr<BoundOutput>& out : m_boundOutputs) {
                if (!out || !out->proxy) {
                    continue;
                }
                const QString outName =
                    out->name.isEmpty() ? QStringLiteral("output-%1").arg(out->globalName) : out->name;
                if (!addCapture(outName, out->logicalRect(), static_cast<qreal>(std::max(out->scale, 1)),
                                m_sourceManager->createOutputSource(out->proxy))) {
                    return false;
                }
            }
        }
    }

    if (request.captures.empty()) {
        return false;
    }

    const QPointer<ScreenshotPortal> guard(this);
    const quint64 requestId = request.id;
    const std::size_t count = request.captures.size();
    for (std::size_t i = 0; i < count; ++i) {
        if (!guard) {
            return false;
        }
        PendingRequest* live = findRequestById(requestId);
        if (!live || live->finished || i >= live->captures.size()) {
            return false;
        }
        wireOutputCapture(*live, i);
    }

    if (!guard) {
        return false;
    }
    PendingRequest* afterWire = findRequestById(requestId);
    return afterWire != nullptr && !afterWire->finished;
}

void ScreenshotPortal::wireOutputCapture(PendingRequest& request, std::size_t captureIndex)
{
    if (captureIndex >= request.captures.size() || !request.captures[captureIndex]
        || !request.captures[captureIndex]->session) {
        return;
    }

    const quint64 requestId = request.id;
    PhosphorWayland::ExtImageCopyCaptureSession* session = request.captures[captureIndex]->session.get();
    QObject::connect(session, &PhosphorWayland::ExtImageCopyCaptureSession::constraintsChanged, this,
                     [this, requestId, captureIndex]() {
                         onSessionConstraintsUpdated(requestId, captureIndex);
                     });
    QObject::connect(session, &PhosphorWayland::ExtImageCopyCaptureSession::stopped, this,
                     [this, requestId, captureIndex]() {
                         onSessionStopped(requestId, captureIndex);
                     });

    if (session->isConstraintsReady()) {
        onSessionConstraintsUpdated(requestId, captureIndex);
    }
}

void ScreenshotPortal::onSessionConstraintsUpdated(quint64 requestId, std::size_t captureIndex)
{
    PendingRequest* req = findRequestById(requestId);
    if (!req || req->finished || captureIndex >= req->captures.size()) {
        return;
    }
    OutputCapture* cap = req->captures[captureIndex].get();
    if (!cap || cap->completed || !cap->session || cap->session->isStopped() || !cap->session->isConstraintsReady()) {
        return;
    }

    ++cap->constraintsGeneration;
    if (cap->frame) {
        return;
    }

    startFrameCapture(requestId, captureIndex);
}

void ScreenshotPortal::startFrameCapture(quint64 requestId, std::size_t captureIndex)
{
    PendingRequest* req = findRequestById(requestId);
    if (!req || req->finished || captureIndex >= req->captures.size()) {
        return;
    }
    OutputCapture* cap = req->captures[captureIndex].get();
    if (!cap || cap->completed || !cap->session || cap->session->isStopped() || cap->frame) {
        return;
    }

    const QSize requiredSize = cap->session->bufferSize();
    if (!isWithinImageBudget(requiredSize)) {
        finishRequest(requestId, 2u, {});
        return;
    }
    const std::optional<uint32_t> preferredFormat =
        PhosphorWayland::ShmBuffer::choosePreferredShmFormat(cap->session->shmFormats());
    if (!preferredFormat.has_value()) {
        finishRequest(requestId, 2u, {});
        return;
    }

    const bool bufferMatches = cap->shmBuffer.isValid() && cap->shmBuffer.size() == requiredSize
        && cap->shmBuffer.shmFormat() == *preferredFormat;
    if (!bufferMatches) {
        cap->shmBuffer = cap->session->createShmBuffer(*preferredFormat);
        if (!cap->shmBuffer.isValid()) {
            finishRequest(requestId, 2u, {});
            return;
        }
    }
    cap->bufferConstraintsGeneration = cap->constraintsGeneration;

    auto frame = cap->session->createFrame();
    if (!frame || !frame->attachBuffer(cap->shmBuffer)) {
        finishRequest(requestId, 2u, {});
        return;
    }
    frame->damageBuffer(0, 0, cap->shmBuffer.width(), cap->shmBuffer.height());

    cap->frame = std::move(frame);
    QObject::connect(cap->frame.get(), &PhosphorWayland::ExtImageCopyCaptureFrame::ready, this,
                     [this, requestId, captureIndex]() {
                         onFrameReady(requestId, captureIndex);
                     });
    QObject::connect(cap->frame.get(), &PhosphorWayland::ExtImageCopyCaptureFrame::failed, this,
                     [this, requestId, captureIndex](PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason reason) {
                         onFrameFailed(requestId, captureIndex, reason);
                     });

    if (!cap->frame->capture()) {
        finishRequest(requestId, 2u, {});
    }
}

void ScreenshotPortal::onFrameReady(quint64 requestId, std::size_t captureIndex)
{
    PendingRequest* req = findRequestById(requestId);
    if (!req || req->finished || captureIndex >= req->captures.size()) {
        return;
    }
    OutputCapture* cap = req->captures[captureIndex].get();
    if (!cap || cap->completed || !cap->frame) {
        return;
    }

    auto finishedFrame = std::move(cap->frame);
    QObject::disconnect(finishedFrame.get(), nullptr, this, nullptr);
    const auto transform = finishedFrame->transform();
    const QImage rawImage = cap->shmBuffer.copyToImage();

    if (cap->session) {
        QObject::disconnect(cap->session.get(), nullptr, this, nullptr);
        cap->session.reset();
    }
    cap->shmBuffer.reset();
    cap->source.reset();
    finishedFrame.reset();

    cap->capturedImage = applyInverseTransform(rawImage, transform);
    cap->completed = true;

    if (cap->capturedImage.isNull() || !isWithinImageBudget(cap->capturedImage.size())) {
        finishRequest(requestId, 2u, {});
        return;
    }

    for (const std::unique_ptr<OutputCapture>& entry : req->captures) {
        if (!entry || !entry->completed) {
            return;
        }
    }
    onAllOutputsCaptured(requestId);
}

void ScreenshotPortal::onFrameFailed(quint64 requestId, std::size_t captureIndex,
                                     PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason reason)
{
    PendingRequest* req = findRequestById(requestId);
    if (!req || req->finished || captureIndex >= req->captures.size()) {
        return;
    }
    OutputCapture* cap = req->captures[captureIndex].get();
    if (!cap || cap->completed) {
        return;
    }

    auto failedFrame = std::move(cap->frame);
    if (failedFrame) {
        QObject::disconnect(failedFrame.get(), nullptr, this, nullptr);
        failedFrame.reset();
    }

    using Reason = PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason;
    if (reason == Reason::BufferConstraints) {
        cap->shmBuffer.reset();
        ++cap->constraintRetries;
        if (cap->constraintRetries > kMaxConstraintRetries || !cap->session || cap->session->isStopped()) {
            finishRequest(requestId, 2u, {});
            return;
        }
        if (cap->constraintsGeneration != cap->bufferConstraintsGeneration) {
            startFrameCapture(requestId, captureIndex);
            return;
        }
        return;
    }

    finishRequest(requestId, 2u, {});
}

void ScreenshotPortal::onSessionStopped(quint64 requestId, std::size_t captureIndex)
{
    PendingRequest* req = findRequestById(requestId);
    if (!req || req->finished || captureIndex >= req->captures.size()) {
        return;
    }
    OutputCapture* cap = req->captures[captureIndex].get();
    if (!cap || cap->completed) {
        return;
    }
    finishRequest(requestId, 2u, {});
}

void ScreenshotPortal::onAllOutputsCaptured(quint64 requestId)
{
    PendingRequest* req = findRequestById(requestId);
    if (!req || req->finished || req->captures.empty()) {
        return;
    }

    if (req->kind == RequestKind::PickColor) {
        const OutputCapture& cap = *req->captures.front();
        const QImage& img = cap.capturedImage;
        if (img.isNull() || img.width() <= 0 || img.height() <= 0) {
            finishRequest(requestId, 2u, {});
            return;
        }

        QRect logicalRect = cap.logicalRect;
        if (logicalRect.isEmpty()) {
            const qreal safeScale = (std::isfinite(cap.scale) && cap.scale > 0.0) ? cap.scale : 1.0;
            logicalRect = QRect(logicalRect.topLeft(),
                                QSize(std::max(1, qRound(static_cast<qreal>(img.width()) / safeScale)),
                                      std::max(1, qRound(static_cast<qreal>(img.height()) / safeScale))));
        }

        const double scaleX = static_cast<double>(img.width()) / static_cast<double>(std::max(1, logicalRect.width()));
        const double scaleY =
            static_cast<double>(img.height()) / static_cast<double>(std::max(1, logicalRect.height()));
        const double dx =
            static_cast<double>(static_cast<qint64>(req->targetLogicalPos.x()) - static_cast<qint64>(logicalRect.x()));
        const double dy =
            static_cast<double>(static_cast<qint64>(req->targetLogicalPos.y()) - static_cast<qint64>(logicalRect.y()));
        const int px = static_cast<int>(std::clamp(std::floor(dx * scaleX), 0.0, static_cast<double>(img.width() - 1)));
        const int py =
            static_cast<int>(std::clamp(std::floor(dy * scaleY), 0.0, static_cast<double>(img.height() - 1)));

        const QColor sampled = img.pixelColor(px, py);
        const QRgba64 rgba = sampled.rgba64();
        const PortalColor color = sanitizeColor(PortalColor{
            .red = static_cast<double>(rgba.red()) / 65535.0,
            .green = static_cast<double>(rgba.green()) / 65535.0,
            .blue = static_cast<double>(rgba.blue()) / 65535.0,
        });
        finishRequest(requestId, 0u, QVariantMap{{QStringLiteral("color"), QVariant::fromValue(color)}});
        return;
    }

    std::vector<OutputImage> outputImages;
    outputImages.reserve(req->captures.size());
    for (const std::unique_ptr<OutputCapture>& entry : req->captures) {
        if (!entry || entry->capturedImage.isNull()) {
            finishRequest(requestId, 2u, {});
            return;
        }
        outputImages.push_back(OutputImage{
            .image = entry->capturedImage,
            .logicalRect = entry->logicalRect,
            .scale = entry->scale,
        });
    }

    QRect logicalBounds;
    const QImage composited = compositeOutputs(outputImages, &logicalBounds);
    if (composited.isNull()) {
        finishRequest(requestId, 2u, {});
        return;
    }

    const bool requiresInteractive = req->interactive || (req->target.has_value() && *req->target == kTargetArea);
    if (requiresInteractive && m_interactiveScreenshotHandler) {
        if (req->timeoutTimer) {
            req->timeoutTimer->stop();
        }
        const InteractiveRequest interactiveReq{
            .handlePath = req->handlePath,
            .appId = req->appId,
            .parentWindow = req->parentWindow,
            .modal = req->modal,
            .permissionStoreChecked = req->permissionStoreChecked,
            .image = composited,
            .logicalBounds = logicalBounds,
            .target = req->target.value_or(0u),
        };
        const QPointer<ScreenshotPortal> guard(this);
        auto cancelFn = m_interactiveScreenshotHandler(
            interactiveReq, [guard, requestId](quint32 responseCode, const QImage& finalImage) {
                if (!guard) {
                    return;
                }
                PendingRequest* live = guard->findRequestById(requestId);
                if (!live || live->finished) {
                    return;
                }
                live->interactiveCancel = {};
                if (responseCode != 0u) {
                    const quint32 normalized = (responseCode == 1u) ? 1u : 2u;
                    guard->finishRequest(requestId, normalized, {});
                    return;
                }
                if (finalImage.isNull() || !isWithinImageBudget(finalImage.size())) {
                    guard->finishRequest(requestId, 2u, {});
                    return;
                }
                QString savedPath;
                if (!guard->saveScreenshotPng(finalImage, &savedPath)) {
                    guard->finishRequest(requestId, 2u, {});
                    return;
                }
                const QString uri = QString::fromUtf8(QUrl::fromLocalFile(savedPath).toEncoded());
                guard->finishRequest(requestId, 0u, QVariantMap{{QStringLiteral("uri"), uri}});
            });
        if (guard) {
            if (PendingRequest* live = guard->findRequestById(requestId); live && !live->finished) {
                live->interactiveCancel = std::move(cancelFn);
            }
        }
        return;
    }

    QString savedPath;
    if (!saveScreenshotPng(composited, &savedPath)) {
        finishRequest(requestId, 2u, {});
        return;
    }
    const QString uri = QString::fromUtf8(QUrl::fromLocalFile(savedPath).toEncoded());
    finishRequest(requestId, 0u, QVariantMap{{QStringLiteral("uri"), uri}});
}

QString ScreenshotPortal::resolveOutputDirectory() const
{
    if (!m_outputDirectory.isEmpty()) {
        if (QDir().mkpath(m_outputDirectory)) {
            return m_outputDirectory;
        }
        return {};
    }

    const QString picturesDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (!picturesDir.isEmpty()) {
        const QString screenshotsDir = picturesDir + QStringLiteral("/Screenshots");
        if (QDir().mkpath(screenshotsDir)) {
            return screenshotsDir;
        }
    }

    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (!cacheDir.isEmpty()) {
        const QString fallbackCache = cacheDir + QStringLiteral("/phosphor-works/lambent/screenshots");
        if (QDir().mkpath(QFileInfo(fallbackCache).absolutePath()) && ensurePrivateDirectory(fallbackCache)) {
            return fallbackCache;
        }
    }

    const QString tempFallback =
        QDir::tempPath() + QStringLiteral("/lambent-screenshots-%1").arg(static_cast<qulonglong>(::geteuid()));
    if (ensurePrivateDirectory(tempFallback)) {
        return tempFallback;
    }
    return {};
}

bool ScreenshotPortal::saveScreenshotPng(const QImage& image, QString* outPath) const
{
    if (image.isNull() || !outPath) {
        return false;
    }
    const QString resolvedDir = resolveOutputDirectory();
    if (resolvedDir.isEmpty()) {
        qCWarning(lcScreenshotPortal) << "Could not resolve writable screenshot directory";
        return false;
    }
    const QString dirPath = QDir(resolvedDir).absolutePath();

    const QString timestamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QDir dir(dirPath);

    QByteArray tmpTemplate = QFile::encodeName(dir.filePath(QStringLiteral(".Screenshot-XXXXXX.tmp")));
    // mkostemps creates the file with 0600 permissions atomically.
    const int fd = ::mkostemps(tmpTemplate.data(), 4, O_CLOEXEC);
    if (fd < 0) {
        qCWarning(lcScreenshotPortal) << "Failed to create temporary screenshot file in" << dirPath;
        return false;
    }
    if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
        ::close(fd);
        ::unlink(tmpTemplate.constData());
        qCWarning(lcScreenshotPortal) << "Failed to enforce 0600 permissions on temporary screenshot file";
        return false;
    }

    QFile tmpFile;
    if (!tmpFile.open(fd, QIODevice::WriteOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        ::unlink(tmpTemplate.constData());
        qCWarning(lcScreenshotPortal) << "Failed to open temporary screenshot file:" << tmpFile.errorString();
        return false;
    }
    if (!image.save(&tmpFile, "PNG") || !tmpFile.flush()) {
        tmpFile.close();
        ::unlink(tmpTemplate.constData());
        qCWarning(lcScreenshotPortal) << "Failed to encode screenshot PNG in" << dirPath;
        return false;
    }
    tmpFile.close();
    if (tmpFile.error() != QFileDevice::NoError) {
        (void)::unlink(tmpTemplate.constData());
        qCWarning(lcScreenshotPortal) << "Failed to finalize temporary screenshot file:" << tmpFile.errorString();
        return false;
    }

    for (int attempt = 0; attempt < kMaxFilenameAttempts; ++attempt) {
        const quint64 randBits = QRandomGenerator::global()->generate64();
        const QString suffix = QString::number(randBits, 16).rightJustified(16, QLatin1Char('0'));
        const QString candidate = dir.filePath(QStringLiteral("Screenshot-%1-%2.png").arg(timestamp, suffix.left(8)));
        const QByteArray finalEncoded = QFile::encodeName(candidate);

        if (::link(tmpTemplate.constData(), finalEncoded.constData()) == 0) {
            (void)::unlink(tmpTemplate.constData());
            *outPath = candidate;
            return true;
        }
        if (errno == EEXIST) {
            continue;
        }
        if (errno == EPERM || errno == ENOSYS || errno == EOPNOTSUPP || errno == EMLINK) {
#ifdef RENAME_NOREPLACE
            if (::renameat2(AT_FDCWD, tmpTemplate.constData(), AT_FDCWD, finalEncoded.constData(), RENAME_NOREPLACE)
                == 0) {
                *outPath = candidate;
                return true;
            }
            if (errno == EEXIST) {
                continue;
            }
            if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) {
                break;
            }
#endif
            struct stat st{};
            if (::lstat(finalEncoded.constData(), &st) == 0) {
                continue;
            }
            if (::rename(tmpTemplate.constData(), finalEncoded.constData()) == 0) {
                *outPath = candidate;
                return true;
            }
        }
        break;
    }

    (void)::unlink(tmpTemplate.constData());
    qCWarning(lcScreenshotPortal) << "Failed to place screenshot file in" << dirPath;
    return false;
}

void ScreenshotPortal::teardownWayland()
{
    m_initSync.reset();
    m_waylandSynced = false;
    if (m_compositorLostCookie != 0) {
        PhosphorWayland::removeCompositorLostCallback(m_compositorLostCookie);
        m_compositorLostCookie = 0;
    }
    teardownOutputRegistry();
    m_toplevelList.reset();
    m_captureManager.reset();
    m_sourceManager.reset();
    m_waylandInitialized = false;
}

void ScreenshotPortal::flushExplicitDisplay() const
{
    if (m_explicitDisplay && wl_display_get_error(m_explicitDisplay) == 0) {
        wl_display_flush(m_explicitDisplay);
    }
}

void ScreenshotPortal::setupOutputRegistry()
{
    if (!m_explicitDisplay || m_outputRegistry) {
        return;
    }
    m_outputRegistry = wl_display_get_registry(m_explicitDisplay);
    if (!m_outputRegistry) {
        return;
    }
    static constexpr struct wl_registry_listener kRegistryListener =
        makeRegistryListener(&ScreenshotPortal::handleRegistryGlobal, &ScreenshotPortal::handleRegistryGlobalRemove);
    wl_registry_add_listener(m_outputRegistry, &kRegistryListener, this);
    flushExplicitDisplay();
}

void ScreenshotPortal::teardownOutputRegistry()
{
    bool destroyedAny = false;
    for (std::unique_ptr<BoundOutput>& output : m_boundOutputs) {
        if (output && output->proxy) {
            wl_proxy_set_user_data(reinterpret_cast<struct wl_proxy*>(output->proxy), nullptr);
#ifdef WL_OUTPUT_RELEASE_SINCE_VERSION
            if (output->version >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
                wl_output_release(output->proxy);
            } else {
                wl_output_destroy(output->proxy);
            }
#else
            wl_output_destroy(output->proxy);
#endif
            output->proxy = nullptr;
            destroyedAny = true;
        }
    }
    m_boundOutputs.clear();

    if (m_outputRegistry) {
        wl_proxy_set_user_data(reinterpret_cast<struct wl_proxy*>(m_outputRegistry), nullptr);
        wl_registry_destroy(m_outputRegistry);
        m_outputRegistry = nullptr;
        destroyedAny = true;
    }

    if (destroyedAny) {
        flushExplicitDisplay();
    }
}

void ScreenshotPortal::bindOutputGlobal(uint32_t name, uint32_t version)
{
    if (!m_outputRegistry || version == 0) {
        return;
    }
    for (const std::unique_ptr<BoundOutput>& existing : m_boundOutputs) {
        if (existing && existing->globalName == name) {
            return;
        }
    }
    const uint32_t bindVersion =
        std::min({version, kMaxOutputVersion, static_cast<uint32_t>(wl_output_interface.version)});
    auto* proxy =
        static_cast<struct wl_output*>(wl_registry_bind(m_outputRegistry, name, &wl_output_interface, bindVersion));
    if (!proxy) {
        return;
    }

    auto entry = std::make_unique<BoundOutput>();
    entry->owner = this;
    entry->proxy = proxy;
    entry->globalName = name;
    entry->version = bindVersion;

    static constexpr struct wl_output_listener kOutputListener =
        makeOutputListener(&ScreenshotPortal::handleOutputGeometry, &ScreenshotPortal::handleOutputMode,
                           &ScreenshotPortal::handleOutputDone, &ScreenshotPortal::handleOutputScale,
                           &ScreenshotPortal::handleOutputName, &ScreenshotPortal::handleOutputDescription);
    wl_output_add_listener(proxy, &kOutputListener, entry.get());
    m_boundOutputs.push_back(std::move(entry));
    flushExplicitDisplay();
}

void ScreenshotPortal::removeOutputGlobal(uint32_t name)
{
    bool removed = false;
    for (auto it = m_boundOutputs.begin(); it != m_boundOutputs.end();) {
        if (*it && (*it)->globalName == name) {
            if ((*it)->proxy) {
                wl_proxy_set_user_data(reinterpret_cast<struct wl_proxy*>((*it)->proxy), nullptr);
#ifdef WL_OUTPUT_RELEASE_SINCE_VERSION
                if ((*it)->version >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
                    wl_output_release((*it)->proxy);
                } else {
                    wl_output_destroy((*it)->proxy);
                }
#else
                wl_output_destroy((*it)->proxy);
#endif
                (*it)->proxy = nullptr;
            }
            it = m_boundOutputs.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) {
        flushExplicitDisplay();
    }
}

void ScreenshotPortal::handleRegistryGlobal(void* data, struct wl_registry*, uint32_t name, const char* interface,
                                            uint32_t version)
{
    if (!data || !interface) {
        return;
    }
    auto* self = static_cast<ScreenshotPortal*>(data);
    if (std::strcmp(interface, wl_output_interface.name) == 0) {
        self->bindOutputGlobal(name, version);
    }
}

void ScreenshotPortal::handleRegistryGlobalRemove(void* data, struct wl_registry*, uint32_t name)
{
    if (!data) {
        return;
    }
    static_cast<ScreenshotPortal*>(data)->removeOutputGlobal(name);
}

void ScreenshotPortal::handleOutputGeometry(void* data, struct wl_output*, int32_t x, int32_t y, int32_t, int32_t,
                                            int32_t, const char*, const char*, int32_t transform)
{
    if (!data) {
        return;
    }
    auto* entry = static_cast<BoundOutput*>(data);
    entry->x = x;
    entry->y = y;
    entry->transform = transform;
}

void ScreenshotPortal::handleOutputMode(void* data, struct wl_output*, uint32_t flags, int32_t width, int32_t height,
                                        int32_t)
{
    if (!data || (flags & WL_OUTPUT_MODE_CURRENT) == 0 || width <= 0 || height <= 0) {
        return;
    }
    auto* entry = static_cast<BoundOutput*>(data);
    entry->modeWidth = width;
    entry->modeHeight = height;
}

void ScreenshotPortal::handleOutputDone(void* data, struct wl_output*)
{
    if (!data) {
        return;
    }
    static_cast<BoundOutput*>(data)->done = true;
}

void ScreenshotPortal::handleOutputScale(void* data, struct wl_output*, int32_t factor)
{
    if (!data || factor <= 0) {
        return;
    }
    static_cast<BoundOutput*>(data)->scale = factor;
}

void ScreenshotPortal::handleOutputName(void* data, struct wl_output*, const char* name)
{
    if (!data || !name) {
        return;
    }
    static_cast<BoundOutput*>(data)->name = QString::fromUtf8(name);
}

void ScreenshotPortal::handleOutputDescription(void*, struct wl_output*, const char*)
{
}

} // namespace PhosphorShellApp
