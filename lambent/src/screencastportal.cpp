// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ScreenCastPortal.h"

#include <QCoreApplication>
#include <QDBusError>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QRandomGenerator>
#include <QScreen>
#include <QStringList>
#if QT_CONFIG(wayland)
#include <QtGui/qguiapplication_platform.h>
#endif

#include <pipewire/pipewire.h>
#include <spa/buffer/meta.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>

#include <wayland-client-protocol.h>
#include <wayland-client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

Q_LOGGING_CATEGORY(lcScreenCastPortal, "phosphorshell.screencast")

namespace {

constexpr uint32_t kScreenCastMaxOutputVersion = 4u;
constexpr qsizetype kScreenCastMaxObjectPathLen = 256;
constexpr quint32 kScreenCastRestoreVersion = 1u;
constexpr const char* kScreenCastRestoreVendor = "Lambent";
constexpr qsizetype kScreenCastMaxEncodedRestoreSources = 32;

bool isValidScreenCastObjectPath(const QString& path)
{
    if (path.size() < 2 || path.size() > kScreenCastMaxObjectPathLen || !path.startsWith(QLatin1Char('/'))
        || path.endsWith(QLatin1Char('/'))) {
        return false;
    }
    if (path == QLatin1String(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath)) {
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

bool demarshalScreenCastOptions(const QVariant& raw, QVariantMap* out)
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

bool demarshalScreenCastRestoreData(const QVariant& raw, PhosphorShellApp::PortalRestoreData* out)
{
    if (!out) {
        return false;
    }
    if (raw.metaType() == QMetaType::fromType<PhosphorShellApp::PortalRestoreData>()) {
        *out = raw.value<PhosphorShellApp::PortalRestoreData>();
        return true;
    }
    if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("(suv)")) {
            return false;
        }
        arg >> *out;
        return true;
    }
    return false;
}

bool screenCastIsRunningOnWayland()
{
    const auto* guiApp = qobject_cast<const QGuiApplication*>(QCoreApplication::instance());
    if (!guiApp) {
        return false;
    }
    return guiApp->platformName().startsWith(QLatin1String("wayland"), Qt::CaseInsensitive);
}

bool screenCastWithinFrameBudget(const QSize& size) noexcept
{
    if (!size.isValid() || size.width() <= 0 || size.height() <= 0) {
        return false;
    }
    if (size.width() > PhosphorShellApp::ScreenCastPortal::kMaxFrameDimension
        || size.height() > PhosphorShellApp::ScreenCastPortal::kMaxFrameDimension) {
        return false;
    }
    const qint64 pixels = static_cast<qint64>(size.width()) * static_cast<qint64>(size.height());
    return pixels > 0 && pixels <= PhosphorShellApp::ScreenCastPortal::kMaxFramePixels;
}

QString generateScreenCastToken()
{
    const quint64 hi = QRandomGenerator::global()->generate64();
    const quint64 lo = QRandomGenerator::global()->generate64();
    return QString::number(hi, 16).rightJustified(16, QLatin1Char('0'))
        + QString::number(lo, 16).rightJustified(16, QLatin1Char('0'));
}

QString screenCastInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.ScreenCast\">"
        "  <method name=\"CreateSession\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"SelectSources\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"Start\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <property name=\"AvailableSourceTypes\" type=\"u\" access=\"read\"/>"
        "  <property name=\"AvailableCursorModes\" type=\"u\" access=\"read\"/>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

QString screenCastRequestInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Request\">"
        "  <method name=\"Close\"/>"
        "</interface>");
}

QString screenCastSessionInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Session\">"
        "  <method name=\"Close\"/>"
        "  <signal name=\"Closed\"/>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

constexpr struct wl_registry_listener
makeScreenCastRegistryListener(void (*onGlobal)(void*, struct wl_registry*, uint32_t, const char*, uint32_t),
                               void (*onGlobalRemove)(void*, struct wl_registry*, uint32_t))
{
    struct wl_registry_listener listener{};
    listener.global = onGlobal;
    listener.global_remove = onGlobalRemove;
    return listener;
}

constexpr struct wl_output_listener makeScreenCastOutputListener(
    void (*onGeometry)(void*, struct wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*,
                       int32_t),
    void (*onMode)(void*, struct wl_output*, uint32_t, int32_t, int32_t, int32_t),
    void (*onDone)(void*, struct wl_output*), void (*onScale)(void*, struct wl_output*, int32_t),
    void (*onName)(void*, struct wl_output*, const char*), void (*onDescription)(void*, struct wl_output*, const char*))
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

void ensureScreenCastPipeWireInit()
{
    static std::once_flag once;
    std::call_once(once, []() {
        pw_init(nullptr, nullptr);
    });
}

