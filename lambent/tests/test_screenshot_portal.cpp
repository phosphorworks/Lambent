// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Unit tests for PhosphorShellApp::ScreenshotPortal over a private dbus-daemon
// and an in-process libwayland capture server. Covers Screenshot rotation,
// 0600 permissions, multi-monitor compositing, and interactive hooks. Also
// covers PickColor wire format, BufferConstraints renegotiation, Request.Close,
// peer disconnect, compositor loss, timeouts, and PortalDesktopHost coexistence.

#include "FileChooserPortal.h"
#include "IdleController.h"
#include "IdleHolds.h"
#include "InhibitPortal.h"
#include "PortalDesktopHost.h"
#include "ScreenshotPortal.h"

#include "ext-foreign-toplevel-list-v1-server-protocol.h"
#include "ext-image-capture-source-v1-server-protocol.h"
#include "ext-image-copy-capture-v1-server-protocol.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <QColor>
#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDevice>
#include <QFileInfo>
#include <QImage>
#include <QList>
#include <QMetaObject>
#include <QPoint>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantMap>

#include <wayland-client.h>
#include <wayland-server-protocol.h>
#include <wayland-server.h>

#include <poll.h>
#include <sys/socket.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

QVariantMap demarshalMap(const QVariant& raw)
{
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        return raw.toMap();
    }
    if (raw.canConvert<QDBusArgument>()) {
        return qdbus_cast<QVariantMap>(raw.value<QDBusArgument>());
    }
    return {};
}

PhosphorShellApp::IdleController::PowerBackend noopPowerBackend()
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

class FakeCaptureCompositor
{
    Q_DISABLE_COPY_MOVE(FakeCaptureCompositor)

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

    struct OutputGlobalEntry
    {
        FakeCaptureCompositor* comp = nullptr;
        wl_global* global = nullptr;
        OutputConfig config;
    };

    struct ToplevelConfig
    {
        std::string identifier;
        std::string title;
        std::string appId;
    };

    struct ToplevelRecord
    {
        FakeCaptureCompositor* comp = nullptr;
        wl_resource* resource = nullptr;
        ToplevelConfig config;
        bool closed = false;
    };

    struct SourceRecord
    {
        FakeCaptureCompositor* comp = nullptr;
        wl_resource* resource = nullptr;
        wl_resource* outputRes = nullptr;
        std::string outputName;
        bool isWindow = false;
    };

    struct SessionRecord
    {
        FakeCaptureCompositor* comp = nullptr;
        wl_resource* resource = nullptr;
        wl_resource* sourceRes = nullptr;
        std::string outputName;
        bool isWindow = false;
        uint32_t options = 0;
        wl_resource* activeFrame = nullptr;
    };

    struct FrameRecord
    {
        FakeCaptureCompositor* comp = nullptr;
        SessionRecord* session = nullptr;
        wl_resource* resource = nullptr;
        wl_resource* attachedBuffer = nullptr;
        bool captured = false;
    };

