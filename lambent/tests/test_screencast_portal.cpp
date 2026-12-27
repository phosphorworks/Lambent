// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Unit tests for PhosphorShellApp::ScreenCastPortal over a private dbus-daemon,
// an in-process libwayland ext-image-copy-capture-v1 + ext-foreign-toplevel-list-v1
// server, and a fake ScreenCastStreamBackend. Covers introspection/properties,
// Monitor and Window capture happy paths, cursor_mode, multiple sources,
// persist_mode + restore_token/restore_data round-trips, frame pumping,
// pause/resume, BufferConstraints renegotiation, Request.Close cancellation,
// Session.Close cleanup, peer disconnect, capture stopped / stream error
// Session.Closed emission, validation/limits/timeouts, PortalDesktopHost
// coexistence, and isolated PipeWire backend failure handling.

#include "FileChooserPortal.h"
#include "IdleController.h"
#include "IdleHolds.h"
#include "InhibitPortal.h"
#include "PortalDesktopHost.h"
#include "ScreenCastPortal.h"
#include "ScreenshotPortal.h"

#include "ext-foreign-toplevel-list-v1-server-protocol.h"
#include "ext-image-capture-source-v1-server-protocol.h"
#include "ext-image-copy-capture-v1-server-protocol.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QList>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#include <wayland-client.h>
#include <wayland-server-protocol.h>
#include <wayland-server.h>

#include <poll.h>
#include <sys/socket.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

QVariantMap demarshalScreenCastTestMap(const QVariant& raw)
{
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        return raw.toMap();
    }
    if (raw.canConvert<QDBusArgument>()) {
        return qdbus_cast<QVariantMap>(raw.value<QDBusArgument>());
    }
    return {};
}

PhosphorShellApp::ScreenCastStreamList demarshalScreenCastTestStreams(const QVariant& raw)
{
    if (raw.metaType() == QMetaType::fromType<PhosphorShellApp::ScreenCastStreamList>()) {
        return raw.value<PhosphorShellApp::ScreenCastStreamList>();
    }
    if (raw.canConvert<QDBusArgument>()) {
        return qdbus_cast<PhosphorShellApp::ScreenCastStreamList>(raw.value<QDBusArgument>());
    }
    return {};
}

PhosphorShellApp::PortalPoint demarshalScreenCastTestPoint(const QVariant& raw)
{
    if (raw.metaType() == QMetaType::fromType<PhosphorShellApp::PortalPoint>()) {
        return raw.value<PhosphorShellApp::PortalPoint>();
    }
    if (raw.canConvert<QDBusArgument>()) {
        return qdbus_cast<PhosphorShellApp::PortalPoint>(raw.value<QDBusArgument>());
    }
    return {};
}

PhosphorShellApp::PortalRestoreData demarshalScreenCastTestRestoreData(const QVariant& raw)
{
    if (raw.metaType() == QMetaType::fromType<PhosphorShellApp::PortalRestoreData>()) {
        return raw.value<PhosphorShellApp::PortalRestoreData>();
    }
    if (raw.canConvert<QDBusArgument>()) {
        return qdbus_cast<PhosphorShellApp::PortalRestoreData>(raw.value<QDBusArgument>());
    }
    return {};
}

PhosphorShellApp::IdleController::PowerBackend noopScreenCastPowerBackend()
{
    return PhosphorShellApp::IdleController::PowerBackend{
        .isAvailable =
            []() {
                return false;
            },
        .setAllPower =
            [](bool) {
                return false;
            },
        .setOutputPower =
            [](const QString&, bool) {
                return false;
            },
    };
}

} // namespace

class SessionClosedReceiver final : public QObject
{
    Q_OBJECT

public:
    explicit SessionClosedReceiver(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    int count = 0;

public Q_SLOTS:
    void onClosed()
    {
        ++count;
    }
};

struct RecordedFrame
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    uint32_t wlShmFormat = 0;
    PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform transform =
        PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform::Normal;
    int64_t ptsNs = -1;
    uint32_t firstPixel = 0;
};

class FakeScreenCastStream final : public PhosphorShellApp::ScreenCastStream
{
    Q_OBJECT

public:
    FakeScreenCastStream(QString name, PhosphorShellApp::ScreenCastVideoFormat initialFormat, quint32 initialNodeId,
                         quint64 initialSerial = 0u, QObject* parent = nullptr)
        : ScreenCastStream(parent)
        , streamName(std::move(name))
        , currentFormat(initialFormat)
        , m_nodeId(initialNodeId)
        , m_pipewireSerial(initialSerial)
        , m_state(initialNodeId > 0u ? State::Paused : State::Connecting)
    {
    }

    quint32 nodeId() const override
    {
        return m_nodeId;
    }

    quint64 pipewireSerial() const override
    {
        return m_pipewireSerial;
    }

    State state() const override
    {
        return m_state;
    }

    void updateFormat(const PhosphorShellApp::ScreenCastVideoFormat& format) override
    {
        currentFormat = format;
        formatUpdates.push_back(format);
    }

    bool pushFrame(const PhosphorShellApp::ScreenCastFrameData& frame) override
    {
        if (m_stopped || m_state != State::Streaming || !frame.data || rejectNextPush) {
            return false;
        }
        uint32_t firstPx = 0;
        if (frame.width > 0 && frame.height > 0 && frame.stride >= 4u) {
            std::memcpy(&firstPx, frame.data, sizeof(firstPx));
        }
        pushedFrames.push_back(RecordedFrame{
            .width = frame.width,
            .height = frame.height,
            .stride = frame.stride,
            .wlShmFormat = frame.wlShmFormat,
            .transform = frame.transform,
            .ptsNs = frame.ptsNs,
            .firstPixel = firstPx,
        });
        return true;
    }

    void stop() override
    {
        m_stopped = true;
    }

    void emitNodeId(quint32 id, quint64 serial = 0u)
    {
        m_nodeId = id;
        if (serial > 0u) {
            m_pipewireSerial = serial;
        }
        Q_EMIT nodeIdReady(id);
    }

    void setState(State next)
    {
        if (m_state == next) {
            return;
        }
        m_state = next;
        Q_EMIT stateChanged(next);
    }

    void triggerError(const QString& message)
    {
        const QPointer<FakeScreenCastStream> guard(this);
        m_state = State::Error;
        Q_EMIT stateChanged(State::Error);
        if (guard) {
            Q_EMIT errorOccurred(message);
        }
    }

    QString streamName;
    PhosphorShellApp::ScreenCastVideoFormat currentFormat;
    std::vector<PhosphorShellApp::ScreenCastVideoFormat> formatUpdates;
    std::vector<RecordedFrame> pushedFrames;
    bool m_stopped = false;
    bool rejectNextPush = false;

private:
    quint32 m_nodeId = 0u;
    quint64 m_pipewireSerial = 0u;
    State m_state = State::Connecting;
};

class FakeScreenCastBackend final : public PhosphorShellApp::ScreenCastStreamBackend
{
public:
    std::unique_ptr<PhosphorShellApp::ScreenCastStream>
    createStream(const QString& name, const PhosphorShellApp::ScreenCastVideoFormat& initialFormat,
                 QObject* parent = nullptr) override
    {
        ++createCalls;
        if (failCreate) {
            return nullptr;
        }
        const quint32 id = deferNodeId ? 0u : nextNodeId++;
        const quint64 serial = (deferNodeId || !provideSerial) ? 0u : nextSerial++;
        auto stream = std::make_unique<FakeScreenCastStream>(name, initialFormat, id, serial, parent);
        streams.push_back(QPointer<FakeScreenCastStream>(stream.get()));
        return stream;
    }

    bool failCreate = false;
    bool deferNodeId = false;
    bool provideSerial = true;
    quint32 nextNodeId = 100u;
    quint64 nextSerial = 0x100000001ULL;
    int createCalls = 0;
    std::vector<QPointer<FakeScreenCastStream>> streams;
};

class FakeScreenCastCompositor
{
    Q_DISABLE_COPY_MOVE(FakeScreenCastCompositor)

public:
    struct OutputConfig
    {
        std::string name;
        int32_t x = 0;
        int32_t y = 0;
        int32_t modeWidth = 0;
        int32_t modeHeight = 0;
        int32_t scale = 1;
        int32_t transform = WL_OUTPUT_TRANSFORM_NORMAL;
    };

    struct ToplevelConfig
    {
        std::string identifier;
        std::string title;
        std::string appId;
    };

    struct OutputGlobalEntry
    {
        FakeScreenCastCompositor* comp = nullptr;
        wl_global* global = nullptr;
        OutputConfig config;
    };

    struct ToplevelRecord
    {
        FakeScreenCastCompositor* comp = nullptr;
        wl_resource* resource = nullptr;
        ToplevelConfig config;
    };

    struct SourceRecord
    {
        FakeScreenCastCompositor* comp = nullptr;
        wl_resource* resource = nullptr;
        bool isWindow = false;
        std::string targetId;
    };

    struct SessionRecord
    {
        FakeScreenCastCompositor* comp = nullptr;
        wl_resource* resource = nullptr;
        wl_resource* sourceRes = nullptr;
        bool isWindow = false;
        std::string targetId;
        uint32_t options = 0;
        wl_resource* activeFrame = nullptr;
    };

    struct FrameRecord
    {
        FakeScreenCastCompositor* comp = nullptr;
        SessionRecord* session = nullptr;
        wl_resource* resource = nullptr;
        wl_resource* attachedBuffer = nullptr;
        bool captured = false;
    };