std::optional<uint32_t> chooseScreenCastShmFormat(const QList<uint32_t>& supportedFormats) noexcept
{
    static constexpr uint32_t kPreferredFormats[] = {
        WL_SHM_FORMAT_ARGB8888,
        WL_SHM_FORMAT_XRGB8888,
        WL_SHM_FORMAT_ABGR8888,
        WL_SHM_FORMAT_XBGR8888,
    };
    for (const uint32_t candidate : kPreferredFormats) {
        if (supportedFormats.contains(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::optional<uint32_t> wlShmFormatToSpaVideoFormat(uint32_t wlShmFormat) noexcept
{
    switch (wlShmFormat) {
    case WL_SHM_FORMAT_ARGB8888:
        return SPA_VIDEO_FORMAT_BGRA;
    case WL_SHM_FORMAT_XRGB8888:
        return SPA_VIDEO_FORMAT_BGRx;
    case WL_SHM_FORMAT_ABGR8888:
        return SPA_VIDEO_FORMAT_RGBA;
    case WL_SHM_FORMAT_XBGR8888:
        return SPA_VIDEO_FORMAT_RGBx;
    default:
        return std::nullopt;
    }
}

bool isSupportedSpaVideoFormat(uint32_t spaFormat) noexcept
{
    return spaFormat == SPA_VIDEO_FORMAT_BGRA || spaFormat == SPA_VIDEO_FORMAT_BGRx
        || spaFormat == SPA_VIDEO_FORMAT_RGBA || spaFormat == SPA_VIDEO_FORMAT_RGBx;
}

bool isOpaqueSpaVideoFormat(uint32_t spaFormat) noexcept
{
    return spaFormat == SPA_VIDEO_FORMAT_BGRx || spaFormat == SPA_VIDEO_FORMAT_RGBx;
}

bool hasAlphaSpaVideoFormat(uint32_t spaFormat) noexcept
{
    return spaFormat == SPA_VIDEO_FORMAT_BGRA || spaFormat == SPA_VIDEO_FORMAT_RGBA;
}

bool spaVideoFormatNeedsRedBlueSwap(uint32_t srcSpaFormat, uint32_t dstSpaFormat) noexcept
{
    const bool srcIsBgr = (srcSpaFormat == SPA_VIDEO_FORMAT_BGRA || srcSpaFormat == SPA_VIDEO_FORMAT_BGRx);
    const bool dstIsBgr = (dstSpaFormat == SPA_VIDEO_FORMAT_BGRA || dstSpaFormat == SPA_VIDEO_FORMAT_BGRx);
    const bool srcIsRgb = (srcSpaFormat == SPA_VIDEO_FORMAT_RGBA || srcSpaFormat == SPA_VIDEO_FORMAT_RGBx);
    const bool dstIsRgb = (dstSpaFormat == SPA_VIDEO_FORMAT_RGBA || dstSpaFormat == SPA_VIDEO_FORMAT_RGBx);
    return (srcIsBgr && dstIsRgb) || (srcIsRgb && dstIsBgr);
}

uint32_t
bufferTransformToSpaVideoTransform(PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform transform) noexcept
{
    using Transform = PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform;
    switch (transform) {
    case Transform::Normal:
        return SPA_META_TRANSFORMATION_None;
    case Transform::Rotated90:
        return SPA_META_TRANSFORMATION_90;
    case Transform::Rotated180:
        return SPA_META_TRANSFORMATION_180;
    case Transform::Rotated270:
        return SPA_META_TRANSFORMATION_270;
    case Transform::Flipped:
        return SPA_META_TRANSFORMATION_Flipped;
    case Transform::Flipped90:
        return SPA_META_TRANSFORMATION_Flipped90;
    case Transform::Flipped180:
        return SPA_META_TRANSFORMATION_Flipped180;
    case Transform::Flipped270:
        return SPA_META_TRANSFORMATION_Flipped270;
    }
    return SPA_META_TRANSFORMATION_None;
}

const struct spa_pod* buildScreenCastEnumFormatPod(uint8_t* buffer, uint32_t bufferSize,
                                                   const PhosphorShellApp::ScreenCastVideoFormat& format)
{
    const std::optional<uint32_t> preferredOpt = wlShmFormatToSpaVideoFormat(format.wlShmFormat);
    if (!preferredOpt.has_value()) {
        return nullptr;
    }
    const uint32_t preferred = *preferredOpt;

    struct spa_pod_builder builder{};
    spa_pod_builder_init(&builder, buffer, bufferSize);

    const uint32_t fpsNum = format.framerateNum > 0 ? format.framerateNum : 60u;
    const uint32_t fpsDen = format.framerateDen > 0 ? format.framerateDen : 1u;

    struct spa_pod_frame objFrame{};
    spa_pod_builder_push_object(&builder, &objFrame, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_prop(&builder, SPA_FORMAT_mediaType, 0);
    spa_pod_builder_id(&builder, SPA_MEDIA_TYPE_video);
    spa_pod_builder_prop(&builder, SPA_FORMAT_mediaSubtype, 0);
    spa_pod_builder_id(&builder, SPA_MEDIA_SUBTYPE_raw);

    spa_pod_builder_prop(&builder, SPA_FORMAT_VIDEO_format, 0);
    struct spa_pod_frame fmtChoice{};
    spa_pod_builder_push_choice(&builder, &fmtChoice, SPA_CHOICE_Enum, 0);
    spa_pod_builder_id(&builder, preferred);
    spa_pod_builder_id(&builder, preferred);
    if (preferred != SPA_VIDEO_FORMAT_BGRx) {
        spa_pod_builder_id(&builder, SPA_VIDEO_FORMAT_BGRx);
    }
    // Offer alpha formats only when the source format actually carries alpha.
    if (hasAlphaSpaVideoFormat(preferred) && preferred != SPA_VIDEO_FORMAT_BGRA) {
        spa_pod_builder_id(&builder, SPA_VIDEO_FORMAT_BGRA);
    }
    spa_pod_builder_pop(&builder, &fmtChoice);

    spa_pod_builder_prop(&builder, SPA_FORMAT_VIDEO_size, 0);
    spa_pod_builder_rectangle(&builder, format.width, format.height);

    spa_pod_builder_prop(&builder, SPA_FORMAT_VIDEO_framerate, 0);
    struct spa_pod_frame fpsChoice{};
    spa_pod_builder_push_choice(&builder, &fpsChoice, SPA_CHOICE_Range, 0);
    spa_pod_builder_fraction(&builder, 0u, 1u);
    spa_pod_builder_fraction(&builder, 0u, 1u);
    spa_pod_builder_fraction(&builder, fpsNum, fpsDen);
    spa_pod_builder_pop(&builder, &fpsChoice);

    spa_pod_builder_prop(&builder, SPA_FORMAT_VIDEO_maxFramerate, 0);
    struct spa_pod_frame maxFpsChoice{};
    spa_pod_builder_push_choice(&builder, &maxFpsChoice, SPA_CHOICE_Range, 0);
    spa_pod_builder_fraction(&builder, fpsNum, fpsDen);
    spa_pod_builder_fraction(&builder, 1u, 1u);
    spa_pod_builder_fraction(&builder, fpsNum, fpsDen);
    spa_pod_builder_pop(&builder, &maxFpsChoice);

    return static_cast<const struct spa_pod*>(spa_pod_builder_pop(&builder, &objFrame));
}

const struct spa_pod* buildScreenCastBuffersPod(uint8_t* buffer, uint32_t bufferSize, int32_t byteSize, int32_t stride)
{
    struct spa_pod_builder builder{};
    spa_pod_builder_init(&builder, buffer, bufferSize);

    struct spa_pod_frame objFrame{};
    spa_pod_builder_push_object(&builder, &objFrame, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers);

    spa_pod_builder_prop(&builder, SPA_PARAM_BUFFERS_buffers, 0);
    struct spa_pod_frame bufChoice{};
    spa_pod_builder_push_choice(&builder, &bufChoice, SPA_CHOICE_Range, 0);
    spa_pod_builder_int(&builder, 4);
    spa_pod_builder_int(&builder, 2);
    spa_pod_builder_int(&builder, 8);
    spa_pod_builder_pop(&builder, &bufChoice);

    spa_pod_builder_prop(&builder, SPA_PARAM_BUFFERS_blocks, 0);
    spa_pod_builder_int(&builder, 1);

    spa_pod_builder_prop(&builder, SPA_PARAM_BUFFERS_size, 0);
    spa_pod_builder_int(&builder, byteSize);

    spa_pod_builder_prop(&builder, SPA_PARAM_BUFFERS_stride, 0);
    spa_pod_builder_int(&builder, stride);

    spa_pod_builder_prop(&builder, SPA_PARAM_BUFFERS_align, 0);
    spa_pod_builder_int(&builder, 16);

    spa_pod_builder_prop(&builder, SPA_PARAM_BUFFERS_dataType, 0);
    struct spa_pod_frame dtChoice{};
    spa_pod_builder_push_choice(&builder, &dtChoice, SPA_CHOICE_Flags, 0);
    const int32_t shmFlags = (1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr);
    spa_pod_builder_int(&builder, shmFlags);
    spa_pod_builder_pop(&builder, &dtChoice);

    return static_cast<const struct spa_pod*>(spa_pod_builder_pop(&builder, &objFrame));
}

const struct spa_pod* buildScreenCastMetaPod(uint8_t* buffer, uint32_t bufferSize, uint32_t metaType, int32_t metaSize)
{
    struct spa_pod_builder builder{};
    spa_pod_builder_init(&builder, buffer, bufferSize);

    struct spa_pod_frame objFrame{};
    spa_pod_builder_push_object(&builder, &objFrame, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta);
    spa_pod_builder_prop(&builder, SPA_PARAM_META_type, 0);
    spa_pod_builder_id(&builder, metaType);
    spa_pod_builder_prop(&builder, SPA_PARAM_META_size, 0);
    spa_pod_builder_int(&builder, metaSize);

    return static_cast<const struct spa_pod*>(spa_pod_builder_pop(&builder, &objFrame));
}

QStringList
encodeScreenCastSourcesForRestore(const std::vector<PhosphorShellApp::ScreenCastPortal::SelectedSource>& sources)
{
    QStringList encoded;
    encoded.reserve(static_cast<qsizetype>(sources.size()));
    for (const auto& src : sources) {
        if (encoded.size() >= kScreenCastMaxEncodedRestoreSources || src.id.isEmpty()) {
            break;
        }
        if (src.sourceType == PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor) {
            encoded.append(QStringLiteral("monitor:") + src.id);
        } else if (src.sourceType == PhosphorShellApp::ScreenCastPortal::kSourceTypeWindow) {
            encoded.append(QStringLiteral("window:") + src.id);
        }
    }
    return encoded;
}

std::vector<PhosphorShellApp::ScreenCastPortal::SelectedSource>
decodeScreenCastSourcesFromRestore(const QStringList& encoded)
{
    std::vector<PhosphorShellApp::ScreenCastPortal::SelectedSource> out;
    const qsizetype count = std::min(encoded.size(), kScreenCastMaxEncodedRestoreSources);
    out.reserve(static_cast<std::size_t>(count));
    for (qsizetype i = 0; i < count; ++i) {
        const QString& entry = encoded.at(i);
        if (entry.startsWith(QLatin1String("monitor:"))) {
            const QString id = entry.mid(8);
            if (!id.isEmpty()) {
                out.push_back(PhosphorShellApp::ScreenCastPortal::SelectedSource{
                    PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, id});
            }
        } else if (entry.startsWith(QLatin1String("window:"))) {
            const QString id = entry.mid(7);
            if (!id.isEmpty()) {
                out.push_back(PhosphorShellApp::ScreenCastPortal::SelectedSource{
                    PhosphorShellApp::ScreenCastPortal::kSourceTypeWindow, id});
            }
        }
    }
    return out;
}

class PipeWireScreenCastStream final : public PhosphorShellApp::ScreenCastStream
{
public:
    PipeWireScreenCastStream(QString name, PhosphorShellApp::ScreenCastVideoFormat initialFormat,
                             QObject* parent = nullptr)
        : ScreenCastStream(parent)
        , m_name(std::move(name))
        , m_format(initialFormat)
        , m_alive(std::make_shared<std::atomic<bool>>(true))
    {
    }

    ~PipeWireScreenCastStream() override
    {
        stop();
    }

    bool start()
    {
        ensureScreenCastPipeWireInit();
        if (!m_format.isValid()) {
            return false;
        }

        m_loop = pw_thread_loop_new("lambent-screencast", nullptr);
        if (!m_loop) {
            return false;
        }

        pw_thread_loop_lock(m_loop);
        m_context = pw_context_new(pw_thread_loop_get_loop(m_loop), nullptr, 0);
        if (!m_context) {
            pw_thread_loop_unlock(m_loop);
            teardownLoopUnlocked();
            return false;
        }

        m_core = pw_context_connect(m_context, nullptr, 0);
        if (!m_core) {
            pw_context_destroy(m_context);
            m_context = nullptr;
            pw_thread_loop_unlock(m_loop);
            teardownLoopUnlocked();
            return false;
        }

        static constexpr struct pw_core_events kCoreEvents = []() constexpr {
            struct pw_core_events ev{};
            ev.version = PW_VERSION_CORE_EVENTS;
            ev.error = &PipeWireScreenCastStream::handleCoreError;
            return ev;
        }();
        pw_core_add_listener(m_core, &m_coreListener, &kCoreEvents, this);
        m_coreListenerActive = true;

        const QByteArray nameUtf8 = m_name.isEmpty() ? QByteArrayLiteral("lambent-screencast") : m_name.toUtf8();
        struct pw_properties* props =
            pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen",
                              PW_KEY_NODE_NAME, nameUtf8.constData(), nullptr);
        m_stream = pw_stream_new(m_core, nameUtf8.constData(), props);
        if (!m_stream) {
            teardownPipeWireLocked();
            pw_thread_loop_unlock(m_loop);
            teardownLoopUnlocked();
            return false;
        }

        static constexpr struct pw_stream_events kStreamEvents = []() constexpr {
            struct pw_stream_events ev{};
            ev.version = PW_VERSION_STREAM_EVENTS;
            ev.state_changed = &PipeWireScreenCastStream::handleStreamStateChanged;
            ev.param_changed = &PipeWireScreenCastStream::handleStreamParamChanged;
            return ev;
        }();
        pw_stream_add_listener(m_stream, &m_streamListener, &kStreamEvents, this);
        m_streamListenerActive = true;

        alignas(8) std::array<uint8_t, 1024> podBuf{};
        const struct spa_pod* formatPod =
            buildScreenCastEnumFormatPod(podBuf.data(), static_cast<uint32_t>(podBuf.size()), m_format);
        if (!formatPod) {
            teardownPipeWireLocked();
            pw_thread_loop_unlock(m_loop);
            teardownLoopUnlocked();
            return false;
        }
        const struct spa_pod* params[1] = {formatPod};
        const int rc = pw_stream_connect(
            m_stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
            static_cast<enum pw_stream_flags>(PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_MAP_BUFFERS), params, 1);
        if (rc < 0) {
            teardownPipeWireLocked();
            pw_thread_loop_unlock(m_loop);
            teardownLoopUnlocked();
            return false;
        }

        pw_thread_loop_unlock(m_loop);

        if (pw_thread_loop_start(m_loop) < 0) {
            pw_thread_loop_lock(m_loop);
            teardownPipeWireLocked();
            pw_thread_loop_unlock(m_loop);
            teardownLoopUnlocked();
            return false;
        }
        m_loopStarted = true;
        return true;
    }

    quint32 nodeId() const override
    {
        return m_nodeId.load(std::memory_order_acquire);
    }

    quint64 pipewireSerial() const override
    {
        return m_pipewireSerial.load(std::memory_order_acquire);
    }

    State state() const override
    {
        return m_state.load(std::memory_order_acquire);
    }

    void updateFormat(const PhosphorShellApp::ScreenCastVideoFormat& format) override
    {
        if (!format.isValid() || !m_loop) {
            return;
        }
        pw_thread_loop_lock(m_loop);
        m_format = format;
        if (m_stream) {
            alignas(8) std::array<uint8_t, 1024> podBuf{};
            const struct spa_pod* formatPod =
                buildScreenCastEnumFormatPod(podBuf.data(), static_cast<uint32_t>(podBuf.size()), m_format);
            if (formatPod) {
                const struct spa_pod* params[1] = {formatPod};
                pw_stream_update_params(m_stream, params, 1);
            }
        }
        pw_thread_loop_unlock(m_loop);
    }

    bool pushFrame(const PhosphorShellApp::ScreenCastFrameData& frame) override
    {
        const uint64_t minStride = static_cast<uint64_t>(frame.width) * 4u;
        if (!m_loop || !frame.data || frame.width == 0 || frame.height == 0
            || static_cast<uint64_t>(frame.stride) < minStride) {
            return false;
        }
        const std::optional<uint32_t> srcSpaFmtOpt = wlShmFormatToSpaVideoFormat(frame.wlShmFormat);
        if (!srcSpaFmtOpt.has_value()) {
            return false;
        }

        pw_thread_loop_lock(m_loop);
        if (!m_stream || m_state.load(std::memory_order_acquire) != State::Streaming || !m_formatNegotiated) {
            pw_thread_loop_unlock(m_loop);
            return false;
        }
        if (m_negotiatedVideo.size.width != frame.width || m_negotiatedVideo.size.height != frame.height) {
            pw_thread_loop_unlock(m_loop);
            return false;
        }

        struct pw_buffer* pwBuf = pw_stream_dequeue_buffer(m_stream);
        if (!pwBuf) {
            pw_thread_loop_unlock(m_loop);
            return false;
        }

        struct spa_buffer* spaBuf = pwBuf->buffer;
        if (!spaBuf || spaBuf->n_datas < 1 || !spaBuf->datas[0].data || !spaBuf->datas[0].chunk) {
            pw_stream_return_buffer(m_stream, pwBuf);
            pw_thread_loop_unlock(m_loop);
            return false;
        }

        const uint64_t rowBytes64 = minStride;
        const uint64_t totalBytes64 = rowBytes64 * static_cast<uint64_t>(frame.height);
        if (totalBytes64 == 0 || totalBytes64 > spaBuf->datas[0].maxsize
            || rowBytes64 > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
            pw_stream_return_buffer(m_stream, pwBuf);
            pw_thread_loop_unlock(m_loop);
            return false;
        }

        auto* dst = static_cast<uint8_t*>(spaBuf->datas[0].data);
        const std::size_t rowBytes = static_cast<std::size_t>(rowBytes64);
        const uint32_t srcSpaFmt = *srcSpaFmtOpt;
        const bool swapRB = spaVideoFormatNeedsRedBlueSwap(srcSpaFmt, m_negotiatedVideo.format);
        const bool forceOpaqueAlpha =
            isOpaqueSpaVideoFormat(srcSpaFmt) && hasAlphaSpaVideoFormat(m_negotiatedVideo.format);

        for (uint32_t y = 0; y < frame.height; ++y) {
            const uint8_t* srcRow = frame.data + static_cast<std::size_t>(y) * frame.stride;
            uint8_t* dstRow = dst + static_cast<std::size_t>(y) * rowBytes;
            if (!swapRB && !forceOpaqueAlpha) {
                std::memcpy(dstRow, srcRow, rowBytes);
            } else {
                for (uint32_t x = 0; x < frame.width; ++x) {
                    const std::size_t idx = static_cast<std::size_t>(x) * 4u;
                    dstRow[idx + 0] = swapRB ? srcRow[idx + 2] : srcRow[idx + 0];
                    dstRow[idx + 1] = srcRow[idx + 1];
                    dstRow[idx + 2] = swapRB ? srcRow[idx + 0] : srcRow[idx + 2];
                    dstRow[idx + 3] = forceOpaqueAlpha ? 0xFFu : srcRow[idx + 3];
                }
            }
        }

        spaBuf->datas[0].chunk->offset = 0;
        spaBuf->datas[0].chunk->stride = static_cast<int32_t>(rowBytes);
        spaBuf->datas[0].chunk->size = static_cast<uint32_t>(totalBytes64);
        spaBuf->datas[0].chunk->flags = SPA_CHUNK_FLAG_NONE;

        if (auto* header = static_cast<struct spa_meta_header*>(
                spa_buffer_find_meta_data(spaBuf, SPA_META_Header, sizeof(struct spa_meta_header)))) {
            header->flags = 0;
            header->offset = 0;
            header->pts = frame.ptsNs;
            header->dts_offset = 0;
            header->seq = ++m_frameSeq;
        }

        if (auto* videoTransform = static_cast<struct spa_meta_videotransform*>(
                spa_buffer_find_meta_data(spaBuf, SPA_META_VideoTransform, sizeof(struct spa_meta_videotransform)))) {
            videoTransform->transform = bufferTransformToSpaVideoTransform(frame.transform);
        }

        pw_stream_queue_buffer(m_stream, pwBuf);
        if (pw_stream_is_driving(m_stream)) {
            pw_stream_trigger_process(m_stream);
        }
        pw_thread_loop_unlock(m_loop);
        return true;
    }

    void stop() override
    {
        m_alive->store(false, std::memory_order_release);
        if (!m_loop) {
            return;
        }
        pw_thread_loop_lock(m_loop);
        teardownPipeWireLocked();
        pw_thread_loop_unlock(m_loop);

        if (m_loopStarted) {
            pw_thread_loop_stop(m_loop);
            m_loopStarted = false;
        }
        teardownLoopUnlocked();
    }

private:
    void teardownPipeWireLocked()
    {
        if (m_streamListenerActive) {
            spa_hook_remove(&m_streamListener);
            m_streamListenerActive = false;
        }
        if (m_stream) {
            pw_stream_destroy(m_stream);
            m_stream = nullptr;
        }
        if (m_coreListenerActive) {
            spa_hook_remove(&m_coreListener);
            m_coreListenerActive = false;
        }
        if (m_core) {
            pw_core_disconnect(m_core);
            m_core = nullptr;
        }
        if (m_context) {
            pw_context_destroy(m_context);
            m_context = nullptr;
        }
        m_formatNegotiated = false;
    }

    void teardownLoopUnlocked()
    {
        if (m_loop) {
            pw_thread_loop_destroy(m_loop);
            m_loop = nullptr;
        }
    }

    static void handleCoreError(void* data, uint32_t id, int /*seq*/, int res, const char* message)
    {
        auto* self = static_cast<PipeWireScreenCastStream*>(data);
        if (!self || !self->m_alive->load(std::memory_order_acquire)) {
            return;
        }
        if (id != PW_ID_CORE) {
            return;
        }
        const QString errText = message
            ? QStringLiteral("PipeWire core error (%1): %2").arg(res).arg(QString::fromUtf8(message))
            : QStringLiteral("PipeWire core error (%1)").arg(res);
        self->m_state.store(State::Error, std::memory_order_release);
        const std::shared_ptr<std::atomic<bool>> alive = self->m_alive;
        const QPointer<PipeWireScreenCastStream> guard(self);
        QMetaObject::invokeMethod(
            self,
            [alive, guard, errText]() {
                if (!alive->load(std::memory_order_acquire) || !guard) {
                    return;
                }
                Q_EMIT guard->stateChanged(State::Error);
                if (alive->load(std::memory_order_acquire) && guard) {
                    Q_EMIT guard->errorOccurred(errText);
                }
            },
            Qt::QueuedConnection);
    }

    static void handleStreamStateChanged(void* data, enum pw_stream_state /*oldState*/, enum pw_stream_state newState,
                                         const char* error)
    {
        auto* self = static_cast<PipeWireScreenCastStream*>(data);
        if (!self || !self->m_alive->load(std::memory_order_acquire)) {
            return;
        }

        State mapped = State::Connecting;
        switch (newState) {
        case PW_STREAM_STATE_STREAMING:
            mapped = State::Streaming;
            break;
        case PW_STREAM_STATE_PAUSED:
            mapped = State::Paused;
            break;
        case PW_STREAM_STATE_ERROR:
            mapped = State::Error;
            break;
        case PW_STREAM_STATE_UNCONNECTED:
            mapped = (self->m_nodeId.load(std::memory_order_acquire) > 0u) ? State::Paused : State::Connecting;
            break;
        case PW_STREAM_STATE_CONNECTING:
            mapped = State::Connecting;
            break;
        }

        self->m_state.store(mapped, std::memory_order_release);

        quint32 announcedNodeId = 0u;
        if ((newState == PW_STREAM_STATE_PAUSED || newState == PW_STREAM_STATE_STREAMING) && self->m_stream) {
            const uint32_t rawId = pw_stream_get_node_id(self->m_stream);
            if (rawId != PW_ID_ANY && rawId != 0u) {
                uint64_t serial = 0u;
                if (const struct pw_properties* props = pw_stream_get_properties(self->m_stream)) {
                    if (pw_properties_fetch_uint64(props, PW_KEY_OBJECT_SERIAL, &serial) != 0) {
                        serial = 0u;
                    }
                }
                if (serial > 0u) {
                    self->m_pipewireSerial.store(serial, std::memory_order_release);
                }
                quint32 expected = 0u;
                if (self->m_nodeId.compare_exchange_strong(expected, rawId, std::memory_order_acq_rel)) {
                    announcedNodeId = rawId;
                }
            }
        }

        const QString errText = (newState == PW_STREAM_STATE_ERROR)
            ? (error ? QString::fromUtf8(error) : QStringLiteral("PipeWire stream error"))
            : QString();

        const std::shared_ptr<std::atomic<bool>> alive = self->m_alive;
        const QPointer<PipeWireScreenCastStream> guard(self);
        QMetaObject::invokeMethod(
            self,
            [alive, guard, announcedNodeId, mapped, errText]() {
                if (!alive->load(std::memory_order_acquire) || !guard) {
                    return;
                }
                if (announcedNodeId > 0u) {
                    Q_EMIT guard->nodeIdReady(announcedNodeId);
                }
                if (!alive->load(std::memory_order_acquire) || !guard) {
                    return;
                }
                Q_EMIT guard->stateChanged(mapped);
                if (mapped == State::Error && alive->load(std::memory_order_acquire) && guard) {
                    Q_EMIT guard->errorOccurred(errText);
                }
            },
            Qt::QueuedConnection);
    }

    static void handleStreamParamChanged(void* data, uint32_t id, const struct spa_pod* param)
    {
        auto* self = static_cast<PipeWireScreenCastStream*>(data);
        if (!self || !self->m_alive->load(std::memory_order_acquire) || !self->m_stream || id != SPA_PARAM_Format) {
            return;
        }
        if (!param) {
            self->m_formatNegotiated = false;
            self->m_negotiatedVideo = {};
            return;
        }

        struct spa_video_info info{};
        if (spa_format_video_parse(param, &info) < 0 || info.media_subtype != SPA_MEDIA_SUBTYPE_raw) {
            return;
        }
        const struct spa_video_info_raw& parsed = info.info.raw;
        if (!isSupportedSpaVideoFormat(parsed.format) || parsed.size.width == 0 || parsed.size.height == 0) {
            return;
        }
        const uint64_t stride64 = static_cast<uint64_t>(parsed.size.width) * 4u;
        const uint64_t byteSize64 = stride64 * static_cast<uint64_t>(parsed.size.height);
        if (stride64 > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())
            || byteSize64 > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
            return;
        }

        self->m_negotiatedVideo = parsed;
        self->m_formatNegotiated = true;

        alignas(8) std::array<uint8_t, 512> buffersPodBuf{};
        alignas(8) std::array<uint8_t, 256> metaHeaderPodBuf{};
        alignas(8) std::array<uint8_t, 256> metaTransformPodBuf{};
        const struct spa_pod* buffersPod =
            buildScreenCastBuffersPod(buffersPodBuf.data(), static_cast<uint32_t>(buffersPodBuf.size()),
                                      static_cast<int32_t>(byteSize64), static_cast<int32_t>(stride64));
        const struct spa_pod* metaHeaderPod =
            buildScreenCastMetaPod(metaHeaderPodBuf.data(), static_cast<uint32_t>(metaHeaderPodBuf.size()),
                                   SPA_META_Header, static_cast<int32_t>(sizeof(struct spa_meta_header)));
        const struct spa_pod* metaTransformPod = buildScreenCastMetaPod(
            metaTransformPodBuf.data(), static_cast<uint32_t>(metaTransformPodBuf.size()), SPA_META_VideoTransform,
            static_cast<int32_t>(sizeof(struct spa_meta_videotransform)));
        if (!buffersPod || !metaHeaderPod || !metaTransformPod) {
            return;
        }
        const struct spa_pod* params[3] = {buffersPod, metaHeaderPod, metaTransformPod};
        pw_stream_update_params(self->m_stream, params, 3);
    }

    QString m_name;
    PhosphorShellApp::ScreenCastVideoFormat m_format;
    std::shared_ptr<std::atomic<bool>> m_alive;

    struct pw_thread_loop* m_loop = nullptr;
    struct pw_context* m_context = nullptr;
    struct pw_core* m_core = nullptr;
    struct spa_hook m_coreListener{};
    bool m_coreListenerActive = false;
    struct pw_stream* m_stream = nullptr;
    struct spa_hook m_streamListener{};
    bool m_streamListenerActive = false;
    bool m_loopStarted = false;

    struct spa_video_info_raw m_negotiatedVideo{};
    bool m_formatNegotiated = false;
    uint64_t m_frameSeq = 0;

    std::atomic<quint32> m_nodeId{0u};
    std::atomic<quint64> m_pipewireSerial{0u};
    std::atomic<State> m_state{State::Connecting};
};

class PipeWireScreenCastBackend final : public PhosphorShellApp::ScreenCastStreamBackend
{
public:
    std::unique_ptr<PhosphorShellApp::ScreenCastStream>
    createStream(const QString& name, const PhosphorShellApp::ScreenCastVideoFormat& initialFormat,
                 QObject* parent = nullptr) override
    {
        auto stream = std::make_unique<PipeWireScreenCastStream>(name, initialFormat, parent);
        if (!stream->start()) {
            return nullptr;
        }
        return stream;
    }
};

} // namespace

namespace PhosphorShellApp {

QDBusArgument& operator<<(QDBusArgument& argument, const PortalPoint& point)
{
    argument.beginStructure();
    argument << point.x << point.y;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalPoint& point)
{
    argument.beginStructure();
    argument >> point.x >> point.y;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const ScreenCastStreamInfo& info)
{
    argument.beginStructure();
    argument << info.nodeId << info.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, ScreenCastStreamInfo& info)
{
    argument.beginStructure();
    argument >> info.nodeId >> info.properties;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const PortalRestoreData& restoreData)
{
    argument.beginStructure();
    argument << restoreData.vendor << restoreData.version << restoreData.data;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalRestoreData& restoreData)
{
    argument.beginStructure();
    argument >> restoreData.vendor >> restoreData.version >> restoreData.data;
    argument.endStructure();
    return argument;
}

class ScreenCastPortal::DesktopVirtualObject final : public QDBusVirtualObject
{
public:
    explicit DesktopVirtualObject(ScreenCastPortal* owner)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return screenCastInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        return m_owner && m_owner->handleDesktopMessage(message);
    }

private:
    QPointer<ScreenCastPortal> m_owner;
};

class ScreenCastPortal::RequestVirtualObject final : public QDBusVirtualObject
{
public:
    RequestVirtualObject(ScreenCastPortal* owner, QString handlePath)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_handlePath(std::move(handlePath))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return screenCastRequestInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        const QString iface = message.interface();
        if ((iface.isEmpty() || iface == QLatin1String(kRequestInterface))
            && message.member() == QLatin1String("Close")) {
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
    QPointer<ScreenCastPortal> m_owner;
    QString m_handlePath;
};

class ScreenCastPortal::SessionVirtualObject final : public QDBusVirtualObject
{
public:
    SessionVirtualObject(ScreenCastPortal* owner, QString sessionHandle)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_sessionHandle(std::move(sessionHandle))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return screenCastSessionInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        if (!m_owner) {
            return false;
        }
        const QString iface = message.interface();
        const QString member = message.member();

        if ((iface.isEmpty() || iface == QLatin1String(kSessionInterface)) && member == QLatin1String("Close")) {
            const QString sessionHandle = m_sessionHandle;
            m_owner->handleSessionClose(sessionHandle, message);
            return true;
        }

        if (iface == QLatin1String(kPropertiesInterface)) {
            const QVariantList args = message.arguments();
            if (member == QLatin1String("Get")) {
                if (args.size() != 2 || args.at(0).metaType().id() != QMetaType::QString
                    || args.at(1).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.Get arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                const QString propName = args.at(1).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                if (propName != QLatin1String("version")) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                    return true;
                }
                QDBusMessage reply = message.createReply();
                reply << QVariant::fromValue(QDBusVariant(kSessionVersion));
                connection.send(reply);
                return true;
            }
            if (member == QLatin1String("GetAll")) {
                if (args.size() != 1 || args.at(0).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.GetAll arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                QDBusMessage reply = message.createReply();
                reply << QVariantMap{{QStringLiteral("version"), kSessionVersion}};
                connection.send(reply);
                return true;
            }
            if (member == QLatin1String("Set")) {
                if (args.size() != 3 || args.at(0).metaType().id() != QMetaType::QString
                    || args.at(1).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.Set arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                const QString propName = args.at(1).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                if (propName != QLatin1String("version")) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                    return true;
                }
                connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                         QStringLiteral("Session properties are read-only")));
                return true;
            }
        }
        return false;
    }

private:
    QPointer<ScreenCastPortal> m_owner;
    QString m_sessionHandle;
};

ScreenCastPortal::StartSyncState::~StartSyncState()
{
    if (callback) {
        wl_proxy_set_user_data(reinterpret_cast<struct wl_proxy*>(callback), nullptr);
        wl_callback_destroy(callback);
        callback = nullptr;
    }
}

QRect ScreenCastPortal::BoundOutput::logicalRect() const noexcept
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

void ScreenCastPortal::registerDBusTypes()
{
    static std::once_flag once;
    std::call_once(once, []() {
        qDBusRegisterMetaType<PortalPoint>();
        qDBusRegisterMetaType<ScreenCastStreamInfo>();
        qDBusRegisterMetaType<ScreenCastStreamList>();
        qDBusRegisterMetaType<PortalRestoreData>();
        qRegisterMetaType<ScreenCastStream::State>();
    });
}

QString ScreenCastPortal::mappingIdForSource(quint32 sourceType, const QString& sourceId)
{
    if (sourceId.isEmpty()) {
        return {};
    }
    if (sourceType == kSourceTypeMonitor) {
        return QStringLiteral("monitor:") + sourceId;
    }
    if (sourceType == kSourceTypeWindow) {
        return QStringLiteral("window:") + sourceId;
    }
    return {};
}

std::unique_ptr<ScreenCastStreamBackend> ScreenCastPortal::createPipeWireStreamBackend()
{
    return std::make_unique<PipeWireScreenCastBackend>();
}

ScreenCastPortal::ScreenCastPortal(QObject* parent)
    : ScreenCastPortal(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), parent)
{
}