    FakeCaptureCompositor()
    {
        display = wl_display_create();
        if (!display) {
            qFatal("wl_display_create failed");
        }
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0) {
            qFatal("socketpair failed");
        }
        client = wl_client_create(display, fds[0]);
        if (!client) {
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

    ~FakeCaptureCompositor()
    {
        shutdown();
        withdrawAllGlobals();
        if (display) {
            wl_event_loop_dispatch(wl_display_get_event_loop(display), 0);
            wl_display_destroy_clients(display);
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
            wl_global_create(display, &wl_output_interface, 4, entry.get(), &FakeCaptureCompositor::bindOutput);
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
        toplevelConfigs.push_back(cfg);
        for (wl_resource* listRes : toplevelListResources) {
            if (listRes) {
                sendToplevelToList(listRes, cfg);
            }
        }
    }

    void closeToplevel(const std::string& identifier)
    {
        std::erase_if(toplevelConfigs, [&identifier](const ToplevelConfig& cfg) {
            return cfg.identifier == identifier;
        });
        for (std::unique_ptr<ToplevelRecord>& tr : toplevels) {
            if (tr && tr->resource && !tr->closed && tr->config.identifier == identifier) {
                tr->closed = true;
                ext_foreign_toplevel_handle_v1_send_closed(tr->resource);
            }
        }
        for (std::unique_ptr<SessionRecord>& sess : sessions) {
            if (sess && sess->resource && sess->isWindow && sess->outputName == identifier) {
                stopSession(sess.get());
            }
        }
    }

    void advertiseCaptureGlobals(bool withToplevels = false)
    {
        if (!outputSourceGlobal) {
            outputSourceGlobal = wl_global_create(display, &ext_output_image_capture_source_manager_v1_interface, 1,
                                                  this, &FakeCaptureCompositor::bindOutputSourceMgr);
        }
        if (withToplevels) {
            if (!toplevelSourceGlobal) {
                toplevelSourceGlobal =
                    wl_global_create(display, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1, this,
                                     &FakeCaptureCompositor::bindToplevelSourceMgr);
            }
            if (!toplevelListGlobal) {
                toplevelListGlobal = wl_global_create(display, &ext_foreign_toplevel_list_v1_interface, 1, this,
                                                      &FakeCaptureCompositor::bindToplevelList);
            }
        }
        if (!captureManagerGlobal) {
            captureManagerGlobal = wl_global_create(display, &ext_image_copy_capture_manager_v1_interface, 1, this,
                                                    &FakeCaptureCompositor::bindCaptureMgr);
        }
    }

    void withdrawAllGlobals()
    {
        if (captureManagerGlobal) {
            wl_global_destroy(captureManagerGlobal);
            captureManagerGlobal = nullptr;
        }
        if (outputSourceGlobal) {
            wl_global_destroy(outputSourceGlobal);
            outputSourceGlobal = nullptr;
        }
        if (toplevelSourceGlobal) {
            wl_global_destroy(toplevelSourceGlobal);
            toplevelSourceGlobal = nullptr;
        }
        if (toplevelListGlobal) {
            wl_global_destroy(toplevelListGlobal);
            toplevelListGlobal = nullptr;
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
                    auto* row = reinterpret_cast<uint32_t*>(base + static_cast<std::size_t>(y) * stride);
                    for (int32_t x = 0; x < w; ++x) {
                        row[x] = pixelFn(x, y);
                    }
                }
                wl_shm_buffer_end_access(shmBuf);
            }
        }
        ext_image_copy_capture_frame_v1_send_transform(frame->resource, transform);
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
    wl_client* client = nullptr;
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
    void shutdown()
    {
        if (clientDisplay) {
            wl_display_disconnect(clientDisplay);
            clientDisplay = nullptr;
        }
        if (client) {
            wl_client_destroy(client);
            client = nullptr;
        }
    }

    static void bindOutput(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* entry = static_cast<OutputGlobalEntry*>(data);
        wl_resource* res = wl_resource_create(wlClient, &wl_output_interface, static_cast<int>(version), id);
        static constexpr struct wl_output_interface kOutputImpl = {
            .release =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kOutputImpl, entry, nullptr);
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

    void sendToplevelToList(wl_resource* listRes, const ToplevelConfig& cfg)
    {
        wl_client* wlClient = wl_resource_get_client(listRes);
        wl_resource* handleRes = wl_resource_create(wlClient, &ext_foreign_toplevel_handle_v1_interface, 1, 0);
        auto rec = std::make_unique<ToplevelRecord>(ToplevelRecord{this, handleRes, cfg, false});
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

    static void bindToplevelList(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* self = static_cast<FakeCaptureCompositor*>(data);
        wl_resource* res =
            wl_resource_create(wlClient, &ext_foreign_toplevel_list_v1_interface, static_cast<int>(version), id);
        static constexpr struct ext_foreign_toplevel_list_v1_interface kImpl = {
            .stop =
                [](wl_client*, wl_resource* r) {
                    if (auto* comp = static_cast<FakeCaptureCompositor*>(wl_resource_get_user_data(r))) {
                        std::erase(comp->toplevelListResources, r);
                    }
                    ext_foreign_toplevel_list_v1_send_finished(r);
                },
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kImpl, self, [](wl_resource* r) {
            if (auto* comp = static_cast<FakeCaptureCompositor*>(wl_resource_get_user_data(r))) {
                std::erase(comp->toplevelListResources, r);
            }
        });
        self->toplevelListResources.push_back(res);
        for (const ToplevelConfig& cfg : self->toplevelConfigs) {
            self->sendToplevelToList(res, cfg);
        }
    }

    static void bindToplevelSourceMgr(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* self = static_cast<FakeCaptureCompositor*>(data);
        wl_resource* res = wl_resource_create(wlClient, &ext_foreign_toplevel_image_capture_source_manager_v1_interface,
                                              static_cast<int>(version), id);
        static constexpr struct ext_foreign_toplevel_image_capture_source_manager_v1_interface kImpl = {
            .create_source = &FakeCaptureCompositor::handleCreateToplevelSource,
            .destroy =
                [](wl_client*, wl_resource* r) {
                    wl_resource_destroy(r);
                },
        };
        wl_resource_set_implementation(res, &kImpl, self, nullptr);
    }

    static void handleCreateToplevelSource(wl_client* wlClient, wl_resource* mgrRes, uint32_t sourceId,
                                           wl_resource* toplevelRes)
    {
        auto* self = static_cast<FakeCaptureCompositor*>(wl_resource_get_user_data(mgrRes));
        wl_resource* srcRes = wl_resource_create(wlClient, &ext_image_capture_source_v1_interface, 1, sourceId);
        std::string targetId;
        if (auto* tr = static_cast<ToplevelRecord*>(wl_resource_get_user_data(toplevelRes))) {
            targetId = tr->config.identifier;
        }
        auto rec = std::make_unique<SourceRecord>(SourceRecord{self, srcRes, toplevelRes, targetId, true});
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

    static void bindOutputSourceMgr(wl_client* wlClient, void* data, uint32_t version, uint32_t id)
    {
        auto* self = static_cast<FakeCaptureCompositor*>(data);
        wl_resource* res = wl_resource_create(wlClient, &ext_output_image_capture_source_manager_v1_interface,
                                              static_cast<int>(version), id);
        static constexpr struct ext_output_image_capture_source_manager_v1_interface kImpl = {
            .create_source = &FakeCaptureCompositor::handleCreateOutputSource,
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
        auto* self = static_cast<FakeCaptureCompositor*>(wl_resource_get_user_data(mgrRes));
        wl_resource* srcRes = wl_resource_create(wlClient, &ext_image_capture_source_v1_interface, 1, sourceId);
        std::string outName;
        if (auto* outEntry = static_cast<OutputGlobalEntry*>(wl_resource_get_user_data(outputRes))) {
            outName = outEntry->config.name;
        }
        auto rec = std::make_unique<SourceRecord>(SourceRecord{self, srcRes, outputRes, outName, false});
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
        auto* self = static_cast<FakeCaptureCompositor*>(data);
        wl_resource* res =
            wl_resource_create(wlClient, &ext_image_copy_capture_manager_v1_interface, static_cast<int>(version), id);
        static constexpr struct ext_image_copy_capture_manager_v1_interface kImpl = {
            .create_session = &FakeCaptureCompositor::handleCreateSession,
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
        auto* self = static_cast<FakeCaptureCompositor*>(wl_resource_get_user_data(mgrRes));
        wl_resource* sessRes = wl_resource_create(wlClient, &ext_image_copy_capture_session_v1_interface, 1, sessionId);
        std::string outName;
        bool isWindow = false;
        if (auto* sr = static_cast<SourceRecord*>(wl_resource_get_user_data(sourceRes))) {
            outName = sr->outputName;
            isWindow = sr->isWindow;
        }
        auto rec = std::make_unique<SessionRecord>(
            SessionRecord{self, sessRes, sourceRes, outName, isWindow, options, nullptr});
        SessionRecord* raw = rec.get();
        self->sessions.push_back(std::move(rec));

        static constexpr struct ext_image_copy_capture_session_v1_interface kSessImpl = {
            .create_frame = &FakeCaptureCompositor::handleCreateFrame,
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
            .attach_buffer = &FakeCaptureCompositor::handleAttachBuffer,
            .damage_buffer = &FakeCaptureCompositor::handleDamageBuffer,
            .capture = &FakeCaptureCompositor::handleCapture,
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

} // namespace

class TestScreenshotPortal final : public QObject
{
    Q_OBJECT

private:
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QTemporaryDir> m_tempDir;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<QDBusConnection> m_otherClient;
    std::unique_ptr<PhosphorShellApp::ScreenshotPortal> m_portal;

    const QString m_serviceName = QStringLiteral("org.freedesktop.impl.portal.desktop.testscreenshot");

    QDBusMessage waitForPending(QDBusPendingCall& pending, int timeoutMs = 3000)
    {
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finished(&watcher, &QDBusPendingCallWatcher::finished);
        if (!watcher.isFinished()) {
            finished.wait(timeoutMs);
        }
        return pending.reply();
    }

    QDBusMessage callBlocking(QDBusConnection& conn, const QDBusMessage& msg, int timeoutMs = 3000)
    {
        QDBusPendingCall pending = conn.asyncCall(msg);
        return waitForPending(pending, timeoutMs);
    }

    QDBusPendingCall startScreenshot(QDBusConnection& conn, const QString& handlePath, const QVariantMap& options = {},
                                     const QString& appId = QStringLiteral("org.example.App"),
                                     const QString& parentWindow = QStringLiteral("wayland:w1"))
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface),
            QStringLiteral("Screenshot"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << appId << parentWindow << options;
        return conn.asyncCall(msg);
    }

    QDBusPendingCall startPickColor(QDBusConnection& conn, const QString& handlePath, const QVariantMap& options = {},
                                    const QString& appId = QStringLiteral("org.example.App"),
                                    const QString& parentWindow = QStringLiteral("wayland:w1"))
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface), QStringLiteral("PickColor"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << appId << parentWindow << options;
        return conn.asyncCall(msg);
    }

    QDBusMessage callRequestClose(QDBusConnection& conn, const QString& handlePath)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, handlePath, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kRequestInterface),
            QStringLiteral("Close"));
        return callBlocking(conn, msg);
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
        m_tempDir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tempDir->isValid());

        m_service = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("screenshot-service")));
        m_client = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("screenshot-client")));
        m_otherClient = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("screenshot-other-client")));
        QVERIFY(m_service->isConnected());
        QVERIFY(m_client->isConnected());
        QVERIFY(m_otherClient->isConnected());

        m_portal = std::make_unique<PhosphorShellApp::ScreenshotPortal>(*m_service, m_serviceName);
        m_portal->setOutputDirectory(m_tempDir->path());
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_portal->isRegistered());
    }

    void cleanup()
    {
        m_portal.reset();
        m_otherClient.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("screenshot-other-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("screenshot-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("screenshot-service"));
        m_tempDir.reset();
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

    void lazyInitAndUnavailableCaptureReturnsResponse2()
    {
        // Zero Wayland binding at construction.
        QVERIFY(!m_portal->isWaylandInitialized());

        // Offscreen platform with no explicit wl_display returns response=2 cleanly.
        QDBusPendingCall shotCall =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/unavail1"));
        const QDBusMessage shotReply = waitForPending(shotCall);
        QCOMPARE(shotReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(shotReply.arguments().size(), 2);
        QCOMPARE(shotReply.arguments().at(0).toUInt(), 2u);
        QVERIFY(demarshalMap(shotReply.arguments().at(1)).isEmpty());

        QDBusPendingCall colorCall =
            startPickColor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/unavail2"));
        const QDBusMessage colorReply = waitForPending(colorCall);
        QCOMPARE(colorReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(colorReply.arguments().size(), 2);
        QCOMPARE(colorReply.arguments().at(0).toUInt(), 2u);
        QVERIFY(demarshalMap(colorReply.arguments().at(1)).isEmpty());

        // Mock Wayland display without capture globals also fails cleanly with response=2.
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 100, 100, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        m_portal->setWaylandDisplay(comp.clientDisplay);
        QVERIFY(!m_portal->isWaylandInitialized());
        m_portal->ensureWaylandInitialized();
        QVERIFY(m_portal->isWaylandInitialized());
        QVERIFY(comp.pump());
        QVERIFY(!m_portal->canCaptureOutputs());

        QDBusPendingCall noGlobalCall =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/unavail3"));
        const QDBusMessage noGlobalReply = waitForPending(noGlobalCall);
        QCOMPARE(noGlobalReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(noGlobalReply.arguments().size(), 2);
        QCOMPARE(noGlobalReply.arguments().at(0).toUInt(), 2u);
        QCOMPARE(m_portal->activeRequestCount(), 0);
        m_portal->setWaylandDisplay(nullptr);
    }

    void screenshotNonInteractiveWithRotation90AndPermissions0600()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 2, 4, 1, WL_OUTPUT_TRANSFORM_90});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());
        QVERIFY(m_portal->canCaptureOutputs());

        // Unknown extra options and permission_store_checked must be accepted cleanly.
        const QVariantMap options{
            {QStringLiteral("interactive"), false},
            {QStringLiteral("permission_store_checked"), true},
            {QStringLiteral("unknown_future_option"), QStringLiteral("ignored")},
        };
        QDBusPendingCall pending =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/rot90"), options);

        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});

        // Send portrait 2x4 buffer constraints.
        comp.sendSessionConstraints(comp.sessions[0].get(), 2, 4);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});
        QVERIFY(comp.frames[0]->captured);

        // Paint distinct pixels in the 2x4 buffer.
        // Rotating 2x4 by 90 degrees CW (inverse of WL_OUTPUT_TRANSFORM_90) produces a 4x2 image:
        //   buffer (0, 3) -> upright (0, 0) [top-left]   = red
        //   buffer (0, 0) -> upright (3, 0) [top-right]  = green
        //   buffer (1, 3) -> upright (0, 1) [bottom-left] = blue
        //   buffer (1, 0) -> upright (3, 1) [bottom-right] = yellow
        comp.fillFrameAndReady(
            comp.frames[0].get(),
            [](int32_t x, int32_t y) -> uint32_t {
                if (x == 0 && y == 3) {
                    return 0xffff0000u; // ARGB red
                }
                if (x == 0 && y == 0) {
                    return 0xff00ff00u; // ARGB green
                }
                if (x == 1 && y == 3) {
                    return 0xff0000ffu; // ARGB blue
                }
                if (x == 1 && y == 0) {
                    return 0xffffff00u; // ARGB yellow
                }
                return 0xff404040u;
            },
            WL_OUTPUT_TRANSFORM_90);
        QVERIFY(comp.pump());

        const QDBusMessage reply = waitForPending(pending);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);

        const QVariantMap results = demarshalMap(reply.arguments().at(1));
        const QString uri = results.value(QStringLiteral("uri")).toString();
        QVERIFY(uri.startsWith(QLatin1String("file://")));
        const QString localPath = QUrl(uri).toLocalFile();
        QVERIFY(!localPath.isEmpty());
        QVERIFY(localPath.startsWith(m_tempDir->path()));

        const QFileInfo fi(localPath);
        QVERIFY(fi.exists());
        QVERIFY(fi.isFile());
        // Strict 0600 permissions: owner read+write, no execute/group/other bits.
        const QFileDevice::Permissions perms = fi.permissions();
        QVERIFY(perms.testFlag(QFileDevice::ReadOwner));
        QVERIFY(perms.testFlag(QFileDevice::WriteOwner));
        QVERIFY(!perms.testFlag(QFileDevice::ExeOwner));
        QVERIFY(!perms.testFlag(QFileDevice::ReadGroup));
        QVERIFY(!perms.testFlag(QFileDevice::WriteGroup));
        QVERIFY(!perms.testFlag(QFileDevice::ExeGroup));
        QVERIFY(!perms.testFlag(QFileDevice::ReadOther));
        QVERIFY(!perms.testFlag(QFileDevice::WriteOther));
        QVERIFY(!perms.testFlag(QFileDevice::ExeOther));

        const QImage decoded(localPath);
        QVERIFY(!decoded.isNull());
        QCOMPARE(decoded.size(), QSize(4, 2));
        QCOMPARE(decoded.pixelColor(0, 0), QColor(255, 0, 0));
        QCOMPARE(decoded.pixelColor(3, 0), QColor(0, 255, 0));
        QCOMPARE(decoded.pixelColor(0, 1), QColor(0, 0, 255));
        QCOMPARE(decoded.pixelColor(3, 1), QColor(255, 255, 0));

        QCOMPARE(m_portal->activeRequestCount(), 0);
        QVERIFY(comp.pump());
        QCOMPARE(comp.framesDestroyed, comp.framesCreated);
        QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
        QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);

        m_portal->setWaylandDisplay(nullptr);
    }

    void screenshotMultiMonitorCompositingAndInteractiveHook()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setInteractiveScreenshotHandler({});
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 2, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-2", 4, 0, 4, 2, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // 1. Multi-monitor non-interactive capture -> 8x2 composited PNG.
        QDBusPendingCall pending =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/multi"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{2});

        for (std::unique_ptr<FakeCaptureCompositor::SessionRecord>& sess : comp.sessions) {
            comp.sendSessionConstraints(sess.get(), 4, 2);
        }
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{2});

        for (std::unique_ptr<FakeCaptureCompositor::FrameRecord>& frame : comp.frames) {
            const uint32_t fill = (frame->session->outputName == "DP-1") ? 0xffcc2211u : 0xff1144ddu;
            comp.fillFrameAndReady(frame.get(), [fill](int32_t, int32_t) {
                return fill;
            });
        }
        QVERIFY(comp.pump());

        const QDBusMessage reply = waitForPending(pending);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
        const QString path1 =
            QUrl(demarshalMap(reply.arguments().at(1)).value(QStringLiteral("uri")).toString()).toLocalFile();
        const QImage img1(path1);
        QCOMPARE(img1.size(), QSize(8, 2));
        QCOMPARE(img1.pixelColor(1, 1), QColor(0xcc, 0x22, 0x11));
        QCOMPARE(img1.pixelColor(6, 1), QColor(0x11, 0x44, 0xdd));

        // 2. Interactive mode with wired UI handler crops the preview to 3x2.
        bool sawInteractive = false;
        m_portal->setInteractiveScreenshotHandler(
            [&sawInteractive](const PhosphorShellApp::ScreenshotPortal::InteractiveRequest& req,
                              PhosphorShellApp::ScreenshotPortal::InteractiveScreenshotFinish finish)
                -> PhosphorShellApp::ScreenshotPortal::InteractiveCancel {
                sawInteractive = true;
                finish(0u, req.image.copy(2, 0, 3, 2));
                return {};
            });

        QDBusPendingCall interCall =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/inter"),
                            QVariantMap{{QStringLiteral("interactive"), true}});
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{4});
        comp.sendSessionConstraints(comp.sessions[2].get(), 4, 2);
        comp.sendSessionConstraints(comp.sessions[3].get(), 4, 2);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{4});
        for (std::size_t i = 2; i < 4; ++i) {
            const uint32_t fill = (comp.frames[i]->session->outputName == "DP-1") ? 0xffcc2211u : 0xff1144ddu;
            comp.fillFrameAndReady(comp.frames[i].get(), [fill](int32_t, int32_t) {
                return fill;
            });
        }
        QVERIFY(comp.pump());

        const QDBusMessage interReply = waitForPending(interCall);
        QCOMPARE(interReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(interReply.arguments().size(), 2);
        QCOMPARE(interReply.arguments().at(0).toUInt(), 0u);
        QVERIFY(sawInteractive);
        const QString path2 =
            QUrl(demarshalMap(interReply.arguments().at(1)).value(QStringLiteral("uri")).toString()).toLocalFile();
        const QImage img2(path2);
        QCOMPARE(img2.size(), QSize(3, 2));
        QCOMPARE(img2.pixelColor(0, 0), QColor(0xcc, 0x22, 0x11));
        QCOMPARE(img2.pixelColor(2, 0), QColor(0x11, 0x44, 0xdd));

        m_portal->setInteractiveScreenshotHandler({});
        m_portal->setWaylandDisplay(nullptr);
    }

    void pickColorWireSignatureDddAndRgbAccuracy()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setCursorPositionProvider({});
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 100, 50, 4, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // Cursor at logical (101, 52) -> pixel (1, 2) on DP-1.
        m_portal->setCursorPositionProvider([]() {
            return QPoint(101, 52);
        });

        QDBusPendingCall pending =
            startPickColor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/color1"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});
        // PickColor must never paint cursors over the sampled pixel.
        QCOMPARE(comp.sessions[0]->options, 0u);

        comp.sendSessionConstraints(comp.sessions[0].get(), 4, 4);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});

        constexpr uint8_t kR = 0x33;
        constexpr uint8_t kG = 0x99;
        constexpr uint8_t kB = 0xCC;
        comp.fillFrameAndReady(comp.frames[0].get(), [](int32_t x, int32_t y) -> uint32_t {
            if (x == 1 && y == 2) {
                return (0xffu << 24) | (static_cast<uint32_t>(kR) << 16) | (static_cast<uint32_t>(kG) << 8)
                    | static_cast<uint32_t>(kB);
            }
            return 0xff000000u;
        });
        QVERIFY(comp.pump());

        const QDBusMessage reply = waitForPending(pending);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);

        const QVariantMap results = demarshalMap(reply.arguments().at(1));
        QVERIFY(results.contains(QStringLiteral("color")));
        const QVariant rawColor = results.value(QStringLiteral("color"));
        QVERIFY(rawColor.canConvert<QDBusArgument>());

        // Verify exact D-Bus wire signature `(ddd)`.
        const QDBusArgument colorArg = rawColor.value<QDBusArgument>();
        QCOMPARE(colorArg.currentSignature(), QStringLiteral("(ddd)"));

        double r = -1.0;
        double g = -1.0;
        double b = -1.0;
        colorArg.beginStructure();
        colorArg >> r >> g >> b;
        colorArg.endStructure();

        QVERIFY(r >= 0.0 && r <= 1.0);
        QVERIFY(g >= 0.0 && g <= 1.0);
        QVERIFY(b >= 0.0 && b <= 1.0);
        QVERIFY(std::abs(r - static_cast<double>(kR) / 255.0) < 1e-9);
        QVERIFY(std::abs(g - static_cast<double>(kG) / 255.0) < 1e-9);
        QVERIFY(std::abs(b - static_cast<double>(kB) / 255.0) < 1e-9);

        QCOMPARE(m_portal->activeRequestCount(), 0);
        QVERIFY(comp.pump());
        QCOMPARE(comp.framesDestroyed, comp.framesCreated);
        QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
        QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);

        m_portal->setCursorPositionProvider({});
        m_portal->setWaylandDisplay(nullptr);
    }

    void bufferConstraintsRenegotiationAndFailureStopped()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 6, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // 1. First frame fails with BufferConstraints. Compositor sends 6x4 constraints and second frame succeeds.
        QDBusPendingCall renegotiateCall =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/reneg"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});

        comp.sendSessionConstraints(comp.sessions[0].get(), 4, 4);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});

        comp.failFrame(comp.frames[0].get(), EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        QVERIFY(comp.pump());
        QCOMPARE(m_portal->activeRequestCount(), 1);

        comp.sendSessionConstraints(comp.sessions[0].get(), 6, 4);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{2});
        QVERIFY(comp.frames[1]->captured);

        comp.fillFrameAndReady(comp.frames[1].get(), [](int32_t, int32_t) {
            return 0xff22aa55u;
        });
        QVERIFY(comp.pump());

        const QDBusMessage renegReply = waitForPending(renegotiateCall);
        QCOMPARE(renegReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(renegReply.arguments().size(), 2);
        QCOMPARE(renegReply.arguments().at(0).toUInt(), 0u);
        const QString savedPath =
            QUrl(demarshalMap(renegReply.arguments().at(1)).value(QStringLiteral("uri")).toString()).toLocalFile();
        QCOMPARE(QImage(savedPath).size(), QSize(6, 4));

        // 2. FailureReason::Stopped cleanly returns response=2 and frees resources.
        QDBusPendingCall stoppedFrameCall =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/fstop"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{2});
        comp.sendSessionConstraints(comp.sessions.back().get(), 4, 4);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{3});
        comp.failFrame(comp.frames.back().get(), EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
        QVERIFY(comp.pump());

        const QDBusMessage fstopReply = waitForPending(stoppedFrameCall);
        QCOMPARE(fstopReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(fstopReply.arguments().size(), 2);
        QCOMPARE(fstopReply.arguments().at(0).toUInt(), 2u);

        // 3. Session.stopped cleanly returns response=2 and frees resources.
        QDBusPendingCall stoppedSessCall =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/sstop"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{3});
        comp.stopSession(comp.sessions.back().get());
        QVERIFY(comp.pump());

        const QDBusMessage sstopReply = waitForPending(stoppedSessCall);
        QCOMPARE(sstopReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(sstopReply.arguments().size(), 2);
        QCOMPARE(sstopReply.arguments().at(0).toUInt(), 2u);

        QCOMPARE(m_portal->activeRequestCount(), 0);
        QVERIFY(comp.pump());
        QCOMPARE(comp.framesDestroyed, comp.framesCreated);
        QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
        QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);

        m_portal->setWaylandDisplay(nullptr);
    }

    void requestCloseCancellationAndOwnership()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        const QString handlePath = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cancelme");
        QDBusPendingCall pending = startScreenshot(*m_client, handlePath);
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});
        comp.sendSessionConstraints(comp.sessions.back().get(), 4, 4);
        QVERIFY(comp.pump());

        // Another D-Bus peer cannot close Client 1's request handle.
        const QDBusMessage denied = callRequestClose(*m_otherClient, handlePath);
        QCOMPARE(denied.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(denied.errorName(), QDBusError::errorString(QDBusError::AccessDenied));
        QCOMPARE(m_portal->activeRequestCount(), 1);

        // Owner cancels with Request.Close() -> original call replies (1u, {}).
        const QDBusMessage closeReply = callRequestClose(*m_client, handlePath);
        QCOMPARE(closeReply.type(), QDBusMessage::ReplyMessage);

        const QDBusMessage shotReply = waitForPending(pending);
        QCOMPARE(shotReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(shotReply.arguments().size(), 2);
        QCOMPARE(shotReply.arguments().at(0).toUInt(), 1u);
        QVERIFY(demarshalMap(shotReply.arguments().at(1)).isEmpty());

        QCOMPARE(m_portal->activeRequestCount(), 0);
        QVERIFY(comp.pump());
        QCOMPARE(comp.framesDestroyed, comp.framesCreated);
        QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
        QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);

        // Same Request.Close() cancellation for PickColor -> response=1.
        const QString colorHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cancelcolor");
        QDBusPendingCall colorPending = startPickColor(*m_client, colorHandle);
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());

        QCOMPARE(callRequestClose(*m_client, colorHandle).type(), QDBusMessage::ReplyMessage);
        const QDBusMessage colorReply = waitForPending(colorPending);
        QCOMPARE(colorReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(colorReply.arguments().size(), 2);
        QCOMPARE(colorReply.arguments().at(0).toUInt(), 1u);
        QCOMPARE(m_portal->activeRequestCount(), 0);

        m_portal->setWaylandDisplay(nullptr);
    }

    void captureTimeoutAndInvalidOrDuplicateHandles()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // Invalid handles return D-Bus InvalidArgs error.
        QDBusPendingCall badDesktop =
            startScreenshot(*m_client, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath));
        const QDBusMessage badDesktopReply = waitForPending(badDesktop);
        QCOMPARE(badDesktopReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(badDesktopReply.errorName(), QDBusError::errorString(QDBusError::InvalidArgs));

        QDBusMessage shortMsg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface),
            QStringLiteral("Screenshot"));
        shortMsg << QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/freedesktop/portal/desktop/request/x")));
        QCOMPARE(callBlocking(*m_client, shortMsg).type(), QDBusMessage::ErrorMessage);

        // Duplicate active handle returns response=2 cleanly while first request stays alive.
        m_portal->setCaptureTimeoutMs(120);
        const QString dupHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/dup");
        QDBusPendingCall firstCall = startScreenshot(*m_client, dupHandle);
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);

        QDBusPendingCall secondCall = startScreenshot(*m_otherClient, dupHandle);
        const QDBusMessage dupReply = waitForPending(secondCall);
        QCOMPARE(dupReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(dupReply.arguments().size(), 2);
        QCOMPARE(dupReply.arguments().at(0).toUInt(), 2u);
        QCOMPARE(m_portal->activeRequestCount(), 1);

        // Bounded timeout fires on the stalled first capture -> response=2 and zero leaked resources.
        const QDBusMessage timeoutReply = waitForPending(firstCall, 2000);
        QCOMPARE(timeoutReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(timeoutReply.arguments().size(), 2);
        QCOMPARE(timeoutReply.arguments().at(0).toUInt(), 2u);
        QCOMPARE(m_portal->activeRequestCount(), 0);
        QVERIFY(comp.pump());
        QCOMPARE(comp.framesDestroyed, comp.framesCreated);
        QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
        QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);

        m_portal->setWaylandDisplay(nullptr);
    }

    void sharedPortalDesktopHostCoexistence()
    {
        const QString sharedService = QStringLiteral("org.freedesktop.impl.portal.desktop.testsharedshot");
        QDBusConnection hostConn = QDBusConnection::connectToBus(m_address, QStringLiteral("shared-shot-host-conn"));
        auto cleanupConn = qScopeGuard([]() {
            QDBusConnection::disconnectFromBus(QStringLiteral("shared-shot-host-conn"));
        });
        QVERIFY(hostConn.isConnected());

        PhosphorShellApp::IdleController idle(m_tempDir->filePath(QStringLiteral("idle.json")), noopPowerBackend());
        PhosphorShellApp::PortalDesktopHost host(hostConn, sharedService);
        PhosphorShellApp::FileChooserPortal fileChooser(hostConn, sharedService);
        PhosphorShellApp::IdleHolds idleHolds(&idle, hostConn);
        PhosphorShellApp::InhibitPortal inhibit(hostConn, sharedService, &idleHolds);
        PhosphorShellApp::ScreenshotPortal screenshot(hostConn, sharedService);
        screenshot.setOutputDirectory(m_tempDir->path());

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

        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &fileChooser, [&]() {
            fileChooser.setExternallyRegistered(host.isRegistered());
        });
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &inhibit, [&]() {
            inhibit.setExternallyRegistered(host.isRegistered());
        });
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &screenshot, [&]() {
            screenshot.setExternallyRegistered(host.isRegistered());
        });

        QVERIFY(host.registerPortal());
        QVERIFY(fileChooser.isRegistered());
        QVERIFY(inhibit.isRegistered());
        QVERIFY(screenshot.isRegistered());

        // Introspect /org/freedesktop/portal/desktop and verify all three interfaces appear.
        QDBusMessage introspectMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"));
        const QDBusMessage introspectReply = callBlocking(*m_client, introspectMsg);
        QCOMPARE(introspectReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(introspectReply.arguments().size(), 1);
        const QString xml = introspectReply.arguments().at(0).toString();
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.FileChooser")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.Inhibit")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.Screenshot")));

        // Verify Screenshot.version == 3u, Screenshot.AvailableTargets == 15u, and Inhibit.version == 3u.
        QDBusMessage getShotVer = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("Get"));
        getShotVer << QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface)
                   << QStringLiteral("version");
        const QDBusMessage shotVerReply = callBlocking(*m_client, getShotVer);
        QCOMPARE(shotVerReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(shotVerReply.arguments().size(), 1);
        QCOMPARE(shotVerReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        QDBusMessage getShotTargets = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("Get"));
        getShotTargets << QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface)
                       << QStringLiteral("AvailableTargets");
        const QDBusMessage shotTargetsReply = callBlocking(*m_client, getShotTargets);
        QCOMPARE(shotTargetsReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(shotTargetsReply.arguments().size(), 1);
        QCOMPARE(shotTargetsReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 15u);

        QDBusMessage getInhVer = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("Get"));
        getInhVer << QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface)
                  << QStringLiteral("version");
        const QDBusMessage inhVerReply = callBlocking(*m_client, getInhVer);
        QCOMPARE(inhVerReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(inhVerReply.arguments().size(), 1);
        QCOMPARE(inhVerReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        // Start a pending Screenshot on the shared host and verify unregisterPortal() aborts it with response=2.
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([&screenshot]() {
            screenshot.setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();
        screenshot.setWaylandDisplay(comp.clientDisplay);
        screenshot.ensureWaylandInitialized();
        QVERIFY(comp.pump());

        QDBusMessage shotMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface),
            QStringLiteral("Screenshot"));
        shotMsg << QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/freedesktop/portal/desktop/request/s/1")))
                << QStringLiteral("org.example.App") << QString() << QVariantMap{};
        QDBusPendingCall shotPending = m_client->asyncCall(shotMsg);
        QTRY_COMPARE_WITH_TIMEOUT(screenshot.activeRequestCount(), 1, 2000);

        host.unregisterPortal();
        QVERIFY(!screenshot.isRegistered());
        QCOMPARE(screenshot.activeRequestCount(), 0);

        const QDBusMessage abortedReply = waitForPending(shotPending);
        QCOMPARE(abortedReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(abortedReply.arguments().size(), 2);
        QCOMPARE(abortedReply.arguments().at(0).toUInt(), 2u);

        screenshot.setWaylandDisplay(nullptr);
    }

    void applyInverseTransformAllEightTransforms()
    {
        using Transform = PhosphorWayland::ExtImageCopyCaptureFrame::BufferTransform;

        // Build an asymmetric 2x3 image with six distinct pixels.
        QImage src(2, 3, QImage::Format_ARGB32);
        const QColor c00(10, 20, 30);
        const QColor c10(40, 50, 60);
        const QColor c01(70, 80, 90);
        const QColor c11(100, 110, 120);
        const QColor c02(130, 140, 150);
        const QColor c12(160, 170, 180);
        src.setPixelColor(0, 0, c00);
        src.setPixelColor(1, 0, c10);
        src.setPixelColor(0, 1, c01);
        src.setPixelColor(1, 1, c11);
        src.setPixelColor(0, 2, c02);
        src.setPixelColor(1, 2, c12);

        const QImage tNormal = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Normal);
        QCOMPARE(tNormal.size(), QSize(2, 3));
        QCOMPARE(tNormal.pixelColor(0, 0), c00);
        QCOMPARE(tNormal.pixelColor(1, 2), c12);

        const QImage t90 = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Rotated90);
        QCOMPARE(t90.size(), QSize(3, 2));
        QCOMPARE(t90.pixelColor(0, 0), c02);
        QCOMPARE(t90.pixelColor(2, 0), c00);
        QCOMPARE(t90.pixelColor(0, 1), c12);
        QCOMPARE(t90.pixelColor(2, 1), c10);

        const QImage t180 = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Rotated180);
        QCOMPARE(t180.size(), QSize(2, 3));
        QCOMPARE(t180.pixelColor(0, 0), c12);
        QCOMPARE(t180.pixelColor(1, 0), c02);
        QCOMPARE(t180.pixelColor(0, 2), c10);
        QCOMPARE(t180.pixelColor(1, 2), c00);

        const QImage t270 = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Rotated270);
        QCOMPARE(t270.size(), QSize(3, 2));
        QCOMPARE(t270.pixelColor(0, 0), c10);
        QCOMPARE(t270.pixelColor(2, 0), c12);
        QCOMPARE(t270.pixelColor(0, 1), c00);
        QCOMPARE(t270.pixelColor(2, 1), c02);

        const QImage tFlip = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Flipped);
        QCOMPARE(tFlip.size(), QSize(2, 3));
        QCOMPARE(tFlip.pixelColor(0, 0), c10);
        QCOMPARE(tFlip.pixelColor(1, 0), c00);
        QCOMPARE(tFlip.pixelColor(0, 2), c12);
        QCOMPARE(tFlip.pixelColor(1, 2), c02);

        const QImage tFlip90 = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Flipped90);
        QCOMPARE(tFlip90.size(), QSize(3, 2));
        QCOMPARE(tFlip90.pixelColor(0, 0), c00);
        QCOMPARE(tFlip90.pixelColor(2, 0), c02);
        QCOMPARE(tFlip90.pixelColor(0, 1), c10);
        QCOMPARE(tFlip90.pixelColor(2, 1), c12);

        const QImage tFlip180 = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Flipped180);
        QCOMPARE(tFlip180.size(), QSize(2, 3));
        QCOMPARE(tFlip180.pixelColor(0, 0), c02);
        QCOMPARE(tFlip180.pixelColor(1, 0), c12);
        QCOMPARE(tFlip180.pixelColor(0, 2), c00);
        QCOMPARE(tFlip180.pixelColor(1, 2), c10);

        const QImage tFlip270 = PhosphorShellApp::ScreenshotPortal::applyInverseTransform(src, Transform::Flipped270);
        QCOMPARE(tFlip270.size(), QSize(3, 2));
        QCOMPARE(tFlip270.pixelColor(0, 0), c12);
        QCOMPARE(tFlip270.pixelColor(2, 0), c10);
        QCOMPARE(tFlip270.pixelColor(0, 1), c02);
        QCOMPARE(tFlip270.pixelColor(2, 1), c00);
    }

    void constraintsChangeMidFlightPreservesAttachedBuffer()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 6, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        QDBusPendingCall call =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/midflight"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});

        comp.sendSessionConstraints(comp.sessions[0].get(), 4, 4);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});
        QVERIFY(comp.frames[0]->attachedBuffer != nullptr);

        struct BufferDestroyTracker
        {
            wl_listener listener{};
            bool destroyed = false;
        } tracker;
        tracker.listener.notify = [](wl_listener* listener, void*) {
            static_assert(std::is_standard_layout_v<BufferDestroyTracker>
                          && offsetof(BufferDestroyTracker, listener) == 0);
            auto* self = static_cast<BufferDestroyTracker*>(static_cast<void*>(listener));
            self->destroyed = true;
        };
        wl_resource_add_destroy_listener(comp.frames[0]->attachedBuffer, &tracker.listener);
        auto removeListener = qScopeGuard([&tracker]() {
            if (!tracker.destroyed) {
                wl_list_remove(&tracker.listener.link);
            }
        });

        // Compositor updates constraints while frame 1 is still in flight.
        // Client must keep the attached wl_buffer alive until frame 1 finishes.
        comp.sendSessionConstraints(comp.sessions[0].get(), 6, 4);
        QVERIFY(comp.pump());
        QVERIFY(!tracker.destroyed);
        QCOMPARE(comp.frames.size(), std::size_t{1});

        // Now fail frame 1 with BufferConstraints. Client reallocates immediately and starts frame 2.
        comp.failFrame(comp.frames[0].get(), EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        QVERIFY(comp.pump());
        QVERIFY(tracker.destroyed);
        QCOMPARE(comp.frames.size(), std::size_t{2});
        QVERIFY(comp.frames[1]->captured);

        comp.fillFrameAndReady(comp.frames[1].get(), [](int32_t, int32_t) {
            return 0xff336699u;
        });
        QVERIFY(comp.pump());

        const QDBusMessage reply = waitForPending(call);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
        const QString savedPath =
            QUrl(demarshalMap(reply.arguments().at(1)).value(QStringLiteral("uri")).toString()).toLocalFile();
        QCOMPARE(QImage(savedPath).size(), QSize(6, 4));
    }

    void compositeOutputsAt64MpCap()
    {
        QImage tile(4, 4, QImage::Format_ARGB32);
        tile.fill(QColor(0x20, 0x40, 0x80));

        // Two outputs spanning a 9600x2160 logical bounding box at 2x scale -> 19200x4320 (> 64 MP).
        const std::vector<PhosphorShellApp::ScreenshotPortal::OutputImage> outputs{
            {tile, QRect(0, 0, 2, 2), 2.0},
            {tile, QRect(9598, 2158, 2, 2), 2.0},
        };

        QRect logicalBounds;
        const QImage canvas = PhosphorShellApp::ScreenshotPortal::compositeOutputs(outputs, &logicalBounds);
        QVERIFY(!canvas.isNull());
        QCOMPARE(logicalBounds, QRect(0, 0, 9600, 2160));
        QVERIFY(canvas.width() <= PhosphorShellApp::ScreenshotPortal::kMaxCompositeDimension);
        QVERIFY(canvas.height() <= PhosphorShellApp::ScreenshotPortal::kMaxCompositeDimension);
        QVERIFY(static_cast<qint64>(canvas.width()) * static_cast<qint64>(canvas.height())
                <= PhosphorShellApp::ScreenshotPortal::kMaxCompositePixels);
    }

    void peerDisconnectCleanup()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        auto ephemeral = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("screenshot-ephemeral")));
        auto cleanupEphemeral = qScopeGuard([&ephemeral]() {
            ephemeral.reset();
            QDBusConnection::disconnectFromBus(QStringLiteral("screenshot-ephemeral"));
        });
        QVERIFY(ephemeral->isConnected());

        (void)startScreenshot(*ephemeral, QStringLiteral("/org/freedesktop/portal/desktop/request/eph/r1"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});

        // Disconnecting the peer releases the pending request and destroys its Wayland capture resources.
        ephemeral.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("screenshot-ephemeral"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 0, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.framesDestroyed, comp.framesCreated);
        QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
        QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);
    }

    void pickColorRotatedScaledMultiMonitor()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setCursorPositionProvider({});
            m_portal->setWaylandDisplay(nullptr);
        });
        // DP-1 at (0,0) normal 1x, DP-2 at (100,0) 2x scale and WL_OUTPUT_TRANSFORM_90.
        // Mode 4x8 rotated 90 degrees at 2x scale yields logical 4x2 at (100, 0).
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 100, 100, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-2", 100, 0, 4, 8, 2, WL_OUTPUT_TRANSFORM_90});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // Cursor at logical (101, 1) -> offset (1, 1) on DP-2 -> 2x upright pixel (2, 2).
        // Under WL_OUTPUT_TRANSFORM_90 (4x8 buffer -> 8x4 upright via 90 deg CW):
        //   upright (x', y') = (H - 1 - y, x) => (2, 2) comes from buffer (x=2, y=5).
        m_portal->setCursorPositionProvider([]() {
            return QPoint(101, 1);
        });

        QDBusPendingCall call =
            startPickColor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/rotcolor"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});
        QCOMPARE(comp.sessions[0]->outputName, std::string("DP-2"));

        comp.sendSessionConstraints(comp.sessions[0].get(), 4, 8);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});

        constexpr uint8_t kR = 0xAA;
        constexpr uint8_t kG = 0x55;
        constexpr uint8_t kB = 0x11;
        comp.fillFrameAndReady(
            comp.frames[0].get(),
            [](int32_t x, int32_t y) -> uint32_t {
                if (x == 2 && y == 5) {
                    return (0xffu << 24) | (static_cast<uint32_t>(kR) << 16) | (static_cast<uint32_t>(kG) << 8)
                        | static_cast<uint32_t>(kB);
                }
                return 0xff000000u;
            },
            WL_OUTPUT_TRANSFORM_90);
        QVERIFY(comp.pump());

        const QDBusMessage reply = waitForPending(call);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);

        const QVariantMap results = demarshalMap(reply.arguments().at(1));
        const QDBusArgument colorArg = results.value(QStringLiteral("color")).value<QDBusArgument>();
        QCOMPARE(colorArg.currentSignature(), QStringLiteral("(ddd)"));
        double r = -1.0;
        double g = -1.0;
        double b = -1.0;
        colorArg.beginStructure();
        colorArg >> r >> g >> b;
        colorArg.endStructure();
        QVERIFY(std::abs(r - static_cast<double>(kR) / 255.0) < 1e-9);
        QVERIFY(std::abs(g - static_cast<double>(kG) / 255.0) < 1e-9);
        QVERIFY(std::abs(b - static_cast<double>(kB) / 255.0) < 1e-9);
    }

    void explicitDisplayOutputGlobalRemove()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 2, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-2", 4, 0, 4, 2, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        // Withdraw DP-2 before capturing. Only DP-1 should be captured.
        comp.removeOutput("DP-2");
        QVERIFY(comp.pump());

        QDBusPendingCall call =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/afterremove"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});
        QCOMPARE(comp.sessions[0]->outputName, std::string("DP-1"));

        comp.sendSessionConstraints(comp.sessions[0].get(), 4, 2);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});
        comp.fillFrameAndReady(comp.frames[0].get(), [](int32_t, int32_t) {
            return 0xff4488ccu;
        });
        QVERIFY(comp.pump());

        const QDBusMessage reply = waitForPending(call);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
        const QString savedPath =
            QUrl(demarshalMap(reply.arguments().at(1)).value(QStringLiteral("uri")).toString()).toLocalFile();
        QCOMPARE(QImage(savedPath).size(), QSize(4, 2));
    }

    void interactiveCancelAndStaleFinishWritesNoOrphanPng()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setInteractiveScreenshotHandler({});
            m_portal->setInteractiveColorHandler({});
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        PhosphorShellApp::ScreenshotPortal::InteractiveScreenshotFinish savedFinish;
        bool cancelCalled = false;
        m_portal->setInteractiveScreenshotHandler(
            [&savedFinish, &cancelCalled](const PhosphorShellApp::ScreenshotPortal::InteractiveRequest&,
                                          PhosphorShellApp::ScreenshotPortal::InteractiveScreenshotFinish finish)
                -> PhosphorShellApp::ScreenshotPortal::InteractiveCancel {
                savedFinish = std::move(finish);
                return [&cancelCalled]() {
                    cancelCalled = true;
                };
            });

        // Use a short capture timeout to also verify interactive handoff stops the capture timer.
        m_portal->setCaptureTimeoutMs(80);
        const QString handle = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/intercancel");
        QDBusPendingCall call = startScreenshot(*m_client, handle, QVariantMap{{QStringLiteral("interactive"), true}});
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());
        QCOMPARE(comp.sessions.size(), std::size_t{1});
        comp.sendSessionConstraints(comp.sessions[0].get(), 4, 4);
        QVERIFY(comp.pump());
        QCOMPARE(comp.frames.size(), std::size_t{1});
        comp.fillFrameAndReady(comp.frames[0].get(), [](int32_t, int32_t) {
            return 0xff112233u;
        });
        QVERIFY(comp.pump());
        QVERIFY(static_cast<bool>(savedFinish));

        // Wait past captureTimeoutMs. Interactive request must remain open.
        QTest::qWait(150);
        QCOMPARE(m_portal->activeRequestCount(), 1);
        QVERIFY(!cancelCalled);

        // Cancel via Request.Close() and invoke stale finish() afterwards. Zero PNG files may be written.
        QCOMPARE(callRequestClose(*m_client, handle).type(), QDBusMessage::ReplyMessage);
        const QDBusMessage reply = waitForPending(call);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 2);
        QCOMPARE(reply.arguments().at(0).toUInt(), 1u);
        QVERIFY(cancelCalled);
        QCOMPARE(m_portal->activeRequestCount(), 0);

        QImage dummy(4, 4, QImage::Format_ARGB32);
        dummy.fill(Qt::red);
        savedFinish(0u, dummy);
        const QStringList pngFiles = QDir(m_tempDir->path()).entryList({QStringLiteral("*.png")}, QDir::Files);
        QVERIFY(pngFiles.isEmpty());

        // Interactive PickColor normalizes arbitrary non-zero response codes to 2u.
        m_portal->setInteractiveColorHandler([](const QString&, const QString&, const QString&,
                                                PhosphorShellApp::ScreenshotPortal::InteractiveColorFinish finish)
                                                 -> PhosphorShellApp::ScreenshotPortal::InteractiveCancel {
            finish(99u, {});
            return {};
        });
        QDBusPendingCall colorCall =
            startPickColor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/intercolor"));
        const QDBusMessage colorReply = waitForPending(colorCall);
        QCOMPARE(colorReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(colorReply.arguments().size(), 2);
        QCOMPARE(colorReply.arguments().at(0).toUInt(), 2u);
    }

    void compositorLostAbortsInFlightAndLatchesQtDisplay()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 4, 4, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.advertiseCaptureGlobals();

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());

        QDBusPendingCall inFlight =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/lost1"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
        QVERIFY(comp.pump());

        QVERIFY(QMetaObject::invokeMethod(m_portal.get(), "handleCompositorLost", Qt::DirectConnection));
        QCOMPARE(m_portal->activeRequestCount(), 0);
        QVERIFY(!m_portal->isWaylandInitialized());

        const QDBusMessage lostReply = waitForPending(inFlight);
        QCOMPARE(lostReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(lostReply.arguments().size(), 2);
        QCOMPARE(lostReply.arguments().at(0).toUInt(), 2u);

        // Switch back to Qt display mode. Compositor loss stays latched and calls return response=2.
        m_portal->setWaylandDisplay(nullptr);
        m_portal->ensureWaylandInitialized();
        QVERIFY(!m_portal->isWaylandInitialized());

        QDBusPendingCall afterShot =
            startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/lost2"));
        const QDBusMessage afterShotReply = waitForPending(afterShot);
        QCOMPARE(afterShotReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(afterShotReply.arguments().size(), 2);
        QCOMPARE(afterShotReply.arguments().at(0).toUInt(), 2u);

        QDBusPendingCall afterColor =
            startPickColor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/lost3"));
        const QDBusMessage afterColorReply = waitForPending(afterColor);
        QCOMPARE(afterColorReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(afterColorReply.arguments().size(), 2);
        QCOMPARE(afterColorReply.arguments().at(0).toUInt(), 2u);
    }

    void v3PropertiesIntrospectionAndTargetValidation()
    {
        QDBusMessage introspect = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"));
        const QDBusMessage xmlReply = callBlocking(*m_client, introspect);
        QCOMPARE(xmlReply.type(), QDBusMessage::ReplyMessage);
        const QString xml = xmlReply.arguments().value(0).toString();
        QVERIFY(xml.contains(QLatin1String("AvailableTargets")));
        QVERIFY(xml.contains(QLatin1String("version")));

        auto getProp = [&](const QString& propName) {
            QDBusMessage msg = QDBusMessage::createMethodCall(
                m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath),
                QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
            msg << QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface) << propName;
            return callBlocking(*m_client, msg);
        };

        const QDBusMessage verReply = getProp(QStringLiteral("version"));
        QCOMPARE(verReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(verReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        const QDBusMessage targetsReply = getProp(QStringLiteral("AvailableTargets"));
        QCOMPARE(targetsReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(targetsReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(),
                 PhosphorShellApp::ScreenshotPortal::kAvailableTargets);

        QDBusMessage getAll = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
        getAll << QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface);
        const QDBusMessage allReply = callBlocking(*m_client, getAll);
        QCOMPARE(allReply.type(), QDBusMessage::ReplyMessage);
        const QVariantMap props = demarshalMap(allReply.arguments().at(0));
        QCOMPARE(props.value(QStringLiteral("version")).toUInt(), 3u);
        QCOMPARE(props.value(QStringLiteral("AvailableTargets")).toUInt(), 15u);

        QDBusMessage setTargets = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Set"));
        setTargets << QString::fromLatin1(PhosphorShellApp::ScreenshotPortal::kScreenshotInterface)
                   << QStringLiteral("AvailableTargets") << QVariant::fromValue(QDBusVariant(1u));
        const QDBusMessage setReply = callBlocking(*m_client, setTargets);
        QCOMPARE(setReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(setReply.errorName(), QDBusError::errorString(QDBusError::PropertyReadOnly));

        // Invalid target values: 0, bitmask (3 = Screen|Window), unknown bit (16), wrong type (string / int).
        const QList<QVariant> invalidTargets{
            QVariant::fromValue(0u),  QVariant::fromValue(3u),
            QVariant::fromValue(16u), QVariant::fromValue(QStringLiteral("screen")),
            QVariant::fromValue(-1),
        };
        for (int i = 0; i < invalidTargets.size(); ++i) {
            QDBusPendingCall call =
                startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/inv%1").arg(i),
                                QVariantMap{{QStringLiteral("target"), invalidTargets.at(i)}});
            const QDBusMessage reply = waitForPending(call);
            QCOMPARE(reply.type(), QDBusMessage::ErrorMessage);
            QCOMPARE(reply.errorName(), QDBusError::errorString(QDBusError::InvalidArgs));
        }
        QCOMPARE(m_portal->activeRequestCount(), 0);
    }

    void v3TargetsScreenAreaWindowAndActiveWindow()
    {
        FakeCaptureCompositor comp;
        auto detach = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
            m_portal->setInteractiveScreenshotHandler({});
            m_portal->setWindowPickerHandler({});
            m_portal->setActiveWindowProvider({});
        });
        comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 8, 6, 1, WL_OUTPUT_TRANSFORM_NORMAL});
        comp.addToplevel(FakeCaptureCompositor::ToplevelConfig{
            .identifier = "win-1",
            .title = "Browser",
            .appId = "org.example.Browser",
        });
        comp.addToplevel(FakeCaptureCompositor::ToplevelConfig{
            .identifier = "win-2",
            .title = "Terminal",
            .appId = "org.example.Terminal",
        });
        comp.advertiseCaptureGlobals(/*withToplevels=*/true);

        m_portal->setWaylandDisplay(comp.clientDisplay);
        m_portal->ensureWaylandInitialized();
        QVERIFY(comp.pump());
        QVERIFY(m_portal->canCaptureOutputs());
        QVERIFY(m_portal->canCaptureToplevels());

        // 1. target = Screen (1u), non-interactive: captures full output directly.
        {
            QDBusPendingCall pending = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/screen1"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetScreen},
                            {QStringLiteral("interactive"), false}});
            QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
            QVERIFY(comp.pump());
            QCOMPARE(comp.sessions.size(), std::size_t{1});
            QCOMPARE(comp.sessions.back()->isWindow, false);
            comp.sendSessionConstraints(comp.sessions.back().get(), 8, 6);
            QVERIFY(comp.pump());
            QCOMPARE(comp.frames.size(), std::size_t{1});
            comp.fillFrameAndReady(comp.frames.back().get(), [](int32_t, int32_t) -> uint32_t {
                return 0xFF102030u;
            });
            QVERIFY(comp.pump());

            const QDBusMessage reply = waitForPending(pending);
            QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(reply.arguments().size(), 2);
            QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
            const QString uri = demarshalMap(reply.arguments().at(1)).value(QStringLiteral("uri")).toString();
            const QImage saved(QUrl(uri).toLocalFile());
            QCOMPARE(saved.size(), QSize(8, 6));
        }

        // 2. target = Area (4u) with interactive=false STILL invokes interactive handler with target=4u.
        {
            quint32 observedTarget = 0u;
            m_portal->setInteractiveScreenshotHandler(
                [&observedTarget](const PhosphorShellApp::ScreenshotPortal::InteractiveRequest& req,
                                  PhosphorShellApp::ScreenshotPortal::InteractiveScreenshotFinish finish) {
                    observedTarget = req.target;
                    finish(0u, req.image.copy(1, 1, 4, 3));
                    return PhosphorShellApp::ScreenshotPortal::InteractiveCancel{};
                });
            QDBusPendingCall pending =
                startScreenshot(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/area1"),
                                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetArea},
                                            {QStringLiteral("interactive"), false}});
            QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
            QVERIFY(comp.pump());
            QCOMPARE(comp.sessions.size(), std::size_t{2});
            QCOMPARE(comp.sessions.back()->isWindow, false);
            comp.sendSessionConstraints(comp.sessions.back().get(), 8, 6);
            QVERIFY(comp.pump());
            QCOMPARE(comp.frames.size(), std::size_t{2});
            comp.fillFrameAndReady(comp.frames.back().get(), [](int32_t, int32_t) -> uint32_t {
                return 0xFF405060u;
            });
            QVERIFY(comp.pump());

            const QDBusMessage reply = waitForPending(pending);
            QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(reply.arguments().size(), 2);
            QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
            QCOMPARE(observedTarget, PhosphorShellApp::ScreenshotPortal::kTargetArea);
            const QString uri = demarshalMap(reply.arguments().at(1)).value(QStringLiteral("uri")).toString();
            const QImage saved(QUrl(uri).toLocalFile());
            QCOMPARE(saved.size(), QSize(4, 3));
            m_portal->setInteractiveScreenshotHandler({});
        }

        // 3. target = Window (2u) invokes window picker and captures chosen toplevel.
        {
            std::vector<QString> candidateIds;
            m_portal->setWindowPickerHandler(
                [&candidateIds](const PhosphorShellApp::ScreenshotPortal::WindowPickRequest& req,
                                PhosphorShellApp::ScreenshotPortal::WindowPickerFinish finish) {
                    for (const auto& cand : req.candidates) {
                        candidateIds.push_back(cand.id);
                    }
                    finish(0u, QStringLiteral("win-2"));
                    return PhosphorShellApp::ScreenshotPortal::InteractiveCancel{};
                });
            QDBusPendingCall pending = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/win1"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetWindow}});
            QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
            QVERIFY(comp.pump());
            QCOMPARE(candidateIds.size(), std::size_t{2});
            QCOMPARE(comp.sessions.size(), std::size_t{3});
            QCOMPARE(comp.sessions.back()->isWindow, true);
            QCOMPARE(comp.sessions.back()->outputName, std::string("win-2"));
            comp.sendSessionConstraints(comp.sessions.back().get(), 6, 4);
            QVERIFY(comp.pump());
            QCOMPARE(comp.frames.size(), std::size_t{3});
            comp.fillFrameAndReady(comp.frames.back().get(), [](int32_t, int32_t) -> uint32_t {
                return 0xFF22AA44u;
            });
            QVERIFY(comp.pump());

            const QDBusMessage reply = waitForPending(pending);
            QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(reply.arguments().size(), 2);
            QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
            const QString uri = demarshalMap(reply.arguments().at(1)).value(QStringLiteral("uri")).toString();
            const QImage saved(QUrl(uri).toLocalFile());
            QCOMPARE(saved.size(), QSize(6, 4));
            QCOMPARE(saved.pixelColor(0, 0), QColor(0x22, 0xAA, 0x44));

            // User cancellation in window picker returns response=1.
            m_portal->setWindowPickerHandler([](const PhosphorShellApp::ScreenshotPortal::WindowPickRequest&,
                                                PhosphorShellApp::ScreenshotPortal::WindowPickerFinish finish) {
                finish(1u, {});
                return PhosphorShellApp::ScreenshotPortal::InteractiveCancel{};
            });
            QDBusPendingCall cancelled = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/wincancel"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetWindow}});
            const QDBusMessage cancelReply = waitForPending(cancelled);
            QCOMPARE(cancelReply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(cancelReply.arguments().size(), 2);
            QCOMPARE(cancelReply.arguments().at(0).toUInt(), 1u);
            m_portal->setWindowPickerHandler({});
        }

        // 4. target = Active Window (8u) without an ActiveWindowProvider returns response=2
        // and never falls back to an arbitrary toplevel.
        {
            m_portal->setActiveWindowProvider({});
            const std::size_t sessionsBefore = comp.sessions.size();
            QDBusPendingCall noProvider = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/active_noprov"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetActiveWindow}});
            const QDBusMessage noProviderReply = waitForPending(noProvider);
            QCOMPARE(noProviderReply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(noProviderReply.arguments().size(), 2);
            QCOMPARE(noProviderReply.arguments().at(0).toUInt(), 2u);
            QCOMPARE(comp.sessions.size(), sessionsBefore);
            QCOMPARE(m_portal->activeRequestCount(), 0);
        }

        // 5. target = Active Window (8u) uses ActiveWindowProvider and captures that toplevel.
        {
            QString activeId = QStringLiteral("win-1");
            m_portal->setActiveWindowProvider([&activeId]() {
                return activeId;
            });
            QDBusPendingCall pending = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/active1"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetActiveWindow}});
            QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
            QVERIFY(comp.pump());
            QCOMPARE(comp.sessions.size(), std::size_t{4});
            QCOMPARE(comp.sessions.back()->isWindow, true);
            QCOMPARE(comp.sessions.back()->outputName, std::string("win-1"));
            comp.sendSessionConstraints(comp.sessions.back().get(), 5, 5);
            QVERIFY(comp.pump());
            QCOMPARE(comp.frames.size(), std::size_t{4});
            comp.fillFrameAndReady(comp.frames.back().get(), [](int32_t, int32_t) -> uint32_t {
                return 0xFFCC3311u;
            });
            QVERIFY(comp.pump());

            const QDBusMessage reply = waitForPending(pending);
            QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(reply.arguments().size(), 2);
            QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
            const QString uri = demarshalMap(reply.arguments().at(1)).value(QStringLiteral("uri")).toString();
            const QImage saved(QUrl(uri).toLocalFile());
            QCOMPARE(saved.size(), QSize(5, 5));
            QCOMPARE(saved.pixelColor(0, 0), QColor(0xCC, 0x33, 0x11));

            // No active window returns response=2 cleanly.
            activeId.clear();
            QDBusPendingCall missing = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/active2"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetActiveWindow}});
            const QDBusMessage missingReply = waitForPending(missing);
            QCOMPARE(missingReply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(missingReply.arguments().size(), 2);
            QCOMPARE(missingReply.arguments().at(0).toUInt(), 2u);
            QCOMPARE(m_portal->activeRequestCount(), 0);
        }

        // Verify zero Wayland proxy leaks across all captures.
        QVERIFY(comp.pump());
        QCOMPARE(comp.framesDestroyed, comp.framesCreated);
        QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
        QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);
    }

    void v3LazyWaylandSyncAndToplevelCloseEdgeCases()
    {
        auto waitForSessionCount = [](FakeCaptureCompositor& comp, std::size_t expected, int timeoutMs = 2000) {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < timeoutMs) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                if (!comp.pump(2)) {
                    return false;
                }
                if (comp.sessions.size() == expected) {
                    return true;
                }
            }
            return comp.sessions.size() == expected;
        };

        auto cleanup = qScopeGuard([this]() {
            m_portal->setWaylandDisplay(nullptr);
            m_portal->setWindowPickerHandler({});
            m_portal->setActiveWindowProvider({});
        });

        // 1. Lazy first-call async Wayland sync for target=Window without prior ensureWaylandInitialized().
        {
            FakeCaptureCompositor comp;
            auto detach = qScopeGuard([this]() {
                m_portal->setWaylandDisplay(nullptr);
            });
            comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 8, 6, 1, WL_OUTPUT_TRANSFORM_NORMAL});
            comp.addToplevel(FakeCaptureCompositor::ToplevelConfig{
                .identifier = "lazy-win-1",
                .title = "Lazy Window",
                .appId = "org.example.Lazy",
            });
            comp.advertiseCaptureGlobals(/*withToplevels=*/true);

            m_portal->setWaylandDisplay(comp.clientDisplay);
            QVERIFY(!m_portal->isWaylandInitialized());

            QDBusPendingCall pending = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/lazy_win"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetWindow}});
            QVERIFY(waitForSessionCount(comp, 1));
            QCOMPARE(comp.sessions[0]->isWindow, true);
            QCOMPARE(comp.sessions[0]->outputName, std::string("lazy-win-1"));
            comp.sendSessionConstraints(comp.sessions[0].get(), 4, 4);
            QVERIFY(comp.pump());
            QCOMPARE(comp.frames.size(), std::size_t{1});
            comp.fillFrameAndReady(comp.frames[0].get(), [](int32_t, int32_t) -> uint32_t {
                return 0xFF112233u;
            });
            QVERIFY(comp.pump());

            const QDBusMessage reply = waitForPending(pending);
            QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(reply.arguments().size(), 2);
            QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
            QVERIFY(comp.pump());
            QCOMPARE(comp.framesDestroyed, comp.framesCreated);
            QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
            QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);
        }

        // 2. Lazy first-call async Wayland sync for target=ActiveWindow without prior ensureWaylandInitialized().
        {
            FakeCaptureCompositor comp;
            auto detach = qScopeGuard([this]() {
                m_portal->setWaylandDisplay(nullptr);
                m_portal->setActiveWindowProvider({});
            });
            comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 8, 6, 1, WL_OUTPUT_TRANSFORM_NORMAL});
            comp.addToplevel(FakeCaptureCompositor::ToplevelConfig{
                .identifier = "lazy-active-1",
                .title = "Lazy Active",
                .appId = "org.example.Active",
            });
            comp.advertiseCaptureGlobals(/*withToplevels=*/true);

            m_portal->setActiveWindowProvider([]() {
                return QStringLiteral("lazy-active-1");
            });
            m_portal->setWaylandDisplay(comp.clientDisplay);
            QVERIFY(!m_portal->isWaylandInitialized());

            QDBusPendingCall pending = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/lazy_active"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetActiveWindow}});
            QVERIFY(waitForSessionCount(comp, 1));
            QCOMPARE(comp.sessions[0]->isWindow, true);
            QCOMPARE(comp.sessions[0]->outputName, std::string("lazy-active-1"));
            comp.sendSessionConstraints(comp.sessions[0].get(), 4, 3);
            QVERIFY(comp.pump());
            QCOMPARE(comp.frames.size(), std::size_t{1});
            comp.fillFrameAndReady(comp.frames[0].get(), [](int32_t, int32_t) -> uint32_t {
                return 0xFF445566u;
            });
            QVERIFY(comp.pump());

            const QDBusMessage reply = waitForPending(pending);
            QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(reply.arguments().size(), 2);
            QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
            QVERIFY(comp.pump());
            QCOMPARE(comp.framesDestroyed, comp.framesCreated);
            QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
            QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);
        }

        // 3. Toplevel closes while window picker is open, and toplevel closes mid-capture.
        {
            FakeCaptureCompositor comp;
            auto detach = qScopeGuard([this]() {
                m_portal->setWaylandDisplay(nullptr);
                m_portal->setWindowPickerHandler({});
                m_portal->setActiveWindowProvider({});
            });
            comp.addOutput(FakeCaptureCompositor::OutputConfig{"DP-1", 0, 0, 8, 6, 1, WL_OUTPUT_TRANSFORM_NORMAL});
            comp.addToplevel(FakeCaptureCompositor::ToplevelConfig{
                .identifier = "closing-win",
                .title = "Closing",
                .appId = "org.example.Closing",
            });
            comp.addToplevel(FakeCaptureCompositor::ToplevelConfig{
                .identifier = "midcap-win",
                .title = "MidCapture",
                .appId = "org.example.MidCapture",
            });
            comp.advertiseCaptureGlobals(/*withToplevels=*/true);

            m_portal->setWaylandDisplay(comp.clientDisplay);
            m_portal->ensureWaylandInitialized();
            QVERIFY(comp.pump());

            // 3a. Toplevel closes while picker is open, then user selects that closed toplevel.
            PhosphorShellApp::ScreenshotPortal::WindowPickerFinish heldFinish;
            m_portal->setWindowPickerHandler(
                [&heldFinish](const PhosphorShellApp::ScreenshotPortal::WindowPickRequest&,
                              PhosphorShellApp::ScreenshotPortal::WindowPickerFinish finish) {
                    heldFinish = std::move(finish);
                    return PhosphorShellApp::ScreenshotPortal::InteractiveCancel{};
                });
            QDBusPendingCall pickCall = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/close_picker"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetWindow}});
            QTRY_VERIFY_WITH_TIMEOUT(static_cast<bool>(heldFinish), 2000);
            comp.closeToplevel("closing-win");
            QVERIFY(comp.pump());
            heldFinish(0u, QStringLiteral("closing-win"));

            const QDBusMessage closedPickReply = waitForPending(pickCall);
            QCOMPARE(closedPickReply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(closedPickReply.arguments().size(), 2);
            QCOMPARE(closedPickReply.arguments().at(0).toUInt(), 2u);
            QCOMPARE(comp.sessions.size(), std::size_t{0});
            QCOMPARE(m_portal->activeRequestCount(), 0);
            m_portal->setWindowPickerHandler({});

            // 3b. Toplevel closes mid-capture (emits closed + session.stopped).
            m_portal->setActiveWindowProvider([]() {
                return QStringLiteral("midcap-win");
            });
            QDBusPendingCall midCapCall = startScreenshot(
                *m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/v3/close_midcap"),
                QVariantMap{{QStringLiteral("target"), PhosphorShellApp::ScreenshotPortal::kTargetActiveWindow}});
            QTRY_COMPARE_WITH_TIMEOUT(m_portal->activeRequestCount(), 1, 2000);
            QVERIFY(comp.pump());
            QCOMPARE(comp.sessions.size(), std::size_t{1});
            comp.sendSessionConstraints(comp.sessions[0].get(), 6, 4);
            QVERIFY(comp.pump());
            QCOMPARE(comp.frames.size(), std::size_t{1});

            comp.closeToplevel("midcap-win");
            QVERIFY(comp.pump());
            const QDBusMessage midCapReply = waitForPending(midCapCall);
            QCOMPARE(midCapReply.type(), QDBusMessage::ReplyMessage);
            QCOMPARE(midCapReply.arguments().size(), 2);
            QCOMPARE(midCapReply.arguments().at(0).toUInt(), 2u);
            QCOMPARE(m_portal->activeRequestCount(), 0);
            QVERIFY(comp.pump());
            QCOMPARE(comp.framesDestroyed, comp.framesCreated);
            QCOMPARE(comp.sessionsDestroyed, comp.sessionsCreated);
            QCOMPARE(comp.sourcesDestroyed, comp.sourcesCreated);
        }
    }
};

QTEST_MAIN(TestScreenshotPortal)
#include "test_screenshot_portal.moc"