    FakeScreenCastCompositor()
    {
        display = wl_display_create();
        if (!display) {
            qFatal("wl_display_create failed");
        }
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0) {
            qFatal("socketpair failed");
        }
        if (!wl_client_create(display, fds[0])) {
            qFatal("wl_client_create failed");
        }
        clientDisplay = wl_display_connect_to_fd(fds[1]);
        if (!clientDisplay) {
            qFatal("wl_display_connect_to_fd failed");
        }
        wl_display_init_shm(display);
        wl_display_add_shm_format(display, WL_SHM_FORMAT_ABGR8888);
        wl_display_add_shm_format(display, WL_SHM_FORMAT_XBGR8888);
    }

    ~FakeScreenCastCompositor()
    {
        shutdown();
        if (display) {
            wl_event_loop_dispatch(wl_display_get_event_loop(display), 0);
            wl_display_destroy_clients(display);
            withdrawAllGlobals();
            wl_display_destroy(display);
            display = nullptr;
        }
    }

    void addOutput(OutputConfig cfg)
    {
        auto entry = std::make_unique<OutputGlobalEntry>();
        entry->comp = this;
        entry->config = std::move(cfg);
        entry->global =
            wl_global_create(display, &wl_output_interface, 4, entry.get(), &FakeScreenCastCompositor::bindOutput);
        outputGlobals.push_back(std::move(entry));
    }

    void removeOutput(const std::string& name)
    {
        for (auto it = outputGlobals.begin(); it != outputGlobals.end();) {
            if (*it && (*it)->config.name == name) {
                if ((*it)->global) {
                    wl_global_destroy((*it)->global);
                    (*it)->global = nullptr;
                }
                it = outputGlobals.erase(it);
            } else {
                ++it;
            }
        }
    }

    void addToplevel(ToplevelConfig cfg)
    {
        toplevelConfigs.push_back(std::move(cfg));
        for (wl_resource* listRes : toplevelListResources) {
            if (listRes) {
                sendToplevelToList(listRes, toplevelConfigs.back());
            }
        }
    }

    void advertiseCaptureGlobals(bool withToplevels = true)
    {
        if (!outputSourceGlobal) {
            outputSourceGlobal = wl_global_create(display, &ext_output_image_capture_source_manager_v1_interface, 1,
                                                  this, &FakeScreenCastCompositor::bindOutputSourceMgr);
        }
        if (withToplevels && !toplevelSourceGlobal) {
            toplevelSourceGlobal =
                wl_global_create(display, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1, this,
                                 &FakeScreenCastCompositor::bindToplevelSourceMgr);
        }
        if (withToplevels && !toplevelListGlobal) {
            toplevelListGlobal = wl_global_create(display, &ext_foreign_toplevel_list_v1_interface, 1, this,
                                                  &FakeScreenCastCompositor::bindToplevelList);
        }
        if (!captureManagerGlobal) {
            captureManagerGlobal = wl_global_create(display, &ext_image_copy_capture_manager_v1_interface, 1, this,
                                                    &FakeScreenCastCompositor::bindCaptureMgr);
        }
    }

    void withdrawAllGlobals()
    {
        if (captureManagerGlobal) {
            wl_global_destroy(captureManagerGlobal);
            captureManagerGlobal = nullptr;
        }
        if (toplevelListGlobal) {
            wl_global_destroy(toplevelListGlobal);
            toplevelListGlobal = nullptr;
        }
        if (toplevelSourceGlobal) {
            wl_global_destroy(toplevelSourceGlobal);
            toplevelSourceGlobal = nullptr;
        }
        if (outputSourceGlobal) {
            wl_global_destroy(outputSourceGlobal);
            outputSourceGlobal = nullptr;
        }
        for (std::unique_ptr<OutputGlobalEntry>& entry : outputGlobals) {
            if (entry && entry->global) {
                wl_global_destroy(entry->global);
                entry->global = nullptr;
            }
        }
        outputGlobals.clear();
    }

    [[nodiscard]] bool pump(int rounds = 8)
    {
        if (!clientDisplay || !display) {
            return false;
        }
        for (int round = 0; round < rounds; ++round) {
            wl_display_flush(clientDisplay);
            wl_event_loop_dispatch(wl_display_get_event_loop(display), 0);
            wl_display_flush_clients(display);
            bool failed = false;
            while (wl_display_prepare_read(clientDisplay) != 0) {
                if (wl_display_dispatch_pending(clientDisplay) < 0) {
                    failed = true;
                    break;
                }
            }
            if (failed) {
                break;
            }
            pollfd fd{wl_display_get_fd(clientDisplay), POLLIN, 0};
            if (poll(&fd, 1, 0) > 0) {
                if (wl_display_read_events(clientDisplay) < 0) {
                    break;
                }
            } else {
                wl_display_cancel_read(clientDisplay);
            }
            if (wl_display_dispatch_pending(clientDisplay) < 0) {
                break;
            }
        }
        return wl_display_get_error(clientDisplay) == 0;
    }

    void sendSessionConstraints(SessionRecord* session, uint32_t width, uint32_t height,
                                const QList<uint32_t>& shmFormats = {WL_SHM_FORMAT_ARGB8888, WL_SHM_FORMAT_XRGB8888})
    {
        if (!session || !session->resource) {
            return;
        }
        ext_image_copy_capture_session_v1_send_buffer_size(session->resource, width, height);
        for (const uint32_t fmt : shmFormats) {
            ext_image_copy_capture_session_v1_send_shm_format(session->resource, fmt);
        }
        ext_image_copy_capture_session_v1_send_done(session->resource);
    }

    void fillFrameAndReady(FrameRecord* frame, const std::function<uint32_t(int32_t, int32_t)>& pixelFn,
                           uint64_t ptsSec = 12, uint32_t ptsNsec = 345678900u,
                           uint32_t transform = WL_OUTPUT_TRANSFORM_NORMAL)
    {
        if (!frame || !frame->resource) {
            return;
        }
        if (frame->attachedBuffer) {
            if (wl_shm_buffer* shmBuf = wl_shm_buffer_get(frame->attachedBuffer)) {
                wl_shm_buffer_begin_access(shmBuf);
                const int32_t w = wl_shm_buffer_get_width(shmBuf);
                const int32_t h = wl_shm_buffer_get_height(shmBuf);
                const int32_t stride = wl_shm_buffer_get_stride(shmBuf);
                auto* base = static_cast<uint8_t*>(wl_shm_buffer_get_data(shmBuf));
                for (int32_t y = 0; y < h; ++y) {
                    uint8_t* rowBytes = base + static_cast<std::size_t>(y) * stride;
                    for (int32_t x = 0; x < w; ++x) {
                        const uint32_t px = pixelFn(x, y);
                        std::memcpy(rowBytes + static_cast<std::size_t>(x) * sizeof(uint32_t), &px, sizeof(px));
                    }
                }
                wl_shm_buffer_end_access(shmBuf);
            }
        }
        ext_image_copy_capture_frame_v1_send_transform(frame->resource, transform);
        ext_image_copy_capture_frame_v1_send_presentation_time(frame->resource, static_cast<uint32_t>(ptsSec >> 32),
                                                               static_cast<uint32_t>(ptsSec & 0xffffffffu), ptsNsec);
        ext_image_copy_capture_frame_v1_send_ready(frame->resource);
    }

    void failFrame(FrameRecord* frame, uint32_t reason)
    {
        if (frame && frame->resource) {
            ext_image_copy_capture_frame_v1_send_failed(frame->resource, reason);
        }
    }

    void stopSession(SessionRecord* session)
    {
        if (session && session->resource) {
            ext_image_copy_capture_session_v1_send_stopped(session->resource);
        }
    }

    wl_display* display = nullptr;
    wl_display* clientDisplay = nullptr;

    wl_global* outputSourceGlobal = nullptr;
    wl_global* toplevelSourceGlobal = nullptr;
    wl_global* toplevelListGlobal = nullptr;
    wl_global* captureManagerGlobal = nullptr;
    std::vector<std::unique_ptr<OutputGlobalEntry>> outputGlobals;
    std::vector<ToplevelConfig> toplevelConfigs;
    std::vector<wl_resource*> toplevelListResources;
    std::vector<std::unique_ptr<ToplevelRecord>> toplevels;

    std::vector<std::unique_ptr<SourceRecord>> sources;
    std::vector<std::unique_ptr<SessionRecord>> sessions;
    std::vector<std::unique_ptr<FrameRecord>> frames;

    int sourcesCreated = 0;
    int sourcesDestroyed = 0;
    int sessionsCreated = 0;
    int sessionsDestroyed = 0;
    int framesCreated = 0;
    int framesDestroyed = 0;
    int captureRequests = 0;