ScreenCastPortal::ScreenCastPortal(QDBusConnection connection, QString serviceName, QObject* parent)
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
                     &ScreenCastPortal::handlePeerDisconnected);

    if (QCoreApplication* app = QCoreApplication::instance()) {
        QObject::connect(app, &QCoreApplication::aboutToQuit, this, [this]() {
            m_quitting = true;
            closeAllSessions(true, true, false);
            teardownWayland();
        });
    }
}

ScreenCastPortal::~ScreenCastPortal()
{
    m_quitting = true;
    closeAllSessions(true, true, false);
    teardownWayland();
    unregisterPortalInternal(false);
}

QString ScreenCastPortal::desktopIntrospectionXml()
{
    return screenCastInterfaceXml();
}

QVariantMap ScreenCastPortal::desktopProperties()
{
    return QVariantMap{
        {QStringLiteral("AvailableSourceTypes"), kAvailableSourceTypes},
        {QStringLiteral("AvailableCursorModes"), kAvailableCursorModes},
        {QStringLiteral("version"), kScreenCastVersion},
    };
}

bool ScreenCastPortal::registerPortal()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcScreenCastPortal) << "D-Bus connection is not open. ScreenCast portal stays inert.";
        return false;
    }
    m_serviceWatcher.setConnection(m_connection);
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcScreenCastPortal) << "Could not register D-Bus service" << m_serviceName
                                      << m_connection.lastError().message();
        return false;
    }
    m_desktopObject = std::make_unique<DesktopVirtualObject>(this);
    if (!m_connection.registerVirtualObject(QString::fromLatin1(kDesktopObjectPath), m_desktopObject.get(),
                                            QDBusConnection::SingleNode)) {
        qCWarning(lcScreenCastPortal) << "Could not register D-Bus object" << kDesktopObjectPath
                                      << m_connection.lastError().message();
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        return false;
    }
    m_ownsDesktopRegistration = true;
    m_registered = true;
    ensureWaylandInitialized();
    Q_EMIT registeredChanged();
    return true;
}

void ScreenCastPortal::unregisterPortal()
{
    const QPointer<ScreenCastPortal> guard(this);
    closeAllSessions(true, false, true);
    if (guard) {
        unregisterPortalInternal(true);
    }
}

void ScreenCastPortal::setExternallyRegistered(bool registered)
{
    if (m_ownsDesktopRegistration || m_registered == registered) {
        return;
    }
    const QPointer<ScreenCastPortal> guard(this);
    m_registered = registered;
    if (registered) {
        if (m_connection.isConnected()) {
            m_serviceWatcher.setConnection(m_connection);
        }
        ensureWaylandInitialized();
    } else {
        closeAllSessions(true, false, true);
    }
    if (guard) {
        Q_EMIT registeredChanged();
    }
}

void ScreenCastPortal::unregisterPortalInternal(bool emitSignals)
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

void ScreenCastPortal::abortAll()
{
    closeAllSessions(true, false, true);
}

void ScreenCastPortal::setStartTimeoutMs(int timeoutMs)
{
    m_startTimeoutMs = std::clamp(timeoutMs, 10, 60000);
}

void ScreenCastPortal::setFrameIntervalMs(int intervalMs)
{
    m_frameIntervalMs = std::clamp(intervalMs, 0, 1000);
}

void ScreenCastPortal::setStreamBackend(std::unique_ptr<ScreenCastStreamBackend> backend)
{
    m_streamBackend = std::move(backend);
}

void ScreenCastPortal::setSourcePicker(SourcePickerHandler handler)
{
    m_sourcePicker = std::move(handler);
}

void ScreenCastPortal::setWaylandDisplay(struct wl_display* display)
{
    if ((m_useQtDisplay && display == nullptr) || (!m_useQtDisplay && m_explicitDisplay == display)) {
        return;
    }
    const QPointer<ScreenCastPortal> guard(this);
    closeAllSessions(true, false, true);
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

void ScreenCastPortal::ensureWaylandInitialized()
{
    if (m_waylandInitialized || m_quitting || QCoreApplication::closingDown()) {
        return;
    }
    if (m_useQtDisplay) {
        if (m_compositorLost || !screenCastIsRunningOnWayland()) {
            return;
        }
        const QPointer<ScreenCastPortal> guard(this);
        const PhosphorWayland::CompositorLostCookie cookie = PhosphorWayland::addCompositorLostCallback([this]() {
            handleCompositorLost();
        });
        if (!guard || m_compositorLost || m_quitting || QCoreApplication::closingDown()) {
            if (cookie != 0) {
                PhosphorWayland::removeCompositorLostCallback(cookie);
            }
            return;
        }
        m_compositorLostCookie = cookie;
        m_waylandInitialized = true;
        m_waylandSynced = false;
        m_sourceManager = std::make_unique<PhosphorWayland::ExtImageCaptureSourceManager>(this);
        m_captureManager = std::make_unique<PhosphorWayland::ExtImageCopyCaptureManager>(this);
        m_toplevelList = std::make_unique<PhosphorWayland::ExtForeignToplevelList>(this);
        beginInitialWaylandSync(/*remainingRounds=*/2);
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

bool ScreenCastPortal::canCapture() const
{
    return m_waylandInitialized && m_sourceManager && m_captureManager && m_captureManager->isAvailable()
        && m_captureManager->hasShm();
}

ScreenCastStreamBackend* ScreenCastPortal::ensureStreamBackend()
{
    if (!m_streamBackend) {
        m_streamBackend = createPipeWireStreamBackend();
    }
    return m_streamBackend.get();
}

bool ScreenCastPortal::handleDesktopMessage(const QDBusMessage& message)
{
    const QString iface = message.interface();
    if (iface == QLatin1String(kPropertiesInterface)) {
        return handlePropertiesCall(message);
    }
    if (iface != QLatin1String(kScreenCastInterface) && !iface.isEmpty()) {
        return false;
    }

    const QString member = message.member();
    if (member == QLatin1String("CreateSession")) {
        return handleCreateSessionCall(message);
    }
    if (member == QLatin1String("SelectSources")) {
        return handleSelectSourcesCall(message);
    }
    if (member == QLatin1String("Start")) {
        return handleStartCall(message);
    }
    return false;
}

bool ScreenCastPortal::handlePropertiesCall(const QDBusMessage& message)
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
        if (targetIface == QLatin1String(kScreenCastInterface)) {
            if (!props.contains(propName)) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown ScreenCast property")));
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
        if (targetIface == QLatin1String(kScreenCastInterface)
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
        if (targetIface == QLatin1String(kScreenCastInterface)) {
            if (!props.contains(propName)) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown ScreenCast property")));
                return true;
            }
            m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                       QStringLiteral("ScreenCast properties are read-only")));
            return true;
        }
        if (targetIface.isEmpty()) {
            if (props.contains(propName)) {
                m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                           QStringLiteral("ScreenCast properties are read-only")));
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

bool ScreenCastPortal::handleCreateSessionCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 4) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 4 arguments for CreateSession")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(2).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for CreateSession")));
        return true;
    }

    QVariantMap options;
    if (!demarshalScreenCastOptions(args.at(3), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    const QString appId = args.at(2).toString();
    if (!isValidScreenCastObjectPath(handlePath) || !isValidScreenCastObjectPath(sessionHandle)
        || handlePath == sessionHandle || hasObjectPathInUse(handlePath) || hasObjectPathInUse(sessionHandle)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate session handle")));
        return true;
    }

    if (m_sessions.size() >= kMaxSessions) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many active screen cast sessions")));
        return true;
    }

    if (m_quitting || QCoreApplication::closingDown()) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto sessionObj = std::make_unique<SessionVirtualObject>(this, sessionHandle);
    if (!m_connection.registerVirtualObject(sessionHandle, sessionObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register session handle")));
        return true;
    }
    sessionObj->setParent(this);

    auto entry = std::make_unique<SessionEntry>();
    entry->id = m_nextSessionId++;
    entry->sessionHandle = sessionHandle;
    entry->sessionId = QStringLiteral("lambent-screencast-%1").arg(entry->id);
    entry->ownerService = message.service();
    entry->appId = appId;
    entry->state = SessionState::Created;
    entry->sessionObject = sessionObj.release();

    const QString ownerService = entry->ownerService;
    const QString sessionIdStr = entry->sessionId;
    m_sessions.push_back(std::move(entry));
    watchPeer(ownerService);

    sendPortalReply(message, 0u, QVariantMap{{QStringLiteral("session_id"), sessionIdStr}});
    Q_EMIT sessionCountChanged();
    return true;
}

bool ScreenCastPortal::handleSelectSourcesCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 4) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 4 arguments for SelectSources")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(2).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for SelectSources")));
        return true;
    }

    QVariantMap options;
    if (!demarshalScreenCastOptions(args.at(3), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    if (!isValidScreenCastObjectPath(handlePath) || !isValidScreenCastObjectPath(sessionHandle)
        || handlePath == sessionHandle || hasObjectPathInUse(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate request handle")));
        return true;
    }

    SessionEntry* session = findSessionByHandle(sessionHandle);
    if (!session) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Unknown screen cast session handle")));
        return true;
    }
    if (message.service() != session->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }
    if (session->state != SessionState::Created && session->state != SessionState::SourcesSelected) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Session has already been started")));
        return true;
    }

    quint32 types = kSourceTypeMonitor;
    if (options.contains(QStringLiteral("types"))) {
        const QVariant raw = options.value(QStringLiteral("types"));
        if (raw.metaType().id() != QMetaType::UInt) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Option 'types' must be uint32")));
            return true;
        }
        const quint32 requested = raw.toUInt();
        types = requested & kAvailableSourceTypes;
        if (types == 0u) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("No supported source types requested")));
            return true;
        }
    }

    bool multiple = false;
    if (options.contains(QStringLiteral("multiple"))) {
        const QVariant raw = options.value(QStringLiteral("multiple"));
        if (raw.metaType().id() != QMetaType::Bool) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Option 'multiple' must be boolean")));
            return true;
        }
        multiple = raw.toBool();
    }

    quint32 cursorMode = kCursorModeHidden;
    if (options.contains(QStringLiteral("cursor_mode"))) {
        const QVariant raw = options.value(QStringLiteral("cursor_mode"));
        if (raw.metaType().id() != QMetaType::UInt) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("Option 'cursor_mode' must be uint32")));
            return true;
        }
        const quint32 requested = raw.toUInt();
        if (requested != kCursorModeHidden && requested != kCursorModeEmbedded) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Unsupported cursor_mode value")));
            return true;
        }
        cursorMode = requested;
    }

    quint32 persistMode = kPersistModeNone;
    if (options.contains(QStringLiteral("persist_mode"))) {
        const QVariant raw = options.value(QStringLiteral("persist_mode"));
        if (raw.metaType().id() != QMetaType::UInt) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("Option 'persist_mode' must be uint32")));
            return true;
        }
        const quint32 requested = raw.toUInt();
        if (requested > kPersistModeExplicit) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid persist_mode value")));
            return true;
        }
        persistMode = requested;
    }

    QString restoreToken;
    std::vector<SelectedSource> restoredSourcesFromData;
    if (options.contains(QStringLiteral("restore_token"))) {
        const QVariant raw = options.value(QStringLiteral("restore_token"));
        if (raw.metaType().id() != QMetaType::QString) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("Option 'restore_token' must be string")));
            return true;
        }
        restoreToken = raw.toString();
    }
    if (options.contains(QStringLiteral("restore_data"))) {
        PortalRestoreData parsed;
        if (demarshalScreenCastRestoreData(options.value(QStringLiteral("restore_data")), &parsed)
            && parsed.vendor == QLatin1String(kScreenCastRestoreVendor)
            && parsed.version == kScreenCastRestoreVersion) {
            const QVariant inner = parsed.data.variant();
            QVariantMap restoreMap;
            if (demarshalScreenCastOptions(inner, &restoreMap)) {
                const QString storedAppId = restoreMap.value(QStringLiteral("app_id")).toString();
                if (storedAppId == session->appId) {
                    const QVariant rawSources = restoreMap.value(QStringLiteral("sources"));
                    if (rawSources.metaType().id() == QMetaType::QStringList) {
                        restoredSourcesFromData = decodeScreenCastSourcesFromRestore(rawSources.toStringList());
                    }
                    if (restoreToken.isEmpty()
                        && restoreMap.value(QStringLiteral("token")).metaType().id() == QMetaType::QString) {
                        restoreToken = restoreMap.value(QStringLiteral("token")).toString();
                    }
                }
            } else if (restoreToken.isEmpty() && inner.metaType().id() == QMetaType::QString) {
                restoreToken = inner.toString();
            }
        }
    }

    session->allowedTypes = types;
    session->multiple = multiple;
    session->cursorMode = cursorMode;
    session->persistMode = persistMode;
    session->restoreToken = restoreToken;
    session->restoredSourcesFromData = std::move(restoredSourcesFromData);
    session->state = SessionState::SourcesSelected;

    sendPortalReply(message, 0u);
    return true;
}