private:
    struct BoundOutputResourceData
    {
        std::string name;
    };

    void shutdown()
    {
        if (clientDisplay) {
            wl_display_disconnect(clientDisplay);
            clientDisplay = nullptr;
        }
    }

    void sendToplevelToList(wl_resource* listRes, const ToplevelConfig& cfg)
    {
        wl_resource* handleRes =
            wl_resource_create(wl_resource_get_client(listRes), &ext_foreign_toplevel_handle_v1_interface, 1, 0);
        auto rec = std::make_unique<ToplevelRecord>(ToplevelRecord{this, handleRes, cfg});
        ToplevelRecord* raw = rec.get();
        toplevels.push_back(std::move(rec));
        static constexpr struct ext_foreign_toplevel_handle_v1_interface kHandleImpl = {
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(handleRes, &kHandleImpl, raw, [](wl_resource* r) {
            if (auto* tr = static_cast<ToplevelRecord*>(wl_resource_get_user_data(r))) {
                tr->resource = nullptr;
            }
        });
        ext_foreign_toplevel_list_v1_send_toplevel(listRes, handleRes);
        ext_foreign_toplevel_handle_v1_send_identifier(handleRes, cfg.identifier.c_str());
        ext_foreign_toplevel_handle_v1_send_title(handleRes, cfg.title.c_str());
        ext_foreign_toplevel_handle_v1_send_app_id(handleRes, cfg.appId.c_str());
        ext_foreign_toplevel_handle_v1_send_done(handleRes);
    }

    static void bindOutput(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* entry = static_cast<OutputGlobalEntry*>(data);
        wl_resource* res = wl_resource_create(wlClient, &wl_output_interface, static_cast<int>(version), id);
        auto* resData = new BoundOutputResourceData{entry->config.name};
        static constexpr struct wl_output_interface kOutputImpl = {
            .release =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kOutputImpl, resData, [](wl_resource* r) {
            delete static_cast<BoundOutputResourceData*>(wl_resource_get_user_data(r));
        });
        wl_output_send_geometry(res, entry->config.x, entry->config.y, 300, 200, WL_OUTPUT_SUBPIXEL_UNKNOWN, "Phosphor",
                                "TestOutput", entry->config.transform);
        if (entry->config.modeWidth > 0 && entry->config.modeHeight > 0) {
            wl_output_send_mode(res, WL_OUTPUT_MODE_CURRENT, entry->config.modeWidth, entry->config.modeHeight, 60000);
        }
        if (version >= WL_OUTPUT_SCALE_SINCE_VERSION) {
            wl_output_send_scale(res, entry->config.scale);
        }
        if (version >= WL_OUTPUT_NAME_SINCE_VERSION && !entry->config.name.empty()) {
            wl_output_send_name(res, entry->config.name.c_str());
        }
        if (version >= WL_OUTPUT_DONE_SINCE_VERSION) {
            wl_output_send_done(res);
        }
    }

    static void bindToplevelList(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* self = static_cast<FakeScreenCastCompositor*>(data);
        wl_resource* res =
            wl_resource_create(wlClient, &ext_foreign_toplevel_list_v1_interface, static_cast<int>(version), id);
        static constexpr struct ext_foreign_toplevel_list_v1_interface kListImpl = {
            .stop =
                [](wl_client*, wl_resource* r) {
                    ext_foreign_toplevel_list_v1_send_finished(r);
                },
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kListImpl, self, [](wl_resource* r) {
            if (auto* comp = static_cast<FakeScreenCastCompositor*>(wl_resource_get_user_data(r))) {
                std::erase(comp->toplevelListResources, r);
            }
        });
        self->toplevelListResources.push_back(res);
        for (const ToplevelConfig& cfg : self->toplevelConfigs) {
            self->sendToplevelToList(res, cfg);
        }
    }

    static void bindOutputSourceMgr(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* self = static_cast<FakeScreenCastCompositor*>(data);
        wl_resource* res = wl_resource_create(wlClient, &ext_output_image_capture_source_manager_v1_interface,
                                              static_cast<int>(version), id);
        static constexpr struct ext_output_image_capture_source_manager_v1_interface kImpl = {
            .create_source = &FakeScreenCastCompositor::handleCreateOutputSource,
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kImpl, self, nullptr);
    }

    static void bindToplevelSourceMgr(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* self = static_cast<FakeScreenCastCompositor*>(data);
        wl_resource* res = wl_resource_create(wlClient, &ext_foreign_toplevel_image_capture_source_manager_v1_interface,
                                              static_cast<int>(version), id);
        static constexpr struct ext_foreign_toplevel_image_capture_source_manager_v1_interface kImpl = {
            .create_source = &FakeScreenCastCompositor::handleCreateToplevelSource,
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kImpl, self, nullptr);
    }

    static void handleCreateOutputSource(wl_client* wlClient, wl_resource* mgrRes, uint32_t sourceId,
                                         wl_resource* outputRes)
    {
        auto* self = static_cast<FakeScreenCastCompositor*>(wl_resource_get_user_data(mgrRes));
        wl_resource* srcRes = wl_resource_create(wlClient, &ext_image_capture_source_v1_interface, 1, sourceId);
        std::string outName;
        if (auto* outData = static_cast<BoundOutputResourceData*>(wl_resource_get_user_data(outputRes))) {
            outName = outData->name;
        }
        auto rec = std::make_unique<SourceRecord>(SourceRecord{self, srcRes, false, outName});
        SourceRecord* raw = rec.get();
        self->sources.push_back(std::move(rec));
        static constexpr struct ext_image_capture_source_v1_interface kSrcImpl = {
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(srcRes, &kSrcImpl, raw, [](wl_resource* r) {
            auto* sr = static_cast<SourceRecord*>(wl_resource_get_user_data(r));
            if (sr && sr->comp) {
                sr->resource = nullptr;
                ++sr->comp->sourcesDestroyed;
            }
        });
        ++self->sourcesCreated;
    }

    static void handleCreateToplevelSource(wl_client* wlClient, wl_resource* mgrRes, uint32_t sourceId,
                                           wl_resource* toplevelRes)
    {
        auto* self = static_cast<FakeScreenCastCompositor*>(wl_resource_get_user_data(mgrRes));
        wl_resource* srcRes = wl_resource_create(wlClient, &ext_image_capture_source_v1_interface, 1, sourceId);
        std::string tlId;
        if (auto* tlRec = static_cast<ToplevelRecord*>(wl_resource_get_user_data(toplevelRes))) {
            tlId = tlRec->config.identifier;
        }
        auto rec = std::make_unique<SourceRecord>(SourceRecord{self, srcRes, true, tlId});
        SourceRecord* raw = rec.get();
        self->sources.push_back(std::move(rec));
        static constexpr struct ext_image_capture_source_v1_interface kSrcImpl = {
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(srcRes, &kSrcImpl, raw, [](wl_resource* r) {
            auto* sr = static_cast<SourceRecord*>(wl_resource_get_user_data(r));
            if (sr && sr->comp) {
                sr->resource = nullptr;
                ++sr->comp->sourcesDestroyed;
            }
        });
        ++self->sourcesCreated;
    }

    static void bindCaptureMgr(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* self = static_cast<FakeScreenCastCompositor*>(data);
        wl_resource* res =
            wl_resource_create(wlClient, &ext_image_copy_capture_manager_v1_interface, static_cast<int>(version), id);
        static constexpr struct ext_image_copy_capture_manager_v1_interface kImpl = {
            .create_session = &FakeScreenCastCompositor::handleCreateSession,
            .create_pointer_cursor_session =
                [](wl_client*, wl_resource* mgr, uint32_t, wl_resource*, wl_resource*) {
                    wl_resource_post_error(mgr, EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_ERROR_INVALID_OPTION, "unused");
                },
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kImpl, self, nullptr);
    }

    static void handleCreateSession(wl_client* wlClient, wl_resource* mgrRes, uint32_t sessionId,
                                    wl_resource* sourceRes, uint32_t options)
    {
        auto* self = static_cast<FakeScreenCastCompositor*>(wl_resource_get_user_data(mgrRes));
        wl_resource* sessRes = wl_resource_create(wlClient, &ext_image_copy_capture_session_v1_interface, 1, sessionId);
        bool isWin = false;
        std::string targetId;
        if (auto* sr = static_cast<SourceRecord*>(wl_resource_get_user_data(sourceRes))) {
            isWin = sr->isWindow;
            targetId = sr->targetId;
        }
        auto rec =
            std::make_unique<SessionRecord>(SessionRecord{self, sessRes, sourceRes, isWin, targetId, options, nullptr});
        SessionRecord* raw = rec.get();
        self->sessions.push_back(std::move(rec));

        static constexpr struct ext_image_copy_capture_session_v1_interface kSessImpl = {
            .create_frame = &FakeScreenCastCompositor::handleCreateFrame,
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(sessRes, &kSessImpl, raw, [](wl_resource* r) {
            auto* sr = static_cast<SessionRecord*>(wl_resource_get_user_data(r));
            if (sr && sr->comp) {
                sr->resource = nullptr;
                ++sr->comp->sessionsDestroyed;
            }
        });
        ++self->sessionsCreated;
    }

    static void handleCreateFrame(wl_client* wlClient, wl_resource* sessRes, uint32_t frameId)
    {
        auto* session = static_cast<SessionRecord*>(wl_resource_get_user_data(sessRes));
        if (session->activeFrame) {
            wl_resource_post_error(sessRes, EXT_IMAGE_COPY_CAPTURE_SESSION_V1_ERROR_DUPLICATE_FRAME, "duplicate frame");
            return;
        }
        wl_resource* frameRes = wl_resource_create(wlClient, &ext_image_copy_capture_frame_v1_interface, 1, frameId);
        auto rec = std::make_unique<FrameRecord>(FrameRecord{session->comp, session, frameRes, nullptr, false});
        FrameRecord* raw = rec.get();
        session->activeFrame = frameRes;
        session->comp->frames.push_back(std::move(rec));

        static constexpr struct ext_image_copy_capture_frame_v1_interface kFrameImpl = {
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
            .attach_buffer = &FakeScreenCastCompositor::handleAttachBuffer,
            .damage_buffer = &FakeScreenCastCompositor::handleDamageBuffer,
            .capture = &FakeScreenCastCompositor::handleCapture,
        };
        wl_resource_set_implementation(frameRes, &kFrameImpl, raw, [](wl_resource* r) {
            auto* fr = static_cast<FrameRecord*>(wl_resource_get_user_data(r));
            if (fr) {
                if (fr->session && fr->session->activeFrame == r) {
                    fr->session->activeFrame = nullptr;
                }
                fr->resource = nullptr;
                if (fr->comp) {
                    ++fr->comp->framesDestroyed;
                }
            }
        });
        ++session->comp->framesCreated;
    }

    static void handleAttachBuffer(wl_client*, wl_resource* frameRes, wl_resource* bufferRes)
    {
        auto* fr = static_cast<FrameRecord*>(wl_resource_get_user_data(frameRes));
        fr->attachedBuffer = bufferRes;
    }

    static void handleDamageBuffer(wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t)
    {
    }

    static void handleCapture(wl_client*, wl_resource* frameRes)
    {
        auto* fr = static_cast<FrameRecord*>(wl_resource_get_user_data(frameRes));
        fr->captured = true;
        ++fr->comp->captureRequests;
    }
};

class TestScreenCastPortal final : public QObject
{
    Q_OBJECT

private:
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<QDBusConnection> m_otherClient;
    std::unique_ptr<PhosphorShellApp::ScreenCastPortal> m_portal;
    FakeScreenCastBackend* m_backend = nullptr;

    const QString m_serviceName = QStringLiteral("org.freedesktop.impl.portal.desktop.testscreencast");

    QDBusMessage waitForPending(QDBusPendingCall& pending, int timeoutMs = 3000)
    {
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finished(&watcher, &QDBusPendingCallWatcher::finished);
        if (!watcher.isFinished()) {
            finished.wait(timeoutMs);
        }
        return pending.reply();
    }

    bool waitForWayland(FakeScreenCastCompositor& comp, const std::function<bool()>& pred, int timeoutMs = 2000)
    {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            (void)comp.pump();
            if (pred()) {
                return true;
            }
            QTest::qWait(5);
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        (void)comp.pump();
        return pred();
    }

    QDBusMessage callBlocking(QDBusConnection& conn, const QDBusMessage& msg, int timeoutMs = 3000)
    {
        QDBusPendingCall pending = conn.asyncCall(msg);
        return waitForPending(pending, timeoutMs);
    }

    QDBusMessage createSession(QDBusConnection& conn, const QString& handlePath, const QString& sessionHandle,
                               const QString& appId = QStringLiteral("org.example.App"),
                               const QVariantMap& options = {})
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface),
            QStringLiteral("CreateSession"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QVariant::fromValue(QDBusObjectPath(sessionHandle))
            << appId << options;
        return callBlocking(conn, msg);
    }

    QDBusMessage selectSources(QDBusConnection& conn, const QString& handlePath, const QString& sessionHandle,
                               const QVariantMap& options = {},
                               const QString& appId = QStringLiteral("org.example.App"))
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface),
            QStringLiteral("SelectSources"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QVariant::fromValue(QDBusObjectPath(sessionHandle))
            << appId << options;
        return callBlocking(conn, msg);
    }

    QDBusPendingCall startSessionAsync(QDBusConnection& conn, const QString& handlePath, const QString& sessionHandle,
                                       const QVariantMap& options = {},
                                       const QString& appId = QStringLiteral("org.example.App"),
                                       const QString& parentWindow = QStringLiteral("wayland:w1"))
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface), QStringLiteral("Start"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QVariant::fromValue(QDBusObjectPath(sessionHandle))
            << appId << parentWindow << options;
        return conn.asyncCall(msg);
    }

    QDBusMessage callRequestClose(QDBusConnection& conn, const QString& handlePath)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, handlePath, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kRequestInterface),
            QStringLiteral("Close"));
        return callBlocking(conn, msg);
    }

    QDBusMessage callSessionClose(QDBusConnection& conn, const QString& sessionHandle)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, sessionHandle, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kSessionInterface),
            QStringLiteral("Close"));
        return callBlocking(conn, msg);
    }

    static bool verifyPortalReply(const QDBusMessage& reply, quint32 expectedResponse,
                                  QVariantMap* outResults = nullptr)
    {
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().size() < 2) {
            return false;
        }
        if (reply.arguments().at(0).toUInt() != expectedResponse) {
            return false;
        }
        if (outResults) {
            *outResults = demarshalScreenCastTestMap(reply.arguments().at(1));
        }
        return true;
    }

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        QVERIFY(!m_address.isEmpty());
    }

    void init()
    {
        m_service = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("screencast-service")));
        m_client = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("screencast-client")));
        m_otherClient = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("screencast-other-client")));
        QVERIFY(m_service->isConnected());
        QVERIFY(m_client->isConnected());
        QVERIFY(m_otherClient->isConnected());

        m_portal = std::make_unique<PhosphorShellApp::ScreenCastPortal>(*m_service, m_serviceName);
        auto backend = std::make_unique<FakeScreenCastBackend>();
        m_backend = backend.get();
        m_portal->setStreamBackend(std::move(backend));
        m_portal->setFrameIntervalMs(0);
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_portal->isRegistered());
    }

    void cleanup()
    {
        m_backend = nullptr;
        m_portal.reset();
        m_otherClient.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("screencast-other-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("screencast-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("screencast-service"));
    }

    void cleanupTestCase()
    {
        if (m_daemon.state() != QProcess::NotRunning) {
            m_daemon.terminate();
            if (!m_daemon.waitForFinished(3000)) {
                m_daemon.kill();
                m_daemon.waitForFinished(1000);
            }
        }
    }

    void introspectionAndProperties()
    {
        QDBusMessage introspect = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"));
        const QDBusMessage xmlReply = callBlocking(*m_client, introspect);
        QCOMPARE(xmlReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!xmlReply.arguments().isEmpty());
        const QString xml = xmlReply.arguments().at(0).toString();
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.ScreenCast")));
        QVERIFY(xml.contains(QLatin1String("CreateSession")));
        QVERIFY(xml.contains(QLatin1String("SelectSources")));
        QVERIFY(xml.contains(QLatin1String("Start")));
        QVERIFY(xml.contains(QLatin1String("AvailableSourceTypes")));
        QVERIFY(xml.contains(QLatin1String("AvailableCursorModes")));
        QVERIFY(xml.contains(QLatin1String("version")));

        auto getProp = [&](const QString& propName) {
            QDBusMessage msg = QDBusMessage::createMethodCall(
                m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath),
                QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
            msg << QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface) << propName;
            return callBlocking(*m_client, msg);
        };

        const QDBusMessage typesReply = getProp(QStringLiteral("AvailableSourceTypes"));
        QCOMPARE(typesReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!typesReply.arguments().isEmpty());
        QCOMPARE(typesReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        const QDBusMessage cursorReply = getProp(QStringLiteral("AvailableCursorModes"));
        QCOMPARE(cursorReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!cursorReply.arguments().isEmpty());
        QCOMPARE(cursorReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        const QDBusMessage verReply = getProp(QStringLiteral("version"));
        QCOMPARE(verReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!verReply.arguments().isEmpty());
        QCOMPARE(verReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 6u);

        QDBusMessage getAll = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
        getAll << QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface);
        const QDBusMessage allReply = callBlocking(*m_client, getAll);
        QCOMPARE(allReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!allReply.arguments().isEmpty());
        const QVariantMap allProps = demarshalScreenCastTestMap(allReply.arguments().at(0));
        QCOMPARE(allProps.value(QStringLiteral("AvailableSourceTypes")).toUInt(), 3u);
        QCOMPARE(allProps.value(QStringLiteral("AvailableCursorModes")).toUInt(), 3u);
        QCOMPARE(allProps.value(QStringLiteral("version")).toUInt(), 6u);

        QDBusMessage setMsg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Set"));
        setMsg << QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface)
               << QStringLiteral("version") << QVariant::fromValue(QDBusVariant(99u));
        const QDBusMessage setReply = callBlocking(*m_client, setMsg);
        QCOMPARE(setReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(setReply.errorName(), QDBusError::errorString(QDBusError::PropertyReadOnly));
    }

    void monitorHappyPathAndHiddenCursorMode()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 100,
            .y = 50,
            .modeWidth = 1920,
            .modeHeight = 1080,
            .scale = 2,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());
        QVERIFY(m_portal->canCapture());

        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/s1");
        QVariantMap createRes;
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/r1"), sessionPath), 0u,
            &createRes));
        QVERIFY(!createRes.value(QStringLiteral("session_id")).toString().isEmpty());
        QCOMPARE(m_portal->sessionCount(), 1);

        // Verify Session properties on sessionHandle.
        QDBusMessage sessVer = QDBusMessage::createMethodCall(
            m_serviceName, sessionPath, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        sessVer << QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kSessionInterface)
                << QStringLiteral("version");
        const QDBusMessage sessVerReply = callBlocking(*m_client, sessVer);
        QCOMPARE(sessVerReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!sessVerReply.arguments().isEmpty());
        QCOMPARE(sessVerReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 1u);

        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/r2"), sessionPath,
                          QVariantMap{{QStringLiteral("types"), 1u}, {QStringLiteral("cursor_mode"), 1u}}),
            0u));

        QDBusPendingCall startCall =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/r3"), sessionPath);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return !comp.sessions.empty();
        }));
        QCOMPARE(comp.sessions.size(), std::size_t{1});
        QCOMPARE(comp.sessions[0]->isWindow, false);
        QCOMPARE(comp.sessions[0]->targetId, std::string("DP-1"));
        QCOMPARE(comp.sessions[0]->options, 0u); // Hidden cursor: PaintCursors NOT set

        comp.sendSessionConstraints(comp.sessions[0].get(), 1920, 1080);
        QVERIFY(comp.pump());

        QVariantMap results;
        QVERIFY(verifyPortalReply(waitForPending(startCall), 0u, &results));
        const PhosphorShellApp::ScreenCastStreamList streams =
            demarshalScreenCastTestStreams(results.value(QStringLiteral("streams")));
        QCOMPARE(streams.size(), 1);
        QCOMPARE(streams[0].nodeId, 100u);
        QCOMPARE(demarshalScreenCastTestPoint(streams[0].properties.value(QStringLiteral("position"))),
                 (PhosphorShellApp::PortalPoint{100, 50}));
        QCOMPARE(demarshalScreenCastTestPoint(streams[0].properties.value(QStringLiteral("size"))),
                 (PhosphorShellApp::PortalPoint{960, 540})); // logical size (1920x1080 / scale 2)
        QCOMPARE(streams[0].properties.value(QStringLiteral("source_type")).toUInt(), 1u);
        QCOMPARE(streams[0].properties.value(QStringLiteral("mapping_id")).toString(), QStringLiteral("monitor:DP-1"));
        const QVariant serialVar = streams[0].properties.value(QStringLiteral("pipewire-serial"));
        QCOMPARE(serialVar.metaType().id(), static_cast<int>(QMetaType::ULongLong));
        QCOMPARE(serialVar.toULongLong(), quint64{0x100000001ULL});

        const QDBusMessage closeReply = callSessionClose(*m_client, sessionPath);
        QCOMPARE(closeReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(comp.pump());
        QCOMPARE(m_portal->sessionCount(), 0);
        QCOMPARE(comp.sessionsDestroyed, 1);
        QCOMPARE(comp.sourcesDestroyed, 1);
    }

    void windowHappyPathAndEmbeddedCursorMode()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addToplevel(FakeScreenCastCompositor::ToplevelConfig{
            .identifier = "win-42",
            .title = "Editor",
            .appId = "org.example.Editor",
        });
        comp.advertiseCaptureGlobals(/*withToplevels=*/true);

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/win1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/wr1"), sessionPath), 0u));

        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/wr2"), sessionPath,
                          QVariantMap{{QStringLiteral("types"), 2u}, {QStringLiteral("cursor_mode"), 2u}}),
            0u));

        QDBusPendingCall startCall =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/wr3"), sessionPath);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return !comp.sessions.empty();
        }));
        QCOMPARE(comp.sessions.size(), std::size_t{1});
        QCOMPARE(comp.sessions[0]->isWindow, true);
        QCOMPARE(comp.sessions[0]->targetId, std::string("win-42"));
        QCOMPARE(comp.sessions[0]->options,
                 static_cast<uint32_t>(EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS));

        comp.sendSessionConstraints(comp.sessions[0].get(), 800, 600);
        QVERIFY(comp.pump());

        QVariantMap results;
        QVERIFY(verifyPortalReply(waitForPending(startCall), 0u, &results));
        const PhosphorShellApp::ScreenCastStreamList streams =
            demarshalScreenCastTestStreams(results.value(QStringLiteral("streams")));
        QCOMPARE(streams.size(), 1);
        QCOMPARE(streams[0].nodeId, 100u);
        QCOMPARE(demarshalScreenCastTestPoint(streams[0].properties.value(QStringLiteral("position"))),
                 (PhosphorShellApp::PortalPoint{0, 0}));
        QCOMPARE(demarshalScreenCastTestPoint(streams[0].properties.value(QStringLiteral("size"))),
                 (PhosphorShellApp::PortalPoint{800, 600}));
        QCOMPARE(streams[0].properties.value(QStringLiteral("source_type")).toUInt(), 2u);
    }

    void multipleSourcesAndPersistRestoreRoundTrip()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 1280,
            .modeHeight = 720,
            .scale = 1,
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "HDMI-A-1",
            .x = 1280,
            .y = 0,
            .modeWidth = 1920,
            .modeHeight = 1080,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // 1. multiple = true deterministic selection returns both outputs.
        const QString multiSession = QStringLiteral("/org/freedesktop/portal/desktop/session/multi");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/m1"), multiSession), 0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/m2"), multiSession,
                          QVariantMap{{QStringLiteral("types"), 1u}, {QStringLiteral("multiple"), true}}),
            0u));

        QDBusPendingCall multiStart =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/m3"), multiSession);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{2};
        }));
        comp.sendSessionConstraints(comp.sessions[0].get(), 1280, 720);
        comp.sendSessionConstraints(comp.sessions[1].get(), 1920, 1080);
        QVERIFY(comp.pump());

        QVariantMap multiResults;
        QVERIFY(verifyPortalReply(waitForPending(multiStart), 0u, &multiResults));
        const PhosphorShellApp::ScreenCastStreamList multiStreams =
            demarshalScreenCastTestStreams(multiResults.value(QStringLiteral("streams")));
        QCOMPARE(multiStreams.size(), 2);
        QVERIFY(multiStreams[0].nodeId != multiStreams[1].nodeId);
        callSessionClose(*m_client, multiSession);
        QVERIFY(comp.pump());

        // 2. persist_mode = 2 with interactive picker selecting HDMI-A-1 returns restore_token & restore_data.
        int pickerCalls = 0;
        auto clearPicker = qScopeGuard([this]() {
            m_portal->setSourcePicker({});
            m_portal->abortAll();
        });
        m_portal->setSourcePicker([&pickerCalls](const PhosphorShellApp::ScreenCastPortal::SourcePickRequest& req,
                                                 PhosphorShellApp::ScreenCastPortal::SourcePickerFinish finish)
                                      -> PhosphorShellApp::ScreenCastPortal::SourcePickerCancel {
            ++pickerCalls;
            Q_UNUSED(req);
            finish(0u, {{PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, QStringLiteral("HDMI-A-1")}});
            return {};
        });

        const QString persistSession = QStringLiteral("/org/freedesktop/portal/desktop/session/persist1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/p1"), persistSession),
            0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/p2"), persistSession,
                          QVariantMap{{QStringLiteral("types"), 1u}, {QStringLiteral("persist_mode"), 2u}}),
            0u));

        QDBusPendingCall pStart =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/p3"), persistSession);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{3};
        }));
        QCOMPARE(comp.sessions[2]->targetId, std::string("HDMI-A-1"));
        comp.sendSessionConstraints(comp.sessions[2].get(), 1920, 1080);
        QVERIFY(comp.pump());

        QVariantMap pResults;
        QVERIFY(verifyPortalReply(waitForPending(pStart), 0u, &pResults));
        QCOMPARE(pickerCalls, 1);
        QCOMPARE(pResults.value(QStringLiteral("persist_mode")).toUInt(), 2u);
        const QString restoreToken = pResults.value(QStringLiteral("restore_token")).toString();
        QVERIFY(!restoreToken.isEmpty());
        const PhosphorShellApp::PortalRestoreData restoreData =
            demarshalScreenCastTestRestoreData(pResults.value(QStringLiteral("restore_data")));
        QCOMPARE(restoreData.vendor, QStringLiteral("Lambent"));
        QCOMPARE(restoreData.version, 1u);
        const QVariantMap restorePayload = demarshalScreenCastTestMap(restoreData.data.variant());
        QCOMPARE(restorePayload.value(QStringLiteral("app_id")).toString(), QStringLiteral("org.example.App"));
        QCOMPARE(restorePayload.value(QStringLiteral("token")).toString(), restoreToken);
        QCOMPARE(restorePayload.value(QStringLiteral("sources")).toStringList(),
                 QStringList{QStringLiteral("monitor:HDMI-A-1")});
        callSessionClose(*m_client, persistSession);
        QVERIFY(comp.pump());

        // 3. Second session passes restore_token -> restores HDMI-A-1 WITHOUT invoking picker!
        const QString restoreSession = QStringLiteral("/org/freedesktop/portal/desktop/session/restore1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/rt1"), restoreSession),
            0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/rt2"), restoreSession,
                          QVariantMap{{QStringLiteral("types"), 1u}, {QStringLiteral("restore_token"), restoreToken}}),
            0u));

        QDBusPendingCall rtStart =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/rt3"), restoreSession);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{4};
        }));
        QCOMPARE(comp.sessions[3]->targetId, std::string("HDMI-A-1"));
        QCOMPARE(pickerCalls, 1); // picker was bypassed by restore_token
        comp.sendSessionConstraints(comp.sessions[3].get(), 1920, 1080);
        QVERIFY(comp.pump());

        QVERIFY(verifyPortalReply(waitForPending(rtStart), 0u));
        callSessionClose(*m_client, restoreSession);
        QVERIFY(comp.pump());

        // 4. Third session passes restore_data (suv) -> also restores HDMI-A-1 without picker!
        const QString restoreDataSession = QStringLiteral("/org/freedesktop/portal/desktop/session/restore2");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/rd1"), restoreDataSession),
            0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/rd2"), restoreDataSession,
                          QVariantMap{{QStringLiteral("types"), 1u},
                                      {QStringLiteral("restore_data"), QVariant::fromValue(restoreData)}}),
            0u));

        QDBusPendingCall rdStart = startSessionAsync(
            *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/rd3"), restoreDataSession);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{5};
        }));
        QCOMPARE(comp.sessions[4]->targetId, std::string("HDMI-A-1"));
        QCOMPARE(pickerCalls, 1);
        comp.sendSessionConstraints(comp.sessions[4].get(), 1920, 1080);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(rdStart), 0u));
    }

    void framePumpPauseResumeAndBufferConstraintsRenegotiation()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 64,
            .modeHeight = 48,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/pump1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/f1"), sessionPath), 0u));
        QDBusPendingCall startCall =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/f2"), sessionPath);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{1};
        }));
        comp.sendSessionConstraints(comp.sessions[0].get(), 64, 48);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(startCall), 0u));

        QCOMPARE(m_backend->streams.size(), std::size_t{1});
        FakeScreenCastStream* fakeStream = m_backend->streams[0].data();
        QVERIFY(fakeStream != nullptr);

        // Stream starts Paused -> no capture frames requested yet.
        QTest::qWait(20);
        QVERIFY(comp.pump());
        QCOMPARE(comp.captureRequests, 0);

        // Transition to Streaming -> capture frame requested and pushed.
        fakeStream->setState(PhosphorShellApp::ScreenCastStream::State::Streaming);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});
        QVERIFY(comp.frames[0]->captured);

        constexpr uint32_t kPixelFrame1 = 0xFF112233u;
        comp.fillFrameAndReady(comp.frames[0].get(), [](int32_t, int32_t) {
            return kPixelFrame1;
        });
        QVERIFY(comp.pump());

        QCOMPARE(fakeStream->pushedFrames.size(), std::size_t{1});
        QCOMPARE(fakeStream->pushedFrames[0].width, 64u);
        QCOMPARE(fakeStream->pushedFrames[0].height, 48u);
        QCOMPARE(fakeStream->pushedFrames[0].stride, 64u * 4u);
        QCOMPARE(fakeStream->pushedFrames[0].firstPixel, kPixelFrame1);
        QCOMPARE(fakeStream->pushedFrames[0].ptsNs, 12345678900LL);

        // Transition to Paused before next scheduled timer fires -> capture pauses.
        fakeStream->setState(PhosphorShellApp::ScreenCastStream::State::Paused);
        QTest::qWait(30);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});

        // Resume Streaming -> second frame submitted, compositor fails it with BufferConstraints
        // and updates size to 128x96.
        fakeStream->setState(PhosphorShellApp::ScreenCastStream::State::Streaming);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{2});
        QVERIFY(comp.frames[1]->captured);

        comp.failFrame(comp.frames[1].get(), EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        QVERIFY(comp.pump());
        // Portal waits for updated constraints rather than failing the session.
        QCOMPARE(m_portal->sessionCount(), 1);
        QCOMPARE(comp.frames.size(), std::size_t{2});

        comp.sendSessionConstraints(comp.sessions[0].get(), 128, 96);
        QVERIFY(comp.pump());
        QCOMPARE(fakeStream->formatUpdates.size(), std::size_t{1});
        QCOMPARE(fakeStream->formatUpdates[0].width, 128u);
        QCOMPARE(fakeStream->formatUpdates[0].height, 96u);

        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.frames.size() == std::size_t{3};
        }));
        QVERIFY(comp.frames[2]->captured);

        constexpr uint32_t kPixelFrame2 = 0xFF445566u;
        comp.fillFrameAndReady(comp.frames[2].get(), [](int32_t, int32_t) {
            return kPixelFrame2;
        });
        QVERIFY(comp.pump());

        QCOMPARE(fakeStream->pushedFrames.size(), std::size_t{2});
        QCOMPARE(fakeStream->pushedFrames[1].width, 128u);
        QCOMPARE(fakeStream->pushedFrames[1].height, 96u);
        QCOMPARE(fakeStream->pushedFrames[1].firstPixel, kPixelFrame2);
    }

    void requestCloseCancellationAndPickerCancel()
    {
        bool cancelCalled = false;
        PhosphorShellApp::ScreenCastPortal::SourcePickerFinish savedFinish;
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setSourcePicker({});
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 640,
            .modeHeight = 480,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // Hold picker pending so Request.Close cancels it.
        m_portal->setSourcePicker(
            [&cancelCalled, &savedFinish](const PhosphorShellApp::ScreenCastPortal::SourcePickRequest&,
                                          PhosphorShellApp::ScreenCastPortal::SourcePickerFinish finish)
                -> PhosphorShellApp::ScreenCastPortal::SourcePickerCancel {
                savedFinish = std::move(finish);
                return [&cancelCalled]() {
                    cancelCalled = true;
                };
            });

        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/cancel1");
        const QString reqPath = QStringLiteral("/org/freedesktop/portal/desktop/request/cancel_req1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c0"), sessionPath), 0u));

        QDBusPendingCall startCall = startSessionAsync(*m_client, reqPath, sessionPath);
        QTRY_VERIFY_WITH_TIMEOUT(static_cast<bool>(savedFinish), 2000);

        // Non-owner Request.Close must be rejected with AccessDenied.
        const QDBusMessage denied = callRequestClose(*m_otherClient, reqPath);
        QCOMPARE(denied.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(denied.errorName(), QDBusError::errorString(QDBusError::AccessDenied));
        QVERIFY(!cancelCalled);

        // Owner Request.Close cancels Start with response 1.
        const QDBusMessage closeReply = callRequestClose(*m_client, reqPath);
        QCOMPARE(closeReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(cancelCalled);
        QVERIFY(verifyPortalReply(waitForPending(startCall), 1u));

        // Stale finish callback after cancellation must be a no-op.
        savedFinish(0u, {{PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, QStringLiteral("DP-1")}});
        QVERIFY(comp.sessions.empty());
    }

    void peerDisconnectAndCaptureStoppedAndStreamErrorEmitSessionClosed()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 320,
            .modeHeight = 240,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // 1. Peer disconnect cleans up session without crashing.
        {
            QDBusConnection tempConn = QDBusConnection::connectToBus(m_address, QStringLiteral("screencast-temp-peer"));
            QVERIFY(tempConn.isConnected());
            const QString tempSession = QStringLiteral("/org/freedesktop/portal/desktop/session/temp1");
            QVERIFY(verifyPortalReply(
                createSession(tempConn, QStringLiteral("/org/freedesktop/portal/desktop/request/t1"), tempSession),
                0u));
            QDBusPendingCall tStart =
                startSessionAsync(tempConn, QStringLiteral("/org/freedesktop/portal/desktop/request/t2"), tempSession);
            QVERIFY(waitForWayland(comp, [&comp]() {
                return comp.sessions.size() == std::size_t{1};
            }));
            comp.sendSessionConstraints(comp.sessions[0].get(), 320, 240);
            QVERIFY(comp.pump());
            QVERIFY(verifyPortalReply(waitForPending(tStart), 0u));
            QCOMPARE(m_portal->sessionCount(), 1);
            QDBusConnection::disconnectFromBus(QStringLiteral("screencast-temp-peer"));
        }
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->sessionCount(), 0, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessionsDestroyed, 1);

        // 2. Capture session stopped emits org.freedesktop.impl.portal.Session.Closed.
        const QString stopSession = QStringLiteral("/org/freedesktop/portal/desktop/session/stop1");
        SessionClosedReceiver closedRx1;
        QVERIFY(m_client->connect(m_serviceName, stopSession,
                                  QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &closedRx1, SLOT(onClosed())));

        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/st1"), stopSession), 0u));
        QDBusPendingCall stStart =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/st2"), stopSession);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{2};
        }));
        comp.sendSessionConstraints(comp.sessions[1].get(), 320, 240);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(stStart), 0u));

        comp.stopSession(comp.sessions[1].get());
        QVERIFY(comp.pump());
        QTRY_COMPARE_WITH_TIMEOUT(closedRx1.count, 1, 2000);
        QCOMPARE(m_portal->sessionCount(), 0);

        // 3. Stream error emits org.freedesktop.impl.portal.Session.Closed.
        const QString errSession = QStringLiteral("/org/freedesktop/portal/desktop/session/err1");
        SessionClosedReceiver closedRx2;
        QVERIFY(m_client->connect(m_serviceName, errSession,
                                  QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &closedRx2, SLOT(onClosed())));

        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/er1"), errSession), 0u));
        QDBusPendingCall erStart =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/er2"), errSession);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{3};
        }));
        comp.sendSessionConstraints(comp.sessions[2].get(), 320, 240);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(erStart), 0u));

        QVERIFY(!m_backend->streams.empty());
        FakeScreenCastStream* lastStream = m_backend->streams.back().data();
        QVERIFY(lastStream != nullptr);
        lastStream->triggerError(QStringLiteral("simulated pipewire disconnect"));
        QTRY_COMPARE_WITH_TIMEOUT(closedRx2.count, 1, 2000);
        QCOMPARE(m_portal->sessionCount(), 0);
    }

    void validationOwnershipLimitsUnavailableCompositorAndTimeout()
    {
        // Invalid object paths rejected.
        QCOMPARE(createSession(*m_client, QStringLiteral("/"), QStringLiteral("/s/1")).type(),
                 QDBusMessage::ErrorMessage);
        QCOMPARE(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop"), QStringLiteral("/s/1")).type(),
            QDBusMessage::ErrorMessage);
        QCOMPARE(createSession(*m_client, QStringLiteral("/same"), QStringLiteral("/same")).type(),
                 QDBusMessage::ErrorMessage);

        // Valid session + ownership checks + invalid SelectSources options.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/val1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v1"), s1), 0u));

        // Duplicate session handle rejected.
        QCOMPARE(createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v2"), s1).type(),
                 QDBusMessage::ErrorMessage);

        // Non-owner rejected with AccessDenied.
        const QDBusMessage otherSel =
            selectSources(*m_otherClient, QStringLiteral("/org/freedesktop/portal/desktop/request/v3"), s1);
        QCOMPARE(otherSel.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(otherSel.errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        const QDBusMessage otherClose = callSessionClose(*m_otherClient, s1);
        QCOMPARE(otherClose.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(otherClose.errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        // Invalid option values rejected.
        QCOMPARE(selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v4"), s1,
                               QVariantMap{{QStringLiteral("types"), 0u}})
                     .type(),
                 QDBusMessage::ErrorMessage);
        QCOMPARE(selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v5"), s1,
                               QVariantMap{{QStringLiteral("cursor_mode"), 4u}})
                     .type(),
                 QDBusMessage::ErrorMessage);
        QCOMPARE(selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6"), s1,
                               QVariantMap{{QStringLiteral("persist_mode"), 3u}})
                     .type(),
                 QDBusMessage::ErrorMessage);

        // Unavailable compositor (no capture globals) -> Start returns response 2.
        {
            FakeScreenCastCompositor bareComp;
            auto detach = qScopeGuard([this]() {
                m_portal->setWaylandDisplay(nullptr);
            });
            m_portal->setWaylandDisplay(bareComp.clientDisplay);
            m_portal->ensureWaylandInitialized();
            QVERIFY(bareComp.pump());
            const QString bareSess = QStringLiteral("/org/freedesktop/portal/desktop/session/bare1");
            QVERIFY(verifyPortalReply(
                createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/b0"), bareSess), 0u));
            QDBusPendingCall noCap =
                startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v7"), bareSess);
            QVERIFY(verifyPortalReply(waitForPending(noCap), 2u));
        }

        // Start timeout when stream never announces nodeId -> returns response 2 cleanly.
        {
            FakeScreenCastCompositor timeoutComp;
            auto detach = qScopeGuard([this]() {
                m_backend->deferNodeId = false;
                m_portal->setWaylandDisplay(nullptr);
            });
            timeoutComp.addOutput(FakeScreenCastCompositor::OutputConfig{
                .name = "DP-1",
                .x = 0,
                .y = 0,
                .modeWidth = 640,
                .modeHeight = 480,
                .scale = 1,
            });
            timeoutComp.advertiseCaptureGlobals();
            m_portal->setWaylandDisplay(timeoutComp.clientDisplay);
            m_portal->ensureWaylandInitialized();
            QVERIFY(timeoutComp.pump());
            m_portal->setStartTimeoutMs(80);
            m_backend->deferNodeId = true;

            const QString stPath = QStringLiteral("/org/freedesktop/portal/desktop/session/to1");
            QVERIFY(verifyPortalReply(
                createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/to0"), stPath), 0u));
            QDBusPendingCall toStart =
                startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/to1"), stPath);
            QVERIFY(waitForWayland(timeoutComp, [&timeoutComp]() {
                return timeoutComp.sessions.size() == std::size_t{1};
            }));
            timeoutComp.sendSessionConstraints(timeoutComp.sessions[0].get(), 640, 480);
            QVERIFY(timeoutComp.pump());
            QVERIFY(verifyPortalReply(waitForPending(toStart, 2000), 2u));
        }

        // Session limit enforced with LimitsExceeded.
        m_portal->abortAll();
        QCOMPARE(m_portal->sessionCount(), 0);
        for (std::size_t i = 0; i < PhosphorShellApp::ScreenCastPortal::kMaxSessions; ++i) {
            QVERIFY(verifyPortalReply(
                createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/lim_%1").arg(i),
                              QStringLiteral("/org/freedesktop/portal/desktop/session/lim_%1").arg(i)),
                0u));
        }
        const QDBusMessage over = createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ov"),
                                                QStringLiteral("/org/freedesktop/portal/desktop/session/ov"));
        QCOMPARE(over.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(over.errorName(), QDBusError::errorString(QDBusError::LimitsExceeded));
    }

    void portalDesktopHostCoexistence()
    {
        const QString sharedService = QStringLiteral("org.freedesktop.impl.portal.desktop.testsharedsc");
        QDBusConnection hostConn = QDBusConnection::connectToBus(m_address, QStringLiteral("screencast-shared-host"));
        QVERIFY(hostConn.isConnected());
        auto cleanupConn = qScopeGuard([]() {
            QDBusConnection::disconnectFromBus(QStringLiteral("screencast-shared-host"));
        });

        PhosphorShellApp::IdleController idle(QString{}, noopScreenCastPowerBackend());
        PhosphorShellApp::PortalDesktopHost host(hostConn, sharedService);
        PhosphorShellApp::FileChooserPortal fileChooser(hostConn, sharedService);
        PhosphorShellApp::IdleHolds idleHolds(&idle, hostConn);
        PhosphorShellApp::InhibitPortal inhibit(hostConn, sharedService, &idleHolds);
        PhosphorShellApp::ScreenshotPortal screenshot(hostConn, sharedService);
        PhosphorShellApp::ScreenCastPortal screenCast(hostConn, sharedService);

        auto fakeBackend = std::make_unique<FakeScreenCastBackend>();
        screenCast.setStreamBackend(std::move(fakeBackend));

        host.addInterface(QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface),
                          PhosphorShellApp::FileChooserPortal::desktopIntrospectionXml(), &fileChooser,
                          [&fileChooser](const QDBusMessage& msg) {
                              return fileChooser.handleDesktopMessage(msg);
                          });
        host.addInterface(
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface),
            PhosphorShellApp::InhibitPortal::desktopIntrospectionXml(), &inhibit,
            [&inhibit](const QDBusMessage& msg) {
                return inhibit.handleDesktopMessage(msg);
            },
            &PhosphorShellApp::InhibitPortal::desktopProperties);
        host.addInterface(
            QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface),
            PhosphorShellApp::ScreenshotPortal::desktopIntrospectionXml(), &screenshot,
            [&screenshot](const QDBusMessage& msg) {
                return screenshot.handleDesktopMessage(msg);
            },
            &PhosphorShellApp::ScreenshotPortal::desktopProperties);
        host.addInterface(
            QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface),
            PhosphorShellApp::ScreenCastPortal::desktopIntrospectionXml(), &screenCast,
            [&screenCast](const QDBusMessage& msg) {
                return screenCast.handleDesktopMessage(msg);
            },
            &PhosphorShellApp::ScreenCastPortal::desktopProperties);
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &screenCast,
                         [&host, &screenCast]() {
                             screenCast.setExternallyRegistered(host.isRegistered());
                         });

        QVERIFY(host.registerPortal());
        QVERIFY(screenCast.isRegistered());

        // Introspect combined XML.
        QDBusMessage introspect = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"));
        const QDBusMessage introspectReply = callBlocking(*m_client, introspect);
        QCOMPARE(introspectReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!introspectReply.arguments().isEmpty());
        const QString xml = introspectReply.arguments().at(0).toString();
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.FileChooser")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.Inhibit")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.Screenshot")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.ScreenCast")));

        // Verify ScreenCast properties through PortalDesktopHost.
        QDBusMessage getAll = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
        getAll << QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface);
        const QDBusMessage allReply = callBlocking(*m_client, getAll);
        QCOMPARE(allReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!allReply.arguments().isEmpty());
        const QVariantMap scProps = demarshalScreenCastTestMap(allReply.arguments().at(0));
        QCOMPARE(scProps.value(QStringLiteral("AvailableSourceTypes")).toUInt(), 3u);
        QCOMPARE(scProps.value(QStringLiteral("AvailableCursorModes")).toUInt(), 3u);
        QCOMPARE(scProps.value(QStringLiteral("version")).toUInt(), 6u);

        // CreateSession through PortalDesktopHost + unregisterPortal emits Session.Closed.
        const QString sessPath = QStringLiteral("/org/freedesktop/portal/desktop/session/shared1");
        SessionClosedReceiver closedRx;
        QVERIFY(m_client->connect(sharedService, sessPath,
                                  QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &closedRx, SLOT(onClosed())));

        QDBusMessage createMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kScreenCastInterface),
            QStringLiteral("CreateSession"));
        createMsg << QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/freedesktop/portal/desktop/request/sh1")))
                  << QVariant::fromValue(QDBusObjectPath(sessPath)) << QStringLiteral("org.example.Shared")
                  << QVariantMap{};
        QVERIFY(verifyPortalReply(callBlocking(*m_client, createMsg), 0u));
        QCOMPARE(screenCast.sessionCount(), 1);

        host.unregisterPortal();
        QTRY_COMPARE_WITH_TIMEOUT(closedRx.count, 1, 2000);
        QCOMPARE(screenCast.sessionCount(), 0);
    }

    void realPipeWireBackendFailsGracefullyWithoutDaemon()
    {
        QTemporaryDir emptyRuntime;
        QVERIFY(emptyRuntime.isValid());

        const bool hadPwDir = qEnvironmentVariableIsSet("PIPEWIRE_RUNTIME_DIR");
        const QByteArray prevPwDir = qgetenv("PIPEWIRE_RUNTIME_DIR");
        const bool hadXdgDir = qEnvironmentVariableIsSet("XDG_RUNTIME_DIR");
        const QByteArray prevXdgDir = qgetenv("XDG_RUNTIME_DIR");
        const bool hadPwRemote = qEnvironmentVariableIsSet("PIPEWIRE_REMOTE");
        const QByteArray prevPwRemote = qgetenv("PIPEWIRE_REMOTE");

        auto restoreEnv = qScopeGuard([&]() {
            if (hadPwDir) {
                qputenv("PIPEWIRE_RUNTIME_DIR", prevPwDir);
            } else {
                qunsetenv("PIPEWIRE_RUNTIME_DIR");
            }
            if (hadXdgDir) {
                qputenv("XDG_RUNTIME_DIR", prevXdgDir);
            } else {
                qunsetenv("XDG_RUNTIME_DIR");
            }
            if (hadPwRemote) {
                qputenv("PIPEWIRE_REMOTE", prevPwRemote);
            } else {
                qunsetenv("PIPEWIRE_REMOTE");
            }
        });

        const QByteArray isolatedPath = emptyRuntime.path().toUtf8();
        qputenv("PIPEWIRE_RUNTIME_DIR", isolatedPath);
        qputenv("XDG_RUNTIME_DIR", isolatedPath);
        qputenv("PIPEWIRE_REMOTE", QByteArrayLiteral("pipewire-nonexistent-test"));

        auto backend = PhosphorShellApp::ScreenCastPortal::createPipeWireStreamBackend();
        QVERIFY(backend != nullptr);
        const PhosphorShellApp::ScreenCastVideoFormat fmt{
            .width = 320u,
            .height = 240u,
            .wlShmFormat = WL_SHM_FORMAT_ARGB8888,
            .framerateNum = 60u,
            .framerateDen = 1u,
        };
        auto stream = backend->createStream(QStringLiteral("test-isolated-stream"), fmt);
        QVERIFY(stream == nullptr);
    }

    void bufferConstraintsWhilePausedDoesNotWedgeAndRetryExhaustionAndUnknownFailure()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 64,
            .modeHeight = 48,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // 1. BufferConstraints -> Paused -> updated constraints -> Streaming must NOT wedge.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/wedge1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/wd0"), s1), 0u));
        QDBusPendingCall start1 =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/wd1"), s1);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{1};
        }));
        comp.sendSessionConstraints(comp.sessions[0].get(), 64, 48);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(start1), 0u));

        FakeScreenCastStream* stream1 = m_backend->streams.back().data();
        QVERIFY(stream1 != nullptr);
        stream1->setState(PhosphorShellApp::ScreenCastStream::State::Streaming);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});

        comp.failFrame(comp.frames[0].get(), EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        QVERIFY(comp.pump());
        stream1->setState(PhosphorShellApp::ScreenCastStream::State::Paused);
        comp.sendSessionConstraints(comp.sessions[0].get(), 96, 72);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});

        // Resume Streaming -> must immediately capture at 96x72 rather than wedging!
        stream1->setState(PhosphorShellApp::ScreenCastStream::State::Streaming);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.frames.size() == std::size_t{2};
        }));
        constexpr uint32_t kResumedPx = 0xFF010203u;
        comp.fillFrameAndReady(comp.frames[1].get(), [](int32_t, int32_t) {
            return kResumedPx;
        });
        QVERIFY(comp.pump());
        QCOMPARE(stream1->pushedFrames.size(), std::size_t{1});
        QCOMPARE(stream1->pushedFrames[0].width, 96u);
        QCOMPARE(stream1->pushedFrames[0].height, 72u);

        // 2. BufferConstraints retry exhaustion (> kMaxConstraintRetries) closes session with Session.Closed.
        SessionClosedReceiver closedRx1;
        QVERIFY(m_client->connect(m_serviceName, s1,
                                  QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &closedRx1, SLOT(onClosed())));
        for (int attempt = 0; attempt <= PhosphorShellApp::ScreenCastPortal::kMaxConstraintRetries; ++attempt) {
            const std::size_t prevFrames = comp.frames.size();
            if (attempt > 0) {
                comp.sendSessionConstraints(comp.sessions[0].get(), 96 + static_cast<uint32_t>(attempt * 8), 72);
                QVERIFY(waitForWayland(comp, [&comp, prevFrames]() {
                    return comp.frames.size() > prevFrames;
                }));
            } else {
                QVERIFY(waitForWayland(comp, [&comp, prevFrames]() {
                    return comp.frames.size() > prevFrames;
                }));
            }
            comp.failFrame(comp.frames.back().get(), EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
            QVERIFY(comp.pump());
        }
        QTRY_COMPARE_WITH_TIMEOUT(closedRx1.count, 1, 2000);
        QCOMPARE(m_portal->sessionCount(), 0);

        // 3. FailureReason::Unknown emits Session.Closed immediately.
        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/unk1");
        SessionClosedReceiver closedRx2;
        QVERIFY(m_client->connect(m_serviceName, s2,
                                  QString::fromLatin1(PhosphorShellApp::ScreenCastPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &closedRx2, SLOT(onClosed())));
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/uk0"), s2), 0u));
        QDBusPendingCall start2 =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/uk1"), s2);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{2};
        }));
        comp.sendSessionConstraints(comp.sessions[1].get(), 64, 48);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(start2), 0u));

        FakeScreenCastStream* stream2 = m_backend->streams.back().data();
        QVERIFY(stream2 != nullptr);
        const std::size_t framesBefore = comp.frames.size();
        stream2->setState(PhosphorShellApp::ScreenCastStream::State::Streaming);
        QVERIFY(waitForWayland(comp, [&comp, framesBefore]() {
            return comp.frames.size() > framesBefore;
        }));
        comp.failFrame(comp.frames.back().get(), EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN);
        QVERIFY(comp.pump());
        QTRY_COMPARE_WITH_TIMEOUT(closedRx2.count, 1, 2000);
        QCOMPARE(m_portal->sessionCount(), 0);
    }

    void stalePickerCallbackAfterRequestCloseAndSecondStartAndSessionCloseWhilePending()
    {
        PhosphorShellApp::ScreenCastPortal::SourcePickerFinish firstFinish;
        PhosphorShellApp::ScreenCastPortal::SourcePickerFinish secondFinish;
        int callIndex = 0;

        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setSourcePicker({});
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 640,
            .modeHeight = 480,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        m_portal->setSourcePicker([&](const PhosphorShellApp::ScreenCastPortal::SourcePickRequest&,
                                      PhosphorShellApp::ScreenCastPortal::SourcePickerFinish finish)
                                      -> PhosphorShellApp::ScreenCastPortal::SourcePickerCancel {
            ++callIndex;
            if (callIndex == 1) {
                firstFinish = std::move(finish);
            } else {
                secondFinish = std::move(finish);
            }
            return {};
        });

        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/gen1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/g0"), s1), 0u));

        // First Start held on picker.
        const QString req1 = QStringLiteral("/org/freedesktop/portal/desktop/request/g1");
        QDBusPendingCall start1 = startSessionAsync(*m_client, req1, s1);
        QTRY_VERIFY_WITH_TIMEOUT(static_cast<bool>(firstFinish), 2000);

        // SelectSources and Start while Starting must be rejected.
        QCOMPARE(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/g_dup_sel"), s1).type(),
            QDBusMessage::ErrorMessage);
        QDBusPendingCall dupStart =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/g_dup_st"), s1);
        QCOMPARE(waitForPending(dupStart).type(), QDBusMessage::ErrorMessage);

        // Cancel first Start via Request.Close.
        QCOMPARE(callRequestClose(*m_client, req1).type(), QDBusMessage::ReplyMessage);
        QVERIFY(verifyPortalReply(waitForPending(start1), 1u));

        // Second Start held on picker.
        const QString req2 = QStringLiteral("/org/freedesktop/portal/desktop/request/g2");
        QDBusPendingCall start2 = startSessionAsync(*m_client, req2, s1);
        QTRY_VERIFY_WITH_TIMEOUT(static_cast<bool>(secondFinish), 2000);

        // Invoking stale firstFinish MUST be ignored (startGeneration mismatch)!
        firstFinish(0u, {{PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, QStringLiteral("DP-1")}});
        QVERIFY(comp.pump());
        QVERIFY(comp.sessions.empty());

        // Now secondFinish succeeds.
        secondFinish(0u, {{PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, QStringLiteral("DP-1")}});
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{1};
        }));
        comp.sendSessionConstraints(comp.sessions[0].get(), 640, 480);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(start2), 0u));

        // SelectSources and Start while Active must also be rejected.
        QCOMPARE(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/g_act_sel"), s1).type(),
            QDBusMessage::ErrorMessage);
        QDBusPendingCall activeStart =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/g_act_st"), s1);
        QCOMPARE(waitForPending(activeStart).type(), QDBusMessage::ErrorMessage);

        // Session.Close while Start is pending replies response=2 and closes session.
        secondFinish = {};
        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/gen2");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/g2_0"), s2), 0u));
        QDBusPendingCall startPending =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/g2_1"), s2);
        QTRY_VERIFY_WITH_TIMEOUT(static_cast<bool>(secondFinish), 2000);

        QCOMPARE(callSessionClose(*m_client, s2).type(), QDBusMessage::ReplyMessage);
        QVERIFY(verifyPortalReply(waitForPending(startPending), 2u));
        QCOMPARE(m_portal->sessionCount(), 1); // only s1 remains
    }

    void unsupportedShmFormatConstraintsFailCleanly()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 640,
            .modeHeight = 480,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/badfmt1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/bf0"), s1), 0u));
        QDBusPendingCall startCall =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/bf1"), s1);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{1};
        }));

        // Advertise only 16-bit and 10-bit formats that ScreenCastPortal does not map.
        comp.sendSessionConstraints(comp.sessions[0].get(), 640, 480,
                                    {WL_SHM_FORMAT_RGB565, WL_SHM_FORMAT_XRGB2101010});
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(startCall), 2u));
        QCOMPARE(m_backend->createCalls, 0);
    }

    void frameTransformPropagation()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 64,
            .modeHeight = 48,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/xform1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/xf0"), s1), 0u));
        QDBusPendingCall startCall =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/xf1"), s1);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{1};
        }));
        comp.sendSessionConstraints(comp.sessions[0].get(), 64, 48);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(startCall), 0u));

        FakeScreenCastStream* stream = m_backend->streams.back().data();
        QVERIFY(stream != nullptr);
        stream->setState(PhosphorShellApp::ScreenCastStream::State::Streaming);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.frames.size() == std::size_t{1};
        }));

        constexpr uint32_t kPx = 0xFFAA5500u;
        comp.fillFrameAndReady(
            comp.frames[0].get(),
            [](int32_t, int32_t) {
                return kPx;
            },
            1, 0, WL_OUTPUT_TRANSFORM_90);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.frames.size() == std::size_t{2};
        }));
        comp.fillFrameAndReady(
            comp.frames[1].get(),
            [](int32_t, int32_t) {
                return kPx;
            },
            2, 0, WL_OUTPUT_TRANSFORM_FLIPPED_180);
        QVERIFY(comp.pump());

        QVERIFY(stream->pushedFrames.size() >= std::size_t{2});
        QCOMPARE(stream->pushedFrames[0].transform,
                 PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform::Rotated90);
        QCOMPARE(stream->pushedFrames[1].transform,
                 PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform::Flipped180);
    }

    void persistRestoreCrossAppIsolationStatelessRestartFallbackAndEviction()
    {
        int pickerCalls = 0;
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setSourcePicker({});
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 640,
            .modeHeight = 480,
            .scale = 1,
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "HDMI-A-1",
            .x = 640,
            .y = 0,
            .modeWidth = 1280,
            .modeHeight = 720,
            .scale = 1,
        });
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        m_portal->setSourcePicker([&pickerCalls](const PhosphorShellApp::ScreenCastPortal::SourcePickRequest&,
                                                 PhosphorShellApp::ScreenCastPortal::SourcePickerFinish finish)
                                      -> PhosphorShellApp::ScreenCastPortal::SourcePickerCancel {
            ++pickerCalls;
            finish(0u, {{PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, QStringLiteral("HDMI-A-1")}});
            return {};
        });

        // Create persisted session for appA.
        const QString sAppA = QStringLiteral("/org/freedesktop/portal/desktop/session/isoA");
        QVERIFY(
            verifyPortalReply(createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ia0"),
                                            sAppA, QStringLiteral("org.example.AppA")),
                              0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ia1"), sAppA,
                          QVariantMap{{QStringLiteral("types"), 1u}, {QStringLiteral("persist_mode"), 2u}},
                          QStringLiteral("org.example.AppA")),
            0u));
        QDBusPendingCall stA =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ia2"), sAppA, {},
                              QStringLiteral("org.example.AppA"));
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{1};
        }));
        comp.sendSessionConstraints(comp.sessions[0].get(), 1280, 720);
        QVERIFY(comp.pump());
        QVariantMap resA;
        QVERIFY(verifyPortalReply(waitForPending(stA), 0u, &resA));
        const QString tokenA = resA.value(QStringLiteral("restore_token")).toString();
        const PhosphorShellApp::PortalRestoreData restoreDataA =
            demarshalScreenCastTestRestoreData(resA.value(QStringLiteral("restore_data")));
        QCOMPARE(pickerCalls, 1);
        callSessionClose(*m_client, sAppA);
        QVERIFY(comp.pump());

        // Cross-app_id isolation: AppB trying AppA's restore_token and restore_data MUST invoke picker.
        const QString sAppB = QStringLiteral("/org/freedesktop/portal/desktop/session/isoB");
        QVERIFY(
            verifyPortalReply(createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ib0"),
                                            sAppB, QStringLiteral("org.example.AppB")),
                              0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ib1"), sAppB,
                          QVariantMap{{QStringLiteral("types"), 1u},
                                      {QStringLiteral("restore_token"), tokenA},
                                      {QStringLiteral("restore_data"), QVariant::fromValue(restoreDataA)}},
                          QStringLiteral("org.example.AppB")),
            0u));
        QDBusPendingCall stB =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ib2"), sAppB, {},
                              QStringLiteral("org.example.AppB"));
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{2};
        }));
        QCOMPARE(pickerCalls, 2);
        comp.sendSessionConstraints(comp.sessions[1].get(), 1280, 720);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(stB), 0u));
        callSessionClose(*m_client, sAppB);
        QVERIFY(comp.pump());

        // FIFO eviction: create kMaxRestoreTokens additional persisted sessions so tokenA is evicted.
        for (std::size_t i = 0; i < PhosphorShellApp::ScreenCastPortal::kMaxRestoreTokens; ++i) {
            const QString sp = QStringLiteral("/org/freedesktop/portal/desktop/session/ev_%1").arg(i);
            QVERIFY(verifyPortalReply(
                createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ev0_%1").arg(i), sp,
                              QStringLiteral("org.example.Evict")),
                0u));
            QVERIFY(verifyPortalReply(
                selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ev1_%1").arg(i), sp,
                              QVariantMap{{QStringLiteral("types"), 1u}, {QStringLiteral("persist_mode"), 1u}},
                              QStringLiteral("org.example.Evict")),
                0u));
            const std::size_t before = comp.sessions.size();
            QDBusPendingCall st =
                startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/ev2_%1").arg(i),
                                  sp, {}, QStringLiteral("org.example.Evict"));
            QVERIFY(waitForWayland(comp, [&comp, before]() {
                return comp.sessions.size() > before;
            }));
            comp.sendSessionConstraints(comp.sessions.back().get(), 1280, 720);
            QVERIFY(comp.pump());
            QVERIFY(verifyPortalReply(waitForPending(st), 0u));
            callSessionClose(*m_client, sp);
            QVERIFY(comp.pump());
        }
        const int pickerCallsBeforeEvictedCheck = pickerCalls;
        const QString sEvCheck = QStringLiteral("/org/freedesktop/portal/desktop/session/evcheck");
        QVERIFY(
            verifyPortalReply(createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/evc0"),
                                            sEvCheck, QStringLiteral("org.example.AppA")),
                              0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/evc1"), sEvCheck,
                          QVariantMap{{QStringLiteral("types"), 1u}, {QStringLiteral("restore_token"), tokenA}},
                          QStringLiteral("org.example.AppA")),
            0u));
        const std::size_t beforeEv = comp.sessions.size();
        QDBusPendingCall stEv =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/evc2"), sEvCheck, {},
                              QStringLiteral("org.example.AppA"));
        QVERIFY(waitForWayland(comp, [&comp, beforeEv]() {
            return comp.sessions.size() > beforeEv;
        }));
        QCOMPARE(pickerCalls, pickerCallsBeforeEvictedCheck + 1); // evicted tokenA fell back to picker
        comp.sendSessionConstraints(comp.sessions.back().get(), 1280, 720);
        QVERIFY(comp.pump());
        QVERIFY(verifyPortalReply(waitForPending(stEv), 0u));
        callSessionClose(*m_client, sEvCheck);
        QVERIFY(comp.pump());

        // Stateless persist_mode=2 restore_data works on a brand-new ScreenCastPortal instance (restart simulation).
        m_portal->setSourcePicker({});
        m_portal->setWaylandDisplay(nullptr);
        m_portal->unregisterPortal();
        int freshPickerCalls = 0;
        {
            PhosphorShellApp::ScreenCastPortal freshPortal(*m_service, m_serviceName);
            auto freshCleanup = qScopeGuard([&freshPortal]() {
                freshPortal.setSourcePicker({});
                freshPortal.setWaylandDisplay(nullptr);
            });
            freshPortal.setStreamBackend(std::make_unique<FakeScreenCastBackend>());
            freshPortal.setWaylandDisplay(comp.clientDisplay);
            freshPortal.ensureWaylandInitialized();
            QVERIFY(comp.pump());
            freshPortal.setSourcePicker(
                [&freshPickerCalls](const PhosphorShellApp::ScreenCastPortal::SourcePickRequest&,
                                    PhosphorShellApp::ScreenCastPortal::SourcePickerFinish finish)
                    -> PhosphorShellApp::ScreenCastPortal::SourcePickerCancel {
                    ++freshPickerCalls;
                    finish(0u, {{PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, QStringLiteral("DP-1")}});
                    return {};
                });
            QVERIFY(freshPortal.registerPortal());

            const QString sFresh = QStringLiteral("/org/freedesktop/portal/desktop/session/fresh1");
            QVERIFY(verifyPortalReply(createSession(*m_client,
                                                    QStringLiteral("/org/freedesktop/portal/desktop/request/fr0"),
                                                    sFresh, QStringLiteral("org.example.AppA")),
                                      0u));
            QVERIFY(verifyPortalReply(
                selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/fr1"), sFresh,
                              QVariantMap{{QStringLiteral("types"), 1u},
                                          {QStringLiteral("restore_data"), QVariant::fromValue(restoreDataA)}},
                              QStringLiteral("org.example.AppA")),
                0u));
            const std::size_t beforeFresh = comp.sessions.size();
            QDBusPendingCall stFresh =
                startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/fr2"), sFresh, {},
                                  QStringLiteral("org.example.AppA"));
            QVERIFY(waitForWayland(comp, [&comp, beforeFresh]() {
                return comp.sessions.size() > beforeFresh;
            }));
            QCOMPARE(comp.sessions.back()->targetId, std::string("HDMI-A-1"));
            QCOMPARE(freshPickerCalls, 0); // restored statelessly across restart without picker
            comp.sendSessionConstraints(comp.sessions.back().get(), 1280, 720);
            QVERIFY(comp.pump());
            QVERIFY(verifyPortalReply(waitForPending(stFresh), 0u));
            callSessionClose(*m_client, sFresh);
            QVERIFY(comp.pump());

            // Removing HDMI-A-1 forces fallback to picker on restore_data.
            comp.removeOutput("HDMI-A-1");
            QVERIFY(comp.pump());
            const QString sFallback = QStringLiteral("/org/freedesktop/portal/desktop/session/fresh2");
            QVERIFY(verifyPortalReply(createSession(*m_client,
                                                    QStringLiteral("/org/freedesktop/portal/desktop/request/fb0"),
                                                    sFallback, QStringLiteral("org.example.AppA")),
                                      0u));
            QVERIFY(verifyPortalReply(
                selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/fb1"), sFallback,
                              QVariantMap{{QStringLiteral("types"), 1u},
                                          {QStringLiteral("restore_data"), QVariant::fromValue(restoreDataA)}},
                              QStringLiteral("org.example.AppA")),
                0u));
            const std::size_t beforeFb = comp.sessions.size();
            QDBusPendingCall stFb =
                startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/fb2"), sFallback,
                                  {}, QStringLiteral("org.example.AppA"));
            QVERIFY(waitForWayland(comp, [&comp, beforeFb]() {
                return comp.sessions.size() > beforeFb;
            }));
            QCOMPARE(freshPickerCalls, 1);
            QCOMPARE(comp.sessions.back()->targetId, std::string("DP-1"));
            comp.sendSessionConstraints(comp.sessions.back().get(), 640, 480);
            QVERIFY(comp.pump());
            QVERIFY(verifyPortalReply(waitForPending(stFb), 0u));
        }
    }

    void lazyAsyncWaylandSyncOnFirstWindowStart()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addToplevel(FakeScreenCastCompositor::ToplevelConfig{
            .identifier = "lazy-win-1",
            .title = "Lazy Window",
            .appId = "org.example.Lazy",
        });
        comp.advertiseCaptureGlobals(/*withToplevels=*/true);

        // Intentionally do NOT call ensureWaylandInitialized() or comp.pump()
        // before Start: async wl_display_sync rounds must bind globals and
        // receive initial toplevel announcements before collecting candidates.
        m_portal->setWaylandDisplay(comp.clientDisplay);
        QVERIFY(!m_portal->isWaylandInitialized());

        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/lazy1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/lz0"), s1), 0u));
        QVERIFY(
            verifyPortalReply(selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/lz1"),
                                            s1, QVariantMap{{QStringLiteral("types"), 2u}}),
                              0u));

        QDBusPendingCall startCall =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/lz2"), s1);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{1};
        }));
        QCOMPARE(comp.sessions[0]->isWindow, true);
        QCOMPARE(comp.sessions[0]->targetId, std::string("lazy-win-1"));

        comp.sendSessionConstraints(comp.sessions[0].get(), 400, 300);
        QVERIFY(comp.pump());
        QVariantMap res;
        QVERIFY(verifyPortalReply(waitForPending(startCall), 0u, &res));
        const PhosphorShellApp::ScreenCastStreamList streams =
            demarshalScreenCastTestStreams(res.value(QStringLiteral("streams")));
        QCOMPARE(streams.size(), 1);
        QCOMPARE(streams[0].properties.value(QStringLiteral("source_type")).toUInt(), 2u);
        QCOMPARE(streams[0].properties.value(QStringLiteral("mapping_id")).toString(),
                 QStringLiteral("window:lazy-win-1"));
    }

    void v6MappingIdStabilityAndPipeWireSerialProperties()
    {
        FakeScreenCastCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
            m_portal->setSourcePicker({});
        });
        comp.addOutput(FakeScreenCastCompositor::OutputConfig{
            .name = "DP-1",
            .x = 0,
            .y = 0,
            .modeWidth = 1920,
            .modeHeight = 1080,
            .scale = 1,
        });
        comp.addToplevel(FakeScreenCastCompositor::ToplevelConfig{
            .identifier = "win-stable-7",
            .title = "Stable Window",
            .appId = "org.example.Stable",
        });
        comp.advertiseCaptureGlobals(/*withToplevels=*/true);

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        m_portal->setSourcePicker([](const PhosphorShellApp::ScreenCastPortal::SourcePickRequest&,
                                     PhosphorShellApp::ScreenCastPortal::SourcePickerFinish finish) {
            finish(0u,
                   {
                       PhosphorShellApp::ScreenCastPortal::SelectedSource{
                           PhosphorShellApp::ScreenCastPortal::kSourceTypeMonitor, QStringLiteral("DP-1")},
                       PhosphorShellApp::ScreenCastPortal::SelectedSource{
                           PhosphorShellApp::ScreenCastPortal::kSourceTypeWindow, QStringLiteral("win-stable-7")},
                   });
            return PhosphorShellApp::ScreenCastPortal::SourcePickerCancel{};
        });

        // Session 1: both monitor and window streams carry stable mapping_id and 64-bit pipewire-serial.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/v6s1");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r1"), s1), 0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r2"), s1,
                          QVariantMap{{QStringLiteral("types"), 3u}, {QStringLiteral("multiple"), true}}),
            0u));

        QDBusPendingCall start1 =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r3"), s1);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{2};
        }));
        comp.sendSessionConstraints(comp.sessions[0].get(), 1920, 1080);
        comp.sendSessionConstraints(comp.sessions[1].get(), 800, 600);
        QVERIFY(comp.pump());

        QVariantMap res1;
        QVERIFY(verifyPortalReply(waitForPending(start1), 0u, &res1));
        const PhosphorShellApp::ScreenCastStreamList streams1 =
            demarshalScreenCastTestStreams(res1.value(QStringLiteral("streams")));
        QCOMPARE(streams1.size(), 2);
        QCOMPARE(streams1[0].properties.value(QStringLiteral("mapping_id")).toString(), QStringLiteral("monitor:DP-1"));
        QCOMPARE(streams1[1].properties.value(QStringLiteral("mapping_id")).toString(),
                 QStringLiteral("window:win-stable-7"));
        QVERIFY(streams1[0].properties.value(QStringLiteral("mapping_id"))
                != streams1[1].properties.value(QStringLiteral("mapping_id")));

        const QVariant serial0 = streams1[0].properties.value(QStringLiteral("pipewire-serial"));
        const QVariant serial1 = streams1[1].properties.value(QStringLiteral("pipewire-serial"));
        QCOMPARE(serial0.metaType().id(), static_cast<int>(QMetaType::ULongLong));
        QCOMPARE(serial1.metaType().id(), static_cast<int>(QMetaType::ULongLong));
        QCOMPARE(serial0.toULongLong(), quint64{0x100000001ULL});
        QCOMPARE(serial1.toULongLong(), quint64{0x100000002ULL});

        QCOMPARE(callSessionClose(*m_client, s1).type(), QDBusMessage::ReplyMessage);

        // Session 2: same sources get identical mapping_id values, monotonic new serials.
        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/v6s2");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r4"), s2), 0u));
        QVERIFY(verifyPortalReply(
            selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r5"), s2,
                          QVariantMap{{QStringLiteral("types"), 3u}, {QStringLiteral("multiple"), true}}),
            0u));
        QDBusPendingCall start2 =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r6"), s2);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{4};
        }));
        comp.sendSessionConstraints(comp.sessions[2].get(), 1920, 1080);
        comp.sendSessionConstraints(comp.sessions[3].get(), 800, 600);
        QVERIFY(comp.pump());

        QVariantMap res2;
        QVERIFY(verifyPortalReply(waitForPending(start2), 0u, &res2));
        const PhosphorShellApp::ScreenCastStreamList streams2 =
            demarshalScreenCastTestStreams(res2.value(QStringLiteral("streams")));
        QCOMPARE(streams2.size(), 2);
        QCOMPARE(streams2[0].properties.value(QStringLiteral("mapping_id")).toString(),
                 streams1[0].properties.value(QStringLiteral("mapping_id")).toString());
        QCOMPARE(streams2[1].properties.value(QStringLiteral("mapping_id")).toString(),
                 streams1[1].properties.value(QStringLiteral("mapping_id")).toString());
        QVERIFY(streams2[0].properties.value(QStringLiteral("pipewire-serial")).toULongLong() > serial1.toULongLong());

        QCOMPARE(callSessionClose(*m_client, s2).type(), QDBusMessage::ReplyMessage);

        // Session 3: when backend provides no serial (0), pipewire-serial is omitted cleanly.
        m_backend->provideSerial = false;
        const QString s3 = QStringLiteral("/org/freedesktop/portal/desktop/session/v6s3");
        QVERIFY(verifyPortalReply(
            createSession(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r7"), s3), 0u));
        QVERIFY(
            verifyPortalReply(selectSources(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r8"),
                                            s3, QVariantMap{{QStringLiteral("types"), 1u}}),
                              0u));
        m_portal->setSourcePicker({});
        QDBusPendingCall start3 =
            startSessionAsync(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v6r9"), s3);
        QVERIFY(waitForWayland(comp, [&comp]() {
            return comp.sessions.size() == std::size_t{5};
        }));
        comp.sendSessionConstraints(comp.sessions[4].get(), 1920, 1080);
        QVERIFY(comp.pump());

        QVariantMap res3;
        QVERIFY(verifyPortalReply(waitForPending(start3), 0u, &res3));
        const PhosphorShellApp::ScreenCastStreamList streams3 =
            demarshalScreenCastTestStreams(res3.value(QStringLiteral("streams")));
        QCOMPARE(streams3.size(), 1);
        QCOMPARE(streams3[0].properties.value(QStringLiteral("mapping_id")).toString(), QStringLiteral("monitor:DP-1"));
        QVERIFY(!streams3[0].properties.contains(QStringLiteral("pipewire-serial")));
    }
};

QTEST_MAIN(TestScreenCastPortal)
#include "test_screencast_portal.moc"