bool ScreenCastPortal::handleStartCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 5) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Expected 5 arguments for Start")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(2).metaType().id() != QMetaType::QString || args.at(3).metaType().id() != QMetaType::QString) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid argument types for Start")));
        return true;
    }

    QVariantMap options;
    if (!demarshalScreenCastOptions(args.at(4), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    const QString appId = args.at(2).toString();
    const QString parentWindow = args.at(3).toString();
    if (!isValidScreenCastObjectPath(handlePath) || !isValidScreenCastObjectPath(sessionHandle)
        || handlePath == sessionHandle || hasObjectPathInUse(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate request handle")));
        return true;
    }

    SessionEntry* session = findSessionByHandle(sessionHandle);
    if (!session) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Unknown screen cast session handle")));
        return true;
    }
    if (message.service() != session->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }
    if (session->state != SessionState::Created && session->state != SessionState::SourcesSelected) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Session is already starting or active")));
        return true;
    }

    if (m_quitting || QCoreApplication::closingDown()) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        sendPortalReply(message, 2u);
        return true;
    }
    reqObj->setParent(this);

    const quint64 sessionId = session->id;
    const quint64 startGen = ++session->startGeneration;
    session->state = SessionState::Starting;
    if (session->appId.isEmpty() && !appId.isEmpty()) {
        session->appId = appId;
    }
    session->parentWindow = parentWindow;
    session->startHandlePath = handlePath;
    session->startMessage = message;
    session->startMessage.setDelayedReply(true);
    session->startRequestObject = reqObj.release();
    session->startTimeoutTimer = std::make_unique<QTimer>(this);
    session->startTimeoutTimer->setSingleShot(true);
    QObject::connect(session->startTimeoutTimer.get(), &QTimer::timeout, this, [this, sessionId, startGen]() {
        SessionEntry* live = findSessionById(sessionId);
        if (!live || live->state != SessionState::Starting || live->startGeneration != startGen) {
            return;
        }
        finishPendingStart(sessionId, 2u, {});
    });

    const QPointer<ScreenCastPortal> guard(this);
    ensureWaylandInitialized();
    if (!guard) {
        return true;
    }

    session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Starting || session->startGeneration != startGen) {
        return true;
    }

    if (m_waylandInitialized && !m_waylandSynced && activeWaylandDisplay() != nullptr) {
        // Initial Wayland global advertisements and toplevel/output state have not
        // yet completed their sync rounds; wait asynchronously without blocking.
        beginAsyncWaylandSyncForStart(sessionId, startGen, /*remainingRounds=*/2);
        return true;
    }

    continueStartAfterWaylandReady(sessionId, startGen);
    return true;
}

void ScreenCastPortal::beginInitialWaylandSync(int remainingRounds)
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

    auto syncState = std::make_unique<StartSyncState>();
    syncState->owner = this;
    syncState->remainingRounds = remainingRounds;
    syncState->callback = cb;

    static constexpr struct wl_callback_listener kInitSyncListener = {
        .done =
            [](void* data, struct wl_callback* callback, uint32_t) {
                auto* state = static_cast<StartSyncState*>(data);
                if (!state) {
                    wl_callback_destroy(callback);
                    return;
                }
                state->callback = nullptr;
                wl_callback_destroy(callback);

                const QPointer<ScreenCastPortal> owner = state->owner;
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

struct wl_display* ScreenCastPortal::activeWaylandDisplay() const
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

void ScreenCastPortal::beginAsyncWaylandSyncForStart(quint64 sessionId, quint64 startGen, int remainingRounds)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Starting || session->startGeneration != startGen) {
        return;
    }
    struct wl_display* display = activeWaylandDisplay();
    if (!display || wl_display_get_error(display) != 0 || remainingRounds <= 0) {
        continueStartAfterWaylandReady(sessionId, startGen);
        return;
    }

    struct wl_callback* cb = wl_display_sync(display);
    if (!cb) {
        continueStartAfterWaylandReady(sessionId, startGen);
        return;
    }

    auto syncState = std::make_unique<StartSyncState>();
    syncState->owner = this;
    syncState->sessionId = sessionId;
    syncState->startGeneration = startGen;
    syncState->remainingRounds = remainingRounds;
    syncState->callback = cb;

    static constexpr struct wl_callback_listener kSyncListener = {
        .done =
            [](void* data, struct wl_callback* callback, uint32_t) {
                auto* state = static_cast<StartSyncState*>(data);
                if (!state) {
                    wl_callback_destroy(callback);
                    return;
                }
                state->callback = nullptr;
                wl_callback_destroy(callback);

                const QPointer<ScreenCastPortal> owner = state->owner;
                const quint64 sid = state->sessionId;
                const quint64 gen = state->startGeneration;
                const int nextRounds = state->remainingRounds - 1;
                if (!owner) {
                    return;
                }
                SessionEntry* live = owner->findSessionById(sid);
                if (!live || live->state != SessionState::Starting || live->startGeneration != gen) {
                    return;
                }
                live->startSync.reset();
                if (nextRounds > 0) {
                    owner->beginAsyncWaylandSyncForStart(sid, gen, nextRounds);
                } else {
                    owner->continueStartAfterWaylandReady(sid, gen);
                }
            },
    };
    wl_callback_add_listener(cb, &kSyncListener, syncState.get());
    session->startSync = std::move(syncState);
    if (session->startTimeoutTimer && !session->startTimeoutTimer->isActive()) {
        session->startTimeoutTimer->start(m_startTimeoutMs);
    }
    wl_display_flush(display);
}

void ScreenCastPortal::continueStartAfterWaylandReady(quint64 sessionId, quint64 startGen)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Starting || session->startGeneration != startGen) {
        return;
    }
    if (session->startTimeoutTimer) {
        session->startTimeoutTimer->stop();
    }

    if (!canCapture()) {
        finishPendingStart(sessionId, 2u, {});
        return;
    }

    const std::vector<AvailableSource> candidates = collectAvailableSources(session->allowedTypes);
    if (candidates.empty()) {
        finishPendingStart(sessionId, 2u, {});
        return;
    }

    if (!session->restoredSourcesFromData.empty()) {
        const std::vector<SelectedSource> restored = matchSelectedSources(
            session->restoredSourcesFromData, session->allowedTypes, session->multiple, candidates);
        if (!restored.empty()) {
            beginSessionStreams(sessionId, restored);
            return;
        }
    }

    if (!session->restoreToken.isEmpty()) {
        const std::vector<SelectedSource> restored = resolveRestoredSources(
            session->appId, session->restoreToken, session->allowedTypes, session->multiple, candidates);
        if (!restored.empty()) {
            beginSessionStreams(sessionId, restored);
            return;
        }
    }

    if (m_sourcePicker) {
        const QPointer<ScreenCastPortal> guard(this);
        const SourcePickRequest pickReq{
            .handlePath = session->startHandlePath,
            .sessionHandle = session->sessionHandle,
            .appId = session->appId,
            .parentWindow = session->parentWindow,
            .allowedTypes = session->allowedTypes,
            .multiple = session->multiple,
            .cursorMode = session->cursorMode,
            .persistMode = session->persistMode,
            .restoreToken = session->restoreToken,
            .candidates = candidates,
        };
        auto cancelFn = m_sourcePicker(
            pickReq, [guard, sessionId, startGen](quint32 responseCode, const std::vector<SelectedSource>& selected) {
                if (!guard) {
                    return;
                }
                SessionEntry* live = guard->findSessionById(sessionId);
                if (!live || live->state != SessionState::Starting || live->startGeneration != startGen
                    || !live->streams.empty()) {
                    return;
                }
                live->pickerCancel = {};
                if (responseCode != 0u) {
                    const quint32 normalized = (responseCode == 1u) ? 1u : 2u;
                    guard->finishPendingStart(sessionId, normalized, {});
                    return;
                }
                if (selected.empty()) {
                    guard->finishPendingStart(sessionId, 2u, {});
                    return;
                }
                guard->beginSessionStreams(sessionId, selected);
            });
        if (guard) {
            if (SessionEntry* stillStarting = guard->findSessionById(sessionId); stillStarting
                && stillStarting->state == SessionState::Starting && stillStarting->startGeneration == startGen
                && stillStarting->streams.empty()) {
                stillStarting->pickerCancel = std::move(cancelFn);
            }
        }
        return;
    }

    // Deterministic fallback when no interactive picker is installed:
    // prefer monitors when allowed and available, otherwise windows.
    std::vector<SelectedSource> chosen;
    if ((session->allowedTypes & kSourceTypeMonitor) != 0u) {
        QString primaryName;
        if (m_useQtDisplay) {
            if (const QScreen* primary = QGuiApplication::primaryScreen()) {
                primaryName = primary->name();
            }
        }
        for (const AvailableSource& cand : candidates) {
            if (cand.sourceType != kSourceTypeMonitor) {
                continue;
            }
            if (!session->multiple) {
                if (!primaryName.isEmpty() && cand.id == primaryName) {
                    chosen = {SelectedSource{cand.sourceType, cand.id}};
                    break;
                }
                if (chosen.empty()) {
                    chosen.push_back(SelectedSource{cand.sourceType, cand.id});
                }
            } else {
                chosen.push_back(SelectedSource{cand.sourceType, cand.id});
            }
        }
    }

    if (chosen.empty() && (session->allowedTypes & kSourceTypeWindow) != 0u) {
        for (const AvailableSource& cand : candidates) {
            if (cand.sourceType != kSourceTypeWindow) {
                continue;
            }
            chosen.push_back(SelectedSource{cand.sourceType, cand.id});
            if (!session->multiple) {
                break;
            }
        }
    }

    if (chosen.empty()) {
        finishPendingStart(sessionId, 2u, {});
        return;
    }

    beginSessionStreams(sessionId, chosen);
}

void ScreenCastPortal::handleRequestClose(const QString& handlePath, const QDBusMessage& message)
{
    for (const std::unique_ptr<SessionEntry>& entry : m_sessions) {
        if (!entry || entry->state != SessionState::Starting || entry->startHandlePath != handlePath) {
            continue;
        }
        if (message.service() != entry->ownerService) {
            m_connection.send(
                message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this request")));
            return;
        }
        m_connection.send(message.createReply());
        finishPendingStart(entry->id, 1u, {});
        return;
    }
    m_connection.send(message.createReply());
}

void ScreenCastPortal::handleSessionClose(const QString& sessionHandle, const QDBusMessage& message)
{
    SessionEntry* session = findSessionByHandle(sessionHandle);
    if (!session) {
        m_connection.send(message.createReply());
        return;
    }
    if (message.service() != session->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return;
    }
    const quint64 sessionId = session->id;
    m_connection.send(message.createReply());
    closeSession(sessionId, /*emitClosedSignal=*/false, /*sendStartFailureReply=*/true, /*synchronous=*/false,
                 /*emitQtSignals=*/true);
}

void ScreenCastPortal::handlePeerDisconnected(const QString& serviceName)
{
    if (serviceName.isEmpty()) {
        return;
    }
    const QPointer<ScreenCastPortal> guard(this);
    std::vector<quint64> matchingIds;
    for (const std::unique_ptr<SessionEntry>& entry : m_sessions) {
        if (entry && entry->ownerService == serviceName) {
            matchingIds.push_back(entry->id);
        }
    }
    for (const quint64 id : matchingIds) {
        if (!guard) {
            return;
        }
        closeSession(id, /*emitClosedSignal=*/false, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                     /*emitQtSignals=*/true);
    }
    if (guard) {
        unwatchPeerIfUnused(serviceName);
    }
}

void ScreenCastPortal::handleCompositorLost()
{
    m_compositorLost = true;
    const QPointer<ScreenCastPortal> guard(this);
    closeAllSessions(/*emitClosedSignals=*/true, /*synchronous=*/false, /*emitQtSignals=*/true);
    if (guard) {
        teardownWayland();
    }
}

bool ScreenCastPortal::hasObjectPathInUse(const QString& path) const
{
    for (const std::unique_ptr<SessionEntry>& entry : m_sessions) {
        if (!entry) {
            continue;
        }
        if (entry->sessionHandle == path) {
            return true;
        }
        if (entry->state == SessionState::Starting && entry->startHandlePath == path) {
            return true;
        }
    }
    return false;
}

ScreenCastPortal::SessionEntry* ScreenCastPortal::findSessionById(quint64 sessionId) const
{
    for (const std::unique_ptr<SessionEntry>& entry : m_sessions) {
        if (entry && entry->id == sessionId) {
            return entry.get();
        }
    }
    return nullptr;
}

ScreenCastPortal::SessionEntry* ScreenCastPortal::findSessionByHandle(const QString& sessionHandle) const
{
    for (const std::unique_ptr<SessionEntry>& entry : m_sessions) {
        if (entry && entry->sessionHandle == sessionHandle) {
            return entry.get();
        }
    }
    return nullptr;
}

std::unique_ptr<ScreenCastPortal::SessionEntry> ScreenCastPortal::takeSessionById(quint64 sessionId)
{
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
        if (*it && (*it)->id == sessionId) {
            auto taken = std::move(*it);
            m_sessions.erase(it);
            return taken;
        }
    }
    return nullptr;
}

void ScreenCastPortal::watchPeer(const QString& serviceName)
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
    const QPointer<ScreenCastPortal> guard(this);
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

void ScreenCastPortal::unwatchPeerIfUnused(const QString& serviceName)
{
    if (serviceName.isEmpty() || !m_watchedPeers.contains(serviceName)) {
        return;
    }
    for (const std::unique_ptr<SessionEntry>& entry : m_sessions) {
        if (entry && entry->ownerService == serviceName) {
            return;
        }
    }
    m_watchedPeers.remove(serviceName);
    m_serviceWatcher.removeWatchedService(serviceName);
}

void ScreenCastPortal::sendPortalReply(const QDBusMessage& message, quint32 responseCode,
                                       const QVariantMap& results) const
{
    if (!m_connection.isConnected()) {
        return;
    }
    QDBusMessage reply = message.createReply();
    reply << responseCode << results;
    m_connection.send(reply);
}

std::vector<ScreenCastPortal::AvailableSource> ScreenCastPortal::collectAvailableSources(quint32 allowedTypes) const
{
    std::vector<AvailableSource> sources;
    if (!m_waylandInitialized || !m_sourceManager) {
        return sources;
    }

    if ((allowedTypes & kSourceTypeMonitor) != 0u && m_sourceManager->isOutputSourceSupported()) {
        if (m_useQtDisplay) {
            const QList<QScreen*> screens = QGuiApplication::screens();
            int index = 0;
            for (QScreen* screen : screens) {
                ++index;
                if (!screen) {
                    continue;
                }
                const QString name = screen->name().isEmpty() ? QStringLiteral("output-%1").arg(index) : screen->name();
                sources.push_back(AvailableSource{
                    .sourceType = kSourceTypeMonitor,
                    .id = name,
                    .label = name,
                    .appId = {},
                    .geometry = screen->geometry(),
                });
            }
        } else {
            for (const std::unique_ptr<BoundOutput>& out : m_boundOutputs) {
                if (!out || !out->proxy) {
                    continue;
                }
                const QString name = out->name.isEmpty() ? QStringLiteral("output-%1").arg(out->globalName) : out->name;
                sources.push_back(AvailableSource{
                    .sourceType = kSourceTypeMonitor,
                    .id = name,
                    .label = name,
                    .appId = {},
                    .geometry = out->logicalRect(),
                });
            }
        }
    }

    if ((allowedTypes & kSourceTypeWindow) != 0u && m_sourceManager->isToplevelSourceSupported() && m_toplevelList
        && m_toplevelList->isAvailable()) {
        const QList<PhosphorWayland::ExtForeignToplevelHandle*> handles = m_toplevelList->toplevels();
        for (PhosphorWayland::ExtForeignToplevelHandle* handle : handles) {
            if (!handle || handle->isClosed() || handle->identifier().isEmpty()) {
                continue;
            }
            sources.push_back(AvailableSource{
                .sourceType = kSourceTypeWindow,
                .id = handle->identifier(),
                .label = handle->title(),
                .appId = handle->appId(),
                .geometry = {},
            });
        }
    }

    return sources;
}

std::vector<ScreenCastPortal::SelectedSource>
ScreenCastPortal::matchSelectedSources(const std::vector<SelectedSource>& requested, quint32 allowedTypes,
                                       bool multiple, const std::vector<AvailableSource>& candidates) const
{
    std::vector<SelectedSource> matched;
    for (const SelectedSource& stored : requested) {
        if ((stored.sourceType & allowedTypes) == 0u || stored.id.isEmpty()) {
            continue;
        }
        const bool exists = std::any_of(candidates.begin(), candidates.end(), [&](const AvailableSource& cand) {
            return cand.sourceType == stored.sourceType && cand.id == stored.id;
        });
        if (!exists || std::find(matched.begin(), matched.end(), stored) != matched.end()) {
            continue;
        }
        matched.push_back(stored);
        if (!multiple) {
            break;
        }
    }
    return matched;
}

std::vector<ScreenCastPortal::SelectedSource>
ScreenCastPortal::resolveRestoredSources(const QString& appId, const QString& token, quint32 allowedTypes,
                                         bool multiple, const std::vector<AvailableSource>& candidates) const
{
    if (token.isEmpty()) {
        return {};
    }
    const auto it = std::find_if(m_restoreStore.begin(), m_restoreStore.end(), [&](const RestoreRecord& rec) {
        return rec.token == token && rec.appId == appId;
    });
    if (it == m_restoreStore.end()) {
        return {};
    }
    return matchSelectedSources(it->sources, allowedTypes, multiple, candidates);
}

QString ScreenCastPortal::storeRestoreSources(const QString& appId, const std::vector<SelectedSource>& sources)
{
    QString token;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const QString candidate = generateScreenCastToken();
        const bool exists = std::any_of(m_restoreStore.begin(), m_restoreStore.end(), [&](const RestoreRecord& rec) {
            return rec.token == candidate;
        });
        if (!exists) {
            token = candidate;
            break;
        }
    }
    if (token.isEmpty()) {
        token = generateScreenCastToken();
    }
    while (m_restoreStore.size() >= kMaxRestoreTokens) {
        m_restoreStore.pop_front();
    }
    m_restoreStore.push_back(RestoreRecord{
        .token = token,
        .appId = appId,
        .sources = sources,
    });
    return token;
}

void ScreenCastPortal::beginSessionStreams(quint64 sessionId, const std::vector<SelectedSource>& selected)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Starting) {
        return;
    }
    if (!canCapture() || selected.empty()) {
        finishPendingStart(sessionId, 2u, {});
        return;
    }

    std::vector<SelectedSource> normalized;
    normalized.reserve(selected.size());
    for (const SelectedSource& item : selected) {
        if ((item.sourceType & session->allowedTypes) == 0u || item.id.isEmpty()) {
            continue;
        }
        if (std::find(normalized.begin(), normalized.end(), item) != normalized.end()) {
            continue;
        }
        normalized.push_back(item);
        if (!session->multiple) {
            break;
        }
    }
    if (normalized.empty()) {
        finishPendingStart(sessionId, 2u, {});
        return;
    }

    const PhosphorWayland::ExtImageCopyCaptureManager::Options captureOpts =
        (session->cursorMode == kCursorModeEmbedded) ? PhosphorWayland::ExtImageCopyCaptureManager::Option::PaintCursors
                                                     : PhosphorWayland::ExtImageCopyCaptureManager::Option::None;

    session->selectedSources = normalized;
    cleanupSessionStreams(*session, false);
    session->streams.reserve(normalized.size());

    for (const SelectedSource& sel : normalized) {
        PhosphorWayland::ExtImageCaptureSource source;
        QRect logicalRect;
        QString streamName;

        if (sel.sourceType == kSourceTypeMonitor) {
            if (!m_sourceManager->isOutputSourceSupported()) {
                finishPendingStart(sessionId, 2u, {});
                return;
            }
            if (m_useQtDisplay) {
                QScreen* targetScreen = nullptr;
                int index = 0;
                for (QScreen* screen : QGuiApplication::screens()) {
                    ++index;
                    if (!screen) {
                        continue;
                    }
                    const QString name =
                        screen->name().isEmpty() ? QStringLiteral("output-%1").arg(index) : screen->name();
                    if (name == sel.id) {
                        targetScreen = screen;
                        break;
                    }
                }
                if (!targetScreen) {
                    finishPendingStart(sessionId, 2u, {});
                    return;
                }
                source = m_sourceManager->createOutputSource(targetScreen);
                logicalRect = targetScreen->geometry();
                streamName = QStringLiteral("lambent-screencast-monitor-%1").arg(sel.id);
            } else {
                BoundOutput* targetOut = nullptr;
                for (const std::unique_ptr<BoundOutput>& out : m_boundOutputs) {
                    if (!out || !out->proxy) {
                        continue;
                    }
                    const QString name =
                        out->name.isEmpty() ? QStringLiteral("output-%1").arg(out->globalName) : out->name;
                    if (name == sel.id) {
                        targetOut = out.get();
                        break;
                    }
                }
                if (!targetOut || !targetOut->proxy) {
                    finishPendingStart(sessionId, 2u, {});
                    return;
                }
                source = m_sourceManager->createOutputSource(targetOut->proxy);
                logicalRect = targetOut->logicalRect();
                streamName = QStringLiteral("lambent-screencast-monitor-%1").arg(sel.id);
            }
        } else if (sel.sourceType == kSourceTypeWindow) {
            if (!m_sourceManager->isToplevelSourceSupported() || !m_toplevelList || !m_toplevelList->isAvailable()) {
                finishPendingStart(sessionId, 2u, {});
                return;
            }
            PhosphorWayland::ExtForeignToplevelHandle* handle = m_toplevelList->findByIdentifier(sel.id);
            if (!handle || handle->isClosed()) {
                finishPendingStart(sessionId, 2u, {});
                return;
            }
            source = m_sourceManager->createToplevelSource(handle);
            streamName = QStringLiteral("lambent-screencast-window-%1").arg(sel.id);
        } else {
            finishPendingStart(sessionId, 2u, {});
            return;
        }

        if (!source.isValid()) {
            finishPendingStart(sessionId, 2u, {});
            return;
        }
        auto capSession = m_captureManager->createSession(source, captureOpts);
        if (!capSession) {
            finishPendingStart(sessionId, 2u, {});
            return;
        }

        auto streamEntry = std::make_unique<StreamEntry>();
        streamEntry->sourceType = sel.sourceType;
        streamEntry->sourceId = sel.id;
        streamEntry->mappingId = mappingIdForSource(sel.sourceType, sel.id);
        streamEntry->streamName = streamName;
        streamEntry->logicalRect = logicalRect;
        streamEntry->source = std::move(source);
        streamEntry->captureSession = std::move(capSession);
        session->streams.push_back(std::move(streamEntry));
    }

    const std::size_t count = session->streams.size();
    for (std::size_t i = 0; i < count; ++i) {
        SessionEntry* live = findSessionById(sessionId);
        if (!live || live->state != SessionState::Starting || i >= live->streams.size()) {
            return;
        }
        wireStreamEntry(*live, i);
    }

    if (SessionEntry* armed = findSessionById(sessionId);
        armed && armed->state == SessionState::Starting && armed->startTimeoutTimer) {
        armed->startTimeoutTimer->start(m_startTimeoutMs);
    }
}

void ScreenCastPortal::wireStreamEntry(SessionEntry& session, std::size_t streamIndex)
{
    if (streamIndex >= session.streams.size() || !session.streams[streamIndex]
        || !session.streams[streamIndex]->captureSession) {
        return;
    }

    const quint64 sessionId = session.id;
    PhosphorWayland::ExtImageCopyCaptureSession* capSession = session.streams[streamIndex]->captureSession.get();
    QObject::connect(capSession, &PhosphorWayland::ExtImageCopyCaptureSession::constraintsChanged, this,
                     [this, sessionId, streamIndex]() {
                         onCaptureConstraintsUpdated(sessionId, streamIndex);
                     });
    QObject::connect(capSession, &PhosphorWayland::ExtImageCopyCaptureSession::stopped, this,
                     [this, sessionId, streamIndex]() {
                         onCaptureSessionStopped(sessionId, streamIndex);
                     });

    if (capSession->isConstraintsReady()) {
        onCaptureConstraintsUpdated(sessionId, streamIndex);
    }
}

void ScreenCastPortal::onCaptureConstraintsUpdated(quint64 sessionId, std::size_t streamIndex)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || (session->state != SessionState::Starting && session->state != SessionState::Active)
        || streamIndex >= session->streams.size()) {
        return;
    }
    StreamEntry* entry = session->streams[streamIndex].get();
    if (!entry || !entry->captureSession || entry->captureSession->isStopped()
        || !entry->captureSession->isConstraintsReady()) {
        return;
    }

    const QSize requiredSize = entry->captureSession->bufferSize();
    const std::optional<uint32_t> preferredFormat = chooseScreenCastShmFormat(entry->captureSession->shmFormats());
    if (!screenCastWithinFrameBudget(requiredSize) || !preferredFormat.has_value()) {
        if (session->state == SessionState::Starting) {
            finishPendingStart(sessionId, 2u, {});
        } else {
            closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                         /*emitQtSignals=*/true);
        }
        return;
    }

    ++entry->constraintsGeneration;
    const ScreenCastVideoFormat nextFormat{
        .width = static_cast<uint32_t>(requiredSize.width()),
        .height = static_cast<uint32_t>(requiredSize.height()),
        .wlShmFormat = *preferredFormat,
        .framerateNum = 60u,
        .framerateDen = 1u,
    };

    if (!entry->stream) {
        entry->currentFormat = nextFormat;
        entry->reportedSize = (entry->sourceType == kSourceTypeMonitor && !entry->logicalRect.isEmpty())
            ? entry->logicalRect.size()
            : requiredSize;

        ScreenCastStreamBackend* backend = ensureStreamBackend();
        std::unique_ptr<ScreenCastStream> created =
            backend ? backend->createStream(entry->streamName, nextFormat, this) : nullptr;
        if (!created) {
            if (session->state == SessionState::Starting) {
                finishPendingStart(sessionId, 2u, {});
            } else {
                closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false,
                             /*synchronous=*/false, /*emitQtSignals=*/true);
            }
            return;
        }

        entry->stream = std::move(created);
        QObject::connect(entry->stream.get(), &ScreenCastStream::nodeIdReady, this,
                         [this, sessionId, streamIndex](quint32 nodeId) {
                             onStreamNodeIdReady(sessionId, streamIndex, nodeId);
                         });
        QObject::connect(entry->stream.get(), &ScreenCastStream::stateChanged, this,
                         [this, sessionId, streamIndex](ScreenCastStream::State state) {
                             onStreamStateChanged(sessionId, streamIndex, state);
                         });
        QObject::connect(entry->stream.get(), &ScreenCastStream::errorOccurred, this,
                         [this, sessionId, streamIndex](const QString& err) {
                             onStreamError(sessionId, streamIndex, err);
                         });

        if (const quint32 initialNodeId = entry->stream->nodeId(); initialNodeId > 0u) {
            onStreamNodeIdReady(sessionId, streamIndex, initialNodeId);
        }
        return;
    }

    if (entry->currentFormat != nextFormat) {
        entry->currentFormat = nextFormat;
        entry->reportedSize = (entry->sourceType == kSourceTypeMonitor && !entry->logicalRect.isEmpty())
            ? entry->logicalRect.size()
            : requiredSize;
        entry->stream->updateFormat(nextFormat);
    }

    // Always clear waitingForConstraints when valid constraints arrive so a
    // Paused -> Streaming transition later does not stay wedged.
    entry->waitingForConstraints = false;

    if (!entry->frame && session->state == SessionState::Active
        && entry->stream->state() == ScreenCastStream::State::Streaming) {
        captureNextFrame(sessionId, streamIndex);
    }
}

void ScreenCastPortal::onStreamNodeIdReady(quint64 sessionId, std::size_t streamIndex, quint32 nodeId)
{
    if (nodeId == 0u) {
        return;
    }
    SessionEntry* session = findSessionById(sessionId);
    if (!session || streamIndex >= session->streams.size() || !session->streams[streamIndex]) {
        return;
    }
    StreamEntry* entry = session->streams[streamIndex].get();
    entry->nodeId = nodeId;
    if (entry->stream) {
        entry->pipewireSerial = entry->stream->pipewireSerial();
    }
    if (session->state == SessionState::Starting) {
        checkStartCompleted(sessionId);
    }
}

void ScreenCastPortal::onStreamStateChanged(quint64 sessionId, std::size_t streamIndex, ScreenCastStream::State state)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || streamIndex >= session->streams.size() || !session->streams[streamIndex]) {
        return;
    }
    StreamEntry* entry = session->streams[streamIndex].get();

    if (state == ScreenCastStream::State::Error) {
        onStreamError(sessionId, streamIndex, QStringLiteral("Stream entered error state"));
        return;
    }

    if (state == ScreenCastStream::State::Paused || state == ScreenCastStream::State::Connecting) {
        if (entry->nextFrameTimer) {
            entry->nextFrameTimer->stop();
        }
        return;
    }

    if (state == ScreenCastStream::State::Streaming && session->state == SessionState::Active) {
        if (!entry->frame && (!entry->nextFrameTimer || !entry->nextFrameTimer->isActive())
            && !entry->waitingForConstraints) {
            captureNextFrame(sessionId, streamIndex);
        }
    }
}

void ScreenCastPortal::onStreamError(quint64 sessionId, std::size_t /*streamIndex*/, const QString& errorMessage)
{
    qCWarning(lcScreenCastPortal) << "Screen cast stream error for session" << sessionId << ":" << errorMessage;
    SessionEntry* session = findSessionById(sessionId);
    if (!session) {
        return;
    }
    if (session->state == SessionState::Starting) {
        finishPendingStart(sessionId, 2u, {});
    } else if (session->state == SessionState::Active) {
        closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                     /*emitQtSignals=*/true);
    }
}

void ScreenCastPortal::onCaptureSessionStopped(quint64 sessionId, std::size_t /*streamIndex*/)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session) {
        return;
    }
    if (session->state == SessionState::Starting) {
        finishPendingStart(sessionId, 2u, {});
    } else if (session->state == SessionState::Active) {
        closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                     /*emitQtSignals=*/true);
    }
}

void ScreenCastPortal::scheduleNextFrame(quint64 sessionId, std::size_t streamIndex, bool backpressure)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Active || streamIndex >= session->streams.size()) {
        return;
    }
    StreamEntry* entry = session->streams[streamIndex].get();
    if (!entry || !entry->stream || entry->stream->state() != ScreenCastStream::State::Streaming || entry->frame
        || entry->waitingForConstraints) {
        return;
    }
    if (!entry->nextFrameTimer) {
        entry->nextFrameTimer = std::make_unique<QTimer>(this);
        entry->nextFrameTimer->setSingleShot(true);
        QObject::connect(entry->nextFrameTimer.get(), &QTimer::timeout, this, [this, sessionId, streamIndex]() {
            captureNextFrame(sessionId, streamIndex);
        });
    }
    if (!entry->nextFrameTimer->isActive()) {
        int delayMs = 0;
        if (m_frameIntervalMs > 0) {
            if (backpressure) {
                delayMs = m_frameIntervalMs;
            } else if (entry->lastFrameTimer.isValid()) {
                const qint64 elapsed = entry->lastFrameTimer.elapsed();
                if (elapsed < m_frameIntervalMs) {
                    delayMs = static_cast<int>(m_frameIntervalMs - elapsed);
                }
            }
        }
        entry->nextFrameTimer->start(delayMs);
    }
}

void ScreenCastPortal::captureNextFrame(quint64 sessionId, std::size_t streamIndex)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Active || streamIndex >= session->streams.size()) {
        return;
    }
    StreamEntry* entry = session->streams[streamIndex].get();
    if (!entry || !entry->stream || entry->stream->state() != ScreenCastStream::State::Streaming
        || !entry->captureSession || entry->captureSession->isStopped() || !entry->captureSession->isConstraintsReady()
        || entry->frame) {
        return;
    }

    const QSize requiredSize = entry->captureSession->bufferSize();
    const std::optional<uint32_t> preferredFormat = chooseScreenCastShmFormat(entry->captureSession->shmFormats());
    if (!screenCastWithinFrameBudget(requiredSize) || !preferredFormat.has_value()) {
        closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                     /*emitQtSignals=*/true);
        return;
    }

    const ScreenCastVideoFormat nextFormat{
        .width = static_cast<uint32_t>(requiredSize.width()),
        .height = static_cast<uint32_t>(requiredSize.height()),
        .wlShmFormat = *preferredFormat,
        .framerateNum = 60u,
        .framerateDen = 1u,
    };
    if (entry->currentFormat != nextFormat) {
        entry->currentFormat = nextFormat;
        entry->stream->updateFormat(nextFormat);
    }

    const bool bufferMatches = entry->shmBuffer.isValid() && entry->shmBuffer.size() == requiredSize
        && entry->shmBuffer.shmFormat() == *preferredFormat;
    if (!bufferMatches) {
        entry->shmBuffer = entry->captureSession->createShmBuffer(*preferredFormat);
        if (!entry->shmBuffer.isValid()) {
            closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                         /*emitQtSignals=*/true);
            return;
        }
    }
    entry->bufferConstraintsGeneration = entry->constraintsGeneration;

    auto frame = entry->captureSession->createFrame();
    if (!frame || !frame->attachBuffer(entry->shmBuffer)) {
        closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                     /*emitQtSignals=*/true);
        return;
    }
    frame->damageBuffer(0, 0, entry->shmBuffer.width(), entry->shmBuffer.height());

    entry->frame = std::move(frame);
    QObject::connect(entry->frame.get(), &PhosphorWayland::ExtImageCopyCaptureFrame::ready, this,
                     [this, sessionId, streamIndex]() {
                         onFrameReady(sessionId, streamIndex);
                     });
    QObject::connect(entry->frame.get(), &PhosphorWayland::ExtImageCopyCaptureFrame::failed, this,
                     [this, sessionId, streamIndex](PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason reason) {
                         onFrameFailed(sessionId, streamIndex, reason);
                     });

    entry->lastFrameTimer.start();
    if (!entry->frame->capture()) {
        closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                     /*emitQtSignals=*/true);
    }
}

void ScreenCastPortal::onFrameReady(quint64 sessionId, std::size_t streamIndex)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || streamIndex >= session->streams.size()) {
        return;
    }
    StreamEntry* entry = session->streams[streamIndex].get();
    if (!entry || !entry->frame) {
        return;
    }

    auto finishedFrame = std::move(entry->frame);
    QObject::disconnect(finishedFrame.get(), nullptr, this, nullptr);
    const auto transform = finishedFrame->transform();
    int64_t ptsNs = -1;
    if (const auto pts = finishedFrame->presentationTime(); pts.has_value()) {
        const uint64_t maxSec = static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) / 1000000000ULL;
        if (pts->seconds < maxSec && pts->nanoseconds < 1000000000u) {
            ptsNs = static_cast<int64_t>(pts->seconds * 1000000000ULL + pts->nanoseconds);
        }
    }
    const QList<QRect> damageRects = finishedFrame->damageRects();
    finishedFrame.reset();

    entry->constraintRetries = 0;

    if (session->state != SessionState::Active || !entry->stream
        || entry->stream->state() != ScreenCastStream::State::Streaming) {
        return;
    }

    bool pushed = true;
    if (entry->shmBuffer.data() != nullptr && entry->shmBuffer.width() > 0 && entry->shmBuffer.height() > 0) {
        const ScreenCastFrameData frameData{
            .data = entry->shmBuffer.data(),
            .width = static_cast<uint32_t>(entry->shmBuffer.width()),
            .height = static_cast<uint32_t>(entry->shmBuffer.height()),
            .stride = static_cast<uint32_t>(entry->shmBuffer.stride()),
            .wlShmFormat = entry->shmBuffer.shmFormat(),
            .transform = transform,
            .ptsNs = ptsNs,
            .damageRects = damageRects,
        };
        pushed = entry->stream->pushFrame(frameData);
    }

    scheduleNextFrame(sessionId, streamIndex, /*backpressure=*/!pushed);
}

void ScreenCastPortal::onFrameFailed(quint64 sessionId, std::size_t streamIndex,
                                     PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason reason)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || streamIndex >= session->streams.size()) {
        return;
    }
    StreamEntry* entry = session->streams[streamIndex].get();
    if (!entry) {
        return;
    }

    auto failedFrame = std::move(entry->frame);
    if (failedFrame) {
        QObject::disconnect(failedFrame.get(), nullptr, this, nullptr);
        failedFrame.reset();
    }

    if (session->state != SessionState::Active) {
        return;
    }

    using Reason = PhosphorWayland::ExtImageCopyCaptureFrame::FailureReason;
    if (reason == Reason::BufferConstraints) {
        // Destroy the old SHM buffer only after the failed frame proxy is gone.
        entry->shmBuffer.reset();
        ++entry->constraintRetries;
        if (entry->constraintRetries > kMaxConstraintRetries || !entry->captureSession
            || entry->captureSession->isStopped()) {
            closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                         /*emitQtSignals=*/true);
            return;
        }
        if (entry->constraintsGeneration != entry->bufferConstraintsGeneration) {
            entry->waitingForConstraints = false;
            scheduleNextFrame(sessionId, streamIndex);
        } else {
            entry->waitingForConstraints = true;
        }
        return;
    }

    closeSession(sessionId, /*emitClosedSignal=*/true, /*sendStartFailureReply=*/false, /*synchronous=*/false,
                 /*emitQtSignals=*/true);
}

void ScreenCastPortal::checkStartCompleted(quint64 sessionId)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Starting || session->streams.empty()) {
        return;
    }

    for (const std::unique_ptr<StreamEntry>& entry : session->streams) {
        if (!entry || entry->nodeId == 0u) {
            return;
        }
    }

    ScreenCastStreamList streamList;
    streamList.reserve(static_cast<qsizetype>(session->streams.size()));
    for (const std::unique_ptr<StreamEntry>& entry : session->streams) {
        const PortalPoint pos = (entry->sourceType == kSourceTypeMonitor)
            ? PortalPoint{entry->logicalRect.x(), entry->logicalRect.y()}
            : PortalPoint{0, 0};
        const QSize sz = entry->reportedSize.isValid()
            ? entry->reportedSize
            : QSize(static_cast<int>(entry->currentFormat.width), static_cast<int>(entry->currentFormat.height));
        const PortalPoint sizePt{sz.width(), sz.height()};

        QVariantMap streamProps;
        streamProps.insert(QStringLiteral("position"), QVariant::fromValue(pos));
        streamProps.insert(QStringLiteral("size"), QVariant::fromValue(sizePt));
        streamProps.insert(QStringLiteral("source_type"), entry->sourceType);
        if (!entry->mappingId.isEmpty()) {
            streamProps.insert(QStringLiteral("mapping_id"), entry->mappingId);
        }
        if (entry->pipewireSerial > 0u) {
            streamProps.insert(QStringLiteral("pipewire-serial"), QVariant::fromValue(entry->pipewireSerial));
        }
        streamList.append(ScreenCastStreamInfo{entry->nodeId, std::move(streamProps)});
    }

    QVariantMap results;
    results.insert(QStringLiteral("streams"), QVariant::fromValue(streamList));
    if (session->persistMode > kPersistModeNone) {
        const QString token = storeRestoreSources(session->appId, session->selectedSources);
        QVariantMap restorePayload;
        restorePayload.insert(QStringLiteral("app_id"), session->appId);
        restorePayload.insert(QStringLiteral("token"), token);
        restorePayload.insert(QStringLiteral("sources"), encodeScreenCastSourcesForRestore(session->selectedSources));
        results.insert(QStringLiteral("persist_mode"), session->persistMode);
        results.insert(QStringLiteral("restore_token"), token);
        results.insert(QStringLiteral("restore_data"),
                       QVariant::fromValue(PortalRestoreData{
                           .vendor = QString::fromLatin1(kScreenCastRestoreVendor),
                           .version = kScreenCastRestoreVersion,
                           .data = QDBusVariant(restorePayload),
                       }));
    }

    finishPendingStart(sessionId, 0u, results);
}

void ScreenCastPortal::finishPendingStart(quint64 sessionId, quint32 responseCode, const QVariantMap& results,
                                          bool sendReply, bool synchronous)
{
    SessionEntry* session = findSessionById(sessionId);
    if (!session || session->state != SessionState::Starting) {
        return;
    }

    const QPointer<ScreenCastPortal> guard(this);
    QDBusConnection conn = m_connection;
    const QDBusMessage startMsg = session->startMessage;
    SourcePickerCancel cancelFn = std::exchange(session->pickerCancel, {});

    cleanupPendingStartResources(*session, synchronous);

    if (responseCode == 0u) {
        session->state = SessionState::Active;
    } else {
        cleanupSessionStreams(*session, synchronous);
        session->state = SessionState::SourcesSelected;
    }

    if (cancelFn) {
        cancelFn();
    }

    if (sendReply && conn.isConnected()) {
        QDBusMessage reply = startMsg.createReply();
        reply << responseCode << results;
        conn.send(reply);
    }

    if (!guard || responseCode != 0u) {
        return;
    }

    // Start pumping any streams that already entered Streaming while Start was pending.
    SessionEntry* active = guard->findSessionById(sessionId);
    if (!active || active->state != SessionState::Active) {
        return;
    }
    const std::size_t count = active->streams.size();
    for (std::size_t i = 0; i < count; ++i) {
        SessionEntry* live = guard->findSessionById(sessionId);
        if (!live || live->state != SessionState::Active || i >= live->streams.size()) {
            return;
        }
        StreamEntry* entry = live->streams[i].get();
        if (entry && entry->stream && entry->stream->state() == ScreenCastStream::State::Streaming && !entry->frame) {
            guard->captureNextFrame(sessionId, i);
        }
    }
}

void ScreenCastPortal::cleanupSessionStreams(SessionEntry& session, bool synchronous)
{
    for (std::unique_ptr<StreamEntry>& entry : session.streams) {
        if (!entry) {
            continue;
        }
        if (entry->nextFrameTimer) {
            entry->nextFrameTimer->stop();
            entry->nextFrameTimer.reset();
        }
        if (entry->frame) {
            QObject::disconnect(entry->frame.get(), nullptr, this, nullptr);
            entry->frame.reset();
        }
        if (entry->captureSession) {
            QObject::disconnect(entry->captureSession.get(), nullptr, this, nullptr);
            entry->captureSession.reset();
        }
        if (entry->stream) {
            QObject::disconnect(entry->stream.get(), nullptr, this, nullptr);
            entry->stream->stop();
            if (synchronous) {
                entry->stream.reset();
            } else {
                ScreenCastStream* stream = entry->stream.release();
                if (!stream->parent()) {
                    stream->setParent(this);
                }
                stream->deleteLater();
            }
        }
        entry->shmBuffer.reset();
        entry->source.reset();
    }
    session.streams.clear();
}

void ScreenCastPortal::cleanupPendingStartResources(SessionEntry& session, bool synchronous)
{
    ++session.startGeneration;
    session.startSync.reset();
    if (session.startTimeoutTimer) {
        session.startTimeoutTimer->stop();
        session.startTimeoutTimer.reset();
    }
    if (session.startRequestObject && !session.startHandlePath.isEmpty()) {
        m_connection.unregisterObject(session.startHandlePath);
        RequestVirtualObject* obj = session.startRequestObject.data();
        session.startRequestObject = nullptr;
        if (!synchronous && obj) {
            obj->deleteLater();
        }
    }
    session.startHandlePath.clear();
    session.startMessage = QDBusMessage{};
}

void ScreenCastPortal::closeSession(quint64 sessionId, bool emitClosedSignal, bool sendStartFailureReply,
                                    bool synchronous, bool emitQtSignals)
{
    std::unique_ptr<SessionEntry> taken = takeSessionById(sessionId);
    if (!taken || taken->state == SessionState::Closed) {
        return;
    }

    const bool wasStarting = (taken->state == SessionState::Starting);
    taken->state = SessionState::Closed;

    const QPointer<ScreenCastPortal> guard(this);
    QDBusConnection conn = m_connection;
    const QDBusMessage pendingStartMsg = taken->startMessage;
    SourcePickerCancel cancelFn = std::exchange(taken->pickerCancel, {});
    const QString ownerService = taken->ownerService;
    const QString sessionHandle = taken->sessionHandle;

    cleanupPendingStartResources(*taken, synchronous);
    cleanupSessionStreams(*taken, synchronous);

    if (cancelFn) {
        cancelFn();
    }
    if (wasStarting && sendStartFailureReply && conn.isConnected()) {
        QDBusMessage reply = pendingStartMsg.createReply();
        reply << 2u << QVariantMap{};
        conn.send(reply);
    }

    if (emitClosedSignal && conn.isConnected() && !sessionHandle.isEmpty()) {
        QDBusMessage closed =
            QDBusMessage::createSignal(sessionHandle, QString::fromLatin1(kSessionInterface), QStringLiteral("Closed"));
        conn.send(closed);
    }

    if (taken->sessionObject && !sessionHandle.isEmpty()) {
        conn.unregisterObject(sessionHandle);
        SessionVirtualObject* obj = taken->sessionObject.data();
        taken->sessionObject = nullptr;
        if (!synchronous && obj) {
            obj->deleteLater();
        }
    }

    if (!guard) {
        return;
    }
    unwatchPeerIfUnused(ownerService);
    if (emitQtSignals) {
        Q_EMIT sessionCountChanged();
    }
}

void ScreenCastPortal::closeAllSessions(bool emitClosedSignals, bool synchronous, bool emitQtSignals)
{
    if (m_sessions.empty()) {
        return;
    }
    const QPointer<ScreenCastPortal> guard(this);
    auto sessions = std::move(m_sessions);
    m_sessions.clear();

    for (const QString& peer : std::as_const(m_watchedPeers)) {
        m_serviceWatcher.removeWatchedService(peer);
    }
    m_watchedPeers.clear();

    QDBusConnection conn = m_connection;
    std::vector<SourcePickerCancel> cancelCallbacks;
    cancelCallbacks.reserve(sessions.size());
    for (std::unique_ptr<SessionEntry>& entry : sessions) {
        if (!entry || entry->state == SessionState::Closed) {
            continue;
        }
        const bool wasStarting = (entry->state == SessionState::Starting);
        entry->state = SessionState::Closed;
        const QDBusMessage pendingStartMsg = entry->startMessage;
        if (SourcePickerCancel cancelFn = std::exchange(entry->pickerCancel, {})) {
            cancelCallbacks.push_back(std::move(cancelFn));
        }
        const QString sessionHandle = entry->sessionHandle;

        cleanupPendingStartResources(*entry, synchronous);
        cleanupSessionStreams(*entry, synchronous);

        if (wasStarting && conn.isConnected()) {
            QDBusMessage reply = pendingStartMsg.createReply();
            reply << 2u << QVariantMap{};
            conn.send(reply);
        }
        if (emitClosedSignals && conn.isConnected() && !sessionHandle.isEmpty()) {
            QDBusMessage closed = QDBusMessage::createSignal(sessionHandle, QString::fromLatin1(kSessionInterface),
                                                             QStringLiteral("Closed"));
            conn.send(closed);
        }
        if (entry->sessionObject && !sessionHandle.isEmpty()) {
            conn.unregisterObject(sessionHandle);
            SessionVirtualObject* obj = entry->sessionObject.data();
            entry->sessionObject = nullptr;
            if (!synchronous && obj) {
                obj->deleteLater();
            }
        }
    }

    // Invoke picker cancel callbacks only after all `this`-dependent teardown
    // across `sessions` has finished, guarding against re-entrant destruction.
    for (SourcePickerCancel& cancelFn : cancelCallbacks) {
        if (cancelFn) {
            cancelFn();
        }
    }

    if (emitQtSignals && guard) {
        Q_EMIT sessionCountChanged();
    }
}

void ScreenCastPortal::teardownWayland()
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

void ScreenCastPortal::flushExplicitDisplay() const
{
    if (m_explicitDisplay && wl_display_get_error(m_explicitDisplay) == 0) {
        wl_display_flush(m_explicitDisplay);
    }
}

void ScreenCastPortal::setupOutputRegistry()
{
    if (!m_explicitDisplay || m_outputRegistry) {
        return;
    }
    m_outputRegistry = wl_display_get_registry(m_explicitDisplay);
    if (!m_outputRegistry) {
        return;
    }
    static constexpr struct wl_registry_listener kRegistryListener = makeScreenCastRegistryListener(
        &ScreenCastPortal::handleRegistryGlobal, &ScreenCastPortal::handleRegistryGlobalRemove);
    wl_registry_add_listener(m_outputRegistry, &kRegistryListener, this);
    flushExplicitDisplay();
}

void ScreenCastPortal::teardownOutputRegistry()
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

void ScreenCastPortal::bindOutputGlobal(uint32_t name, uint32_t version)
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
        std::min({version, kScreenCastMaxOutputVersion, static_cast<uint32_t>(wl_output_interface.version)});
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
        makeScreenCastOutputListener(&ScreenCastPortal::handleOutputGeometry, &ScreenCastPortal::handleOutputMode,
                                     &ScreenCastPortal::handleOutputDone, &ScreenCastPortal::handleOutputScale,
                                     &ScreenCastPortal::handleOutputName, &ScreenCastPortal::handleOutputDescription);
    wl_output_add_listener(proxy, &kOutputListener, entry.get());
    m_boundOutputs.push_back(std::move(entry));
    flushExplicitDisplay();
}

void ScreenCastPortal::removeOutputGlobal(uint32_t name)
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

void ScreenCastPortal::handleRegistryGlobal(void* data, struct wl_registry*, uint32_t name, const char* interface,
                                            uint32_t version)
{
    if (!data || !interface) {
        return;
    }
    auto* self = static_cast<ScreenCastPortal*>(data);
    if (std::strcmp(interface, wl_output_interface.name) == 0) {
        self->bindOutputGlobal(name, version);
    }
}

void ScreenCastPortal::handleRegistryGlobalRemove(void* data, struct wl_registry*, uint32_t name)
{
    if (!data) {
        return;
    }
    static_cast<ScreenCastPortal*>(data)->removeOutputGlobal(name);
}

void ScreenCastPortal::handleOutputGeometry(void* data, struct wl_output*, int32_t x, int32_t y, int32_t, int32_t,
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

void ScreenCastPortal::handleOutputMode(void* data, struct wl_output*, uint32_t flags, int32_t width, int32_t height,
                                        int32_t)
{
    if (!data || (flags & WL_OUTPUT_MODE_CURRENT) == 0 || width <= 0 || height <= 0) {
        return;
    }
    auto* entry = static_cast<BoundOutput*>(data);
    entry->modeWidth = width;
    entry->modeHeight = height;
}

void ScreenCastPortal::handleOutputDone(void* data, struct wl_output*)
{
    if (!data) {
        return;
    }
    static_cast<BoundOutput*>(data)->done = true;
}

void ScreenCastPortal::handleOutputScale(void* data, struct wl_output*, int32_t factor)
{
    if (!data || factor <= 0) {
        return;
    }
    static_cast<BoundOutput*>(data)->scale = factor;
}

void ScreenCastPortal::handleOutputName(void* data, struct wl_output*, const char* name)
{
    if (!data || !name) {
        return;
    }
    static_cast<BoundOutput*>(data)->name = QString::fromUtf8(name);
}

void ScreenCastPortal::handleOutputDescription(void*, struct wl_output*, const char*)
{
}

} // namespace PhosphorShellApp
