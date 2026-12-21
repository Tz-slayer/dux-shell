#include "screenshot/screenshot_wayland.hpp"

#include "screenshot/screenshot_image.hpp"

#include "cursor-shape-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
// wlr-layer-shell protocol uses C parameter name `namespace`, which is a reserved keyword in C++.
#define namespace wl_namespace
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"

#include <linux/input-event-codes.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace dms::screenshot {

namespace {

struct ShmWlBuffer {
    int fd = -1;
    uint8_t* data = nullptr;
    size_t sizeBytes = 0;
    int width = 0;
    int height = 0;
    int stride = 0;
    uint32_t format = WL_SHM_FORMAT_ARGB8888;
    wl_shm_pool* pool = nullptr;
    wl_buffer* wlBuf = nullptr;

    ~ShmWlBuffer() {
        if (wlBuf != nullptr) wl_buffer_destroy(wlBuf);
        if (pool != nullptr) wl_shm_pool_destroy(pool);
        if (data != nullptr && data != MAP_FAILED) ::munmap(data, sizeBytes);
        if (fd >= 0) ::close(fd);
    }

    ShmWlBuffer() = default;
    ShmWlBuffer(const ShmWlBuffer&) = delete;
    ShmWlBuffer& operator=(const ShmWlBuffer&) = delete;

    static std::unique_ptr<ShmWlBuffer> create(
        wl_shm* shm, int w, int h, int strideBytes, uint32_t wlFmt) {
        if (shm == nullptr || w <= 0 || h <= 0 || strideBytes <= 0) {
            return nullptr;
        }
        const size_t total = static_cast<size_t>(strideBytes) * static_cast<size_t>(h);
        const int fd = ::memfd_create("dms-screenshot-shm", MFD_CLOEXEC);
        if (fd < 0) {
            return nullptr;
        }
        if (::ftruncate(fd, static_cast<off_t>(total)) != 0) {
            ::close(fd);
            return nullptr;
        }
        void* mapped = ::mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mapped == MAP_FAILED) {
            ::close(fd);
            return nullptr;
        }
        auto buf = std::make_unique<ShmWlBuffer>();
        buf->fd = fd;
        buf->data = static_cast<uint8_t*>(mapped);
        buf->sizeBytes = total;
        buf->width = w;
        buf->height = h;
        buf->stride = strideBytes;
        buf->format = wlFmt;
        buf->pool = wl_shm_create_pool(shm, fd, static_cast<int32_t>(total));
        if (buf->pool == nullptr) {
            return nullptr;
        }
        buf->wlBuf = wl_shm_pool_create_buffer(buf->pool, 0, w, h, strideBytes, wlFmt);
        if (buf->wlBuf == nullptr) {
            return nullptr;
        }
        return buf;
    }
};

struct RawOutputNode {
    uint32_t globalName = 0;
    wl_output* wlOut = nullptr;
    zxdg_output_v1* xdgOut = nullptr;
    OutputInfo info;
};

int formatRank(uint32_t fmt) {
    switch (fmt) {
        case WL_SHM_FORMAT_ARGB8888: return 10;
        case WL_SHM_FORMAT_XRGB8888: return 9;
        case WL_SHM_FORMAT_ABGR8888: return 8;
        case WL_SHM_FORMAT_XBGR8888: return 7;
        case WL_SHM_FORMAT_RGB888: return 5;
        case WL_SHM_FORMAT_BGR888: return 4;
        case WL_SHM_FORMAT_ARGB2101010: return 3;
        case WL_SHM_FORMAT_XRGB2101010: return 2;
        case WL_SHM_FORMAT_ABGR2101010:
        case WL_SHM_FORMAT_XBGR2101010: return 1;
        default: return -1;
    }
}

void writeArgbPixel(uint8_t* row, int x, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    uint8_t* p = row + static_cast<size_t>(x) * 4U;
    p[0] = b;
    p[1] = g;
    p[2] = r;
    p[3] = a;
}

void buildArgbOverlayCaches(
    const ImageBuffer& upright, std::vector<uint8_t>& brightArgb, std::vector<uint8_t>& dimmedArgb) {
    const size_t pxCount = static_cast<size_t>(upright.width) * static_cast<size_t>(upright.height);
    brightArgb.resize(pxCount * 4U);
    dimmedArgb.resize(pxCount * 4U);
    for (size_t i = 0; i < pxCount; ++i) {
        const uint8_t* sp = upright.rgba.data() + i * 4U;
        uint8_t* bp = brightArgb.data() + i * 4U;
        uint8_t* dp = dimmedArgb.data() + i * 4U;
        bp[0] = sp[2];
        bp[1] = sp[1];
        bp[2] = sp[0];
        bp[3] = 255;
        dp[0] = static_cast<uint8_t>((sp[2] * 13U) >> 5U);
        dp[1] = static_cast<uint8_t>((sp[1] * 13U) >> 5U);
        dp[2] = static_cast<uint8_t>((sp[0] * 13U) >> 5U);
        dp[3] = 255;
    }
}

void drawDimmedAndSelection(
    ShmWlBuffer& dst,
    const std::vector<uint8_t>& brightArgb,
    const std::vector<uint8_t>& dimmedArgb,
    const Region& outBounds,
    double outScale,
    const Region& selGlobal,
    int minYPhys,
    int maxYPhys) {
    if (brightArgb.empty() || dimmedArgb.empty() || dst.data == nullptr) {
        return;
    }
    const int w = dst.width;
    const int h = dst.height;
    const int y0 = std::clamp(minYPhys, 0, h);
    const int y1 = std::clamp(maxYPhys, 0, h);

    // Selection in local physical pixels of this output.
    bool hasLocalSel = false;
    int sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;
    if (!selGlobal.isEmpty()) {
        sx0 = static_cast<int>(std::llround(static_cast<double>(selGlobal.x - outBounds.x) * outScale));
        sy0 = static_cast<int>(std::llround(static_cast<double>(selGlobal.y - outBounds.y) * outScale));
        sx1 = static_cast<int>(
            std::llround(static_cast<double>(selGlobal.x + selGlobal.width - outBounds.x) * outScale));
        sy1 = static_cast<int>(
            std::llround(static_cast<double>(selGlobal.y + selGlobal.height - outBounds.y) * outScale));
        sx0 = std::clamp(sx0, 0, w);
        sy0 = std::clamp(sy0, 0, h);
        sx1 = std::clamp(sx1, 0, w);
        sy1 = std::clamp(sy1, 0, h);
        hasLocalSel = (sx1 > sx0 && sy1 > sy0);
    }

    const int borderPx = std::max(2, static_cast<int>(std::llround(2.0 * outScale)));
    const int handleHalf = std::max(4, static_cast<int>(std::llround(5.0 * outScale)));
    const size_t srcRowBytes = static_cast<size_t>(w) * 4U;

    for (int py = y0; py < y1; ++py) {
        const size_t rowOff = static_cast<size_t>(py) * srcRowBytes;
        const uint8_t* dimRow = dimmedArgb.data() + rowOff;
        uint8_t* dstRow = dst.data + static_cast<size_t>(py) * static_cast<size_t>(dst.stride);
        const bool inY = hasLocalSel && (py >= sy0 && py < sy1);

        if (!inY) {
            std::memcpy(dstRow, dimRow, srcRowBytes);
        } else {
            const uint8_t* brightRow = brightArgb.data() + rowOff;
            if (sx0 > 0) {
                std::memcpy(dstRow, dimRow, static_cast<size_t>(sx0) * 4U);
            }
            if (sx1 > sx0) {
                std::memcpy(
                    dstRow + static_cast<size_t>(sx0) * 4U,
                    brightRow + static_cast<size_t>(sx0) * 4U,
                    static_cast<size_t>(sx1 - sx0) * 4U);
            }
            if (sx1 < w) {
                std::memcpy(
                    dstRow + static_cast<size_t>(sx1) * 4U,
                    dimRow + static_cast<size_t>(sx1) * 4U,
                    static_cast<size_t>(w - sx1) * 4U);
            }
        }
    }

    if (!hasLocalSel) {
        return;
    }

    // Draw crisp white inner border and 1px dark outer border when inside dirty band.
    auto paintRect = [&](int rx0, int ry0, int rx1, int ry1, uint8_t r, uint8_t g, uint8_t b) {
        const int cx0 = std::clamp(rx0, 0, w);
        const int cx1 = std::clamp(rx1, 0, w);
        const int cy0 = std::clamp(ry0, y0, y1);
        const int cy1 = std::clamp(ry1, y0, y1);
        for (int py = cy0; py < cy1; ++py) {
            uint8_t* dstRow = dst.data + static_cast<size_t>(py) * static_cast<size_t>(dst.stride);
            for (int px = cx0; px < cx1; ++px) {
                writeArgbPixel(dstRow, px, r, g, b, 255);
            }
        }
    };

    // Dark outer outline
    paintRect(sx0 - 1, sy0 - 1, sx1 + 1, sy0, 24, 24, 32);
    paintRect(sx0 - 1, sy1, sx1 + 1, sy1 + 1, 24, 24, 32);
    paintRect(sx0 - 1, sy0, sx0, sy1, 24, 24, 32);
    paintRect(sx1, sy0, sx1 + 1, sy1, 24, 24, 32);

    // Bright white selection frame
    paintRect(sx0, sy0, sx1, sy0 + borderPx, 255, 255, 255);
    paintRect(sx0, sy1 - borderPx, sx1, sy1, 255, 255, 255);
    paintRect(sx0, sy0, sx0 + borderPx, sy1, 255, 255, 255);
    paintRect(sx1 - borderPx, sy0, sx1, sy1, 255, 255, 255);

    // Corner handles
    const std::pair<int, int> corners[4] = {{sx0, sy0}, {sx1, sy0}, {sx0, sy1}, {sx1, sy1}};
    for (const auto& [cx, cy] : corners) {
        paintRect(cx - handleHalf, cy - handleHalf, cx + handleHalf, cy + handleHalf, 255, 255, 255);
        paintRect(cx - handleHalf + 1, cy - handleHalf + 1, cx + handleHalf - 1, cy + handleHalf - 1, 90, 175, 255);
    }
}

struct CapturedOutput {
    OutputInfo info;
    Region bounds;
    double scale = 1.0;
    ImageBuffer image;
    wl_output* wlOut = nullptr;
};

struct OverlaySurface {
    CapturedOutput* cap = nullptr;
    wl_surface* surface = nullptr;
    zwlr_layer_surface_v1* layerSurf = nullptr;
    wp_viewport* viewport = nullptr;
    std::unique_ptr<ShmWlBuffer> buffer;
    std::vector<uint8_t> brightArgb;
    std::vector<uint8_t> dimmedArgb;
    wl_callback* frameCb = nullptr;
    bool configured = false;
    bool needsRedraw = true;
    Region prevSelGlobal;

    ~OverlaySurface() {
        if (frameCb != nullptr) wl_callback_destroy(frameCb);
        if (viewport != nullptr) wp_viewport_destroy(viewport);
        if (layerSurf != nullptr) zwlr_layer_surface_v1_destroy(layerSurf);
        if (surface != nullptr) wl_surface_destroy(surface);
    }
};

}  // namespace

struct WaylandCaptureSession::Impl {
    wl_display* display = nullptr;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    zwlr_screencopy_manager_v1* screencopy = nullptr;
    uint32_t screencopyVersion = 1;
    zxdg_output_manager_v1* xdgOutputMgr = nullptr;
    zwlr_layer_shell_v1* layerShell = nullptr;
    wp_viewporter* viewporter = nullptr;
    wp_cursor_shape_manager_v1* cursorShapeMgr = nullptr;
    wp_cursor_shape_device_v1* cursorShapeDev = nullptr;

    wl_seat* seat = nullptr;
    wl_pointer* pointer = nullptr;
    wl_keyboard* keyboard = nullptr;
    xkb_context* xkbCtx = nullptr;
    xkb_keymap* xkbKeymap = nullptr;
    xkb_state* xkbState = nullptr;

    std::vector<std::unique_ptr<RawOutputNode>> rawOutputs;

    // Interactive selector state
    bool selRunning = false;
    bool selCancelled = false;
    bool selConfirmed = false;
    bool selNoConfirm = false;
    bool selDragging = false;
    std::optional<uint32_t> pendingConfirmKey;
    double cursorGlobalX = 0.0;
    double cursorGlobalY = 0.0;
    double anchorX = 0.0;
    double anchorY = 0.0;
    Region currentSel;
    OverlaySurface* activeOverlay = nullptr;
    std::vector<std::unique_ptr<OverlaySurface>> overlays;

    void cleanupSeatInputs() {
        if (cursorShapeDev != nullptr) {
            wp_cursor_shape_device_v1_destroy(cursorShapeDev);
            cursorShapeDev = nullptr;
        }
        if (pointer != nullptr) {
            wl_pointer_destroy(pointer);
            pointer = nullptr;
        }
        if (keyboard != nullptr) {
            wl_keyboard_destroy(keyboard);
            keyboard = nullptr;
        }
        if (xkbState != nullptr) {
            xkb_state_unref(xkbState);
            xkbState = nullptr;
        }
        if (xkbKeymap != nullptr) {
            xkb_keymap_unref(xkbKeymap);
            xkbKeymap = nullptr;
        }
        if (xkbCtx != nullptr) {
            xkb_context_unref(xkbCtx);
            xkbCtx = nullptr;
        }
    }

    ~Impl() {
        overlays.clear();
        cleanupSeatInputs();
        for (auto& o : rawOutputs) {
            if (o->xdgOut != nullptr) zxdg_output_v1_destroy(o->xdgOut);
            if (o->wlOut != nullptr) wl_output_destroy(o->wlOut);
        }
        rawOutputs.clear();
        if (cursorShapeMgr != nullptr) wp_cursor_shape_manager_v1_destroy(cursorShapeMgr);
        if (viewporter != nullptr) wp_viewporter_destroy(viewporter);
        if (layerShell != nullptr) zwlr_layer_shell_v1_destroy(layerShell);
        if (xdgOutputMgr != nullptr) zxdg_output_manager_v1_destroy(xdgOutputMgr);
        if (screencopy != nullptr) zwlr_screencopy_manager_v1_destroy(screencopy);
        if (shm != nullptr) wl_shm_destroy(shm);
        if (compositor != nullptr) wl_compositor_destroy(compositor);
        if (seat != nullptr) wl_seat_destroy(seat);
        if (registry != nullptr) wl_registry_destroy(registry);
        if (display != nullptr) wl_display_disconnect(display);
    }
};

namespace {

const wl_output_listener kOutputListener = {
    .geometry = [](void* data, wl_output*, int32_t x, int32_t y, int32_t, int32_t, int32_t, const char*,
                   const char*, int32_t transform) {
        auto* node = static_cast<RawOutputNode*>(data);
        node->info.rawX = x;
        node->info.rawY = y;
        node->info.transform = transform;
    },
    .mode = [](void* data, wl_output*, uint32_t flags, int32_t width, int32_t height, int32_t) {
        if ((flags & WL_OUTPUT_MODE_CURRENT) != 0) {
            auto* node = static_cast<RawOutputNode*>(data);
            node->info.modeWidth = width;
            node->info.modeHeight = height;
        }
    },
    .done = [](void*, wl_output*) {},
    .scale = [](void* data, wl_output*, int32_t factor) {
        static_cast<RawOutputNode*>(data)->info.scale = factor;
    },
    .name = [](void* data, wl_output*, const char* name) {
        if (name != nullptr) static_cast<RawOutputNode*>(data)->info.name = name;
    },
    .description = [](void*, wl_output*, const char*) {},
};

const zxdg_output_v1_listener kXdgOutputListener = {
    .logical_position = [](void* data, zxdg_output_v1*, int32_t x, int32_t y) {
        auto* node = static_cast<RawOutputNode*>(data);
        node->info.hasLogicalPos = true;
        node->info.logicalX = x;
        node->info.logicalY = y;
    },
    .logical_size = [](void* data, zxdg_output_v1*, int32_t w, int32_t h) {
        auto* node = static_cast<RawOutputNode*>(data);
        node->info.hasLogicalSize = true;
        node->info.logicalWidth = w;
        node->info.logicalHeight = h;
    },
    .done = [](void*, zxdg_output_v1*) {},
    .name = [](void* data, zxdg_output_v1*, const char* name) {
        auto* node = static_cast<RawOutputNode*>(data);
        if (node->info.name.empty() && name != nullptr) {
            node->info.name = name;
        }
    },
    .description = [](void*, zxdg_output_v1*, const char*) {},
};

void updateSelectionRect(WaylandCaptureSession::Impl* impl) {
    const int32_t x0 = static_cast<int32_t>(std::floor(std::min(impl->anchorX, impl->cursorGlobalX)));
    const int32_t y0 = static_cast<int32_t>(std::floor(std::min(impl->anchorY, impl->cursorGlobalY)));
    const int32_t x1 = static_cast<int32_t>(std::ceil(std::max(impl->anchorX, impl->cursorGlobalX)));
    const int32_t y1 = static_cast<int32_t>(std::ceil(std::max(impl->anchorY, impl->cursorGlobalY)));
    impl->currentSel.x = x0;
    impl->currentSel.y = y0;
    impl->currentSel.width = std::max(0, x1 - x0);
    impl->currentSel.height = std::max(0, y1 - y0);
    for (const auto& ov : impl->overlays) {
        ov->needsRedraw = true;
    }
}

void redrawOverlayIfReady(WaylandCaptureSession::Impl*, OverlaySurface* ov, const Region& selGlobal) {
    if (ov == nullptr || !ov->configured || !ov->needsRedraw || ov->frameCb != nullptr || ov->buffer == nullptr) {
        return;
    }

    // Compute dirty vertical band in local physical coordinates for minimal redraw cost.
    int dirtyMinY = 0;
    int dirtyMaxY = ov->buffer->height;
    if (ov->prevSelGlobal.width >= 0) {
        auto bandY = [&](const Region& r, int& yLo, int& yHi) {
            if (r.isEmpty()) return;
            const int ly0 = static_cast<int>(std::floor(static_cast<double>(r.y - ov->cap->bounds.y) * ov->cap->scale)) - 16;
            const int ly1 =
                static_cast<int>(std::ceil(static_cast<double>(r.y + r.height - ov->cap->bounds.y) * ov->cap->scale)) + 16;
            yLo = std::min(yLo, ly0);
            yHi = std::max(yHi, ly1);
        };
        int lo = ov->buffer->height;
        int hi = 0;
        bandY(ov->prevSelGlobal, lo, hi);
        bandY(selGlobal, lo, hi);
        if (hi > lo) {
            dirtyMinY = std::clamp(lo, 0, ov->buffer->height);
            dirtyMaxY = std::clamp(hi, 0, ov->buffer->height);
        } else {
            ov->prevSelGlobal = selGlobal;
            ov->needsRedraw = false;
            return;
        }
    }

    drawDimmedAndSelection(
        *ov->buffer,
        ov->brightArgb,
        ov->dimmedArgb,
        ov->cap->bounds,
        ov->cap->scale,
        selGlobal,
        dirtyMinY,
        dirtyMaxY);
    ov->prevSelGlobal = selGlobal;
    ov->needsRedraw = false;

    static const wl_callback_listener kFrameListener = {
        .done = [](void* data, wl_callback* cb, uint32_t) {
            auto* surf = static_cast<OverlaySurface*>(data);
            wl_callback_destroy(cb);
            if (surf->frameCb == cb) {
                surf->frameCb = nullptr;
            }
        },
    };

    ov->frameCb = wl_surface_frame(ov->surface);
    wl_callback_add_listener(ov->frameCb, &kFrameListener, ov);

    wl_surface_attach(ov->surface, ov->buffer->wlBuf, 0, 0);
    wl_surface_damage_buffer(ov->surface, 0, dirtyMinY, ov->buffer->width, std::max(1, dirtyMaxY - dirtyMinY));
    wl_surface_commit(ov->surface);
}

const wl_pointer_listener kPointerListener = {
    .enter = [](void* data, wl_pointer* ptr, uint32_t serial, wl_surface* surface, wl_fixed_t sx, wl_fixed_t sy) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        for (const auto& ov : impl->overlays) {
            if (ov->surface == surface) {
                impl->activeOverlay = ov.get();
                impl->cursorGlobalX = static_cast<double>(ov->cap->bounds.x) + wl_fixed_to_double(sx);
                impl->cursorGlobalY = static_cast<double>(ov->cap->bounds.y) + wl_fixed_to_double(sy);
                if (impl->selDragging) {
                    updateSelectionRect(impl);
                }
                break;
            }
        }
        if (impl->cursorShapeMgr != nullptr) {
            if (impl->cursorShapeDev == nullptr) {
                impl->cursorShapeDev = wp_cursor_shape_manager_v1_get_pointer(impl->cursorShapeMgr, ptr);
            }
            if (impl->cursorShapeDev != nullptr) {
                wp_cursor_shape_device_v1_set_shape(
                    impl->cursorShapeDev, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR);
            }
        }
    },
    .leave = [](void*, wl_pointer*, uint32_t, wl_surface*) {},
    .motion = [](void* data, wl_pointer*, uint32_t, wl_fixed_t sx, wl_fixed_t sy) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        if (impl->activeOverlay == nullptr) return;
        impl->cursorGlobalX = static_cast<double>(impl->activeOverlay->cap->bounds.x) + wl_fixed_to_double(sx);
        impl->cursorGlobalY = static_cast<double>(impl->activeOverlay->cap->bounds.y) + wl_fixed_to_double(sy);
        if (impl->selDragging) {
            updateSelectionRect(impl);
        }
    },
    .button = [](void* data, wl_pointer*, uint32_t, uint32_t, uint32_t button, uint32_t state) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED) {
            impl->selCancelled = true;
            impl->selRunning = false;
            return;
        }
        if (button == BTN_LEFT) {
            if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
                impl->selDragging = true;
                impl->anchorX = impl->cursorGlobalX;
                impl->anchorY = impl->cursorGlobalY;
                updateSelectionRect(impl);
            } else if (state == WL_POINTER_BUTTON_STATE_RELEASED && impl->selDragging) {
                impl->selDragging = false;
                updateSelectionRect(impl);
                if (impl->selNoConfirm && impl->currentSel.width >= 4 && impl->currentSel.height >= 4) {
                    impl->selConfirmed = true;
                    impl->selRunning = false;
                }
            }
        }
    },
    .axis = [](void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {},
    .frame = [](void*, wl_pointer*) {},
    .axis_source = [](void*, wl_pointer*, uint32_t) {},
    .axis_stop = [](void*, wl_pointer*, uint32_t, uint32_t) {},
    .axis_discrete = [](void*, wl_pointer*, uint32_t, int32_t) {},
    .axis_value120 = [](void*, wl_pointer*, uint32_t, int32_t) {},
    .axis_relative_direction = [](void*, wl_pointer*, uint32_t, uint32_t) {},
#ifdef WL_POINTER_WARP_SINCE_VERSION
    .warp = [](void*, wl_pointer*, wl_fixed_t, wl_fixed_t) {},
#endif
};

const wl_keyboard_listener kKeyboardListener = {
    .keymap = [](void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 0) {
            void* mapped = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
            if (mapped != MAP_FAILED) {
                if (impl->xkbCtx == nullptr) impl->xkbCtx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
                if (impl->xkbState != nullptr) {
                    xkb_state_unref(impl->xkbState);
                    impl->xkbState = nullptr;
                }
                if (impl->xkbKeymap != nullptr) {
                    xkb_keymap_unref(impl->xkbKeymap);
                    impl->xkbKeymap = nullptr;
                }
                if (impl->xkbCtx != nullptr) {
                    impl->xkbKeymap = xkb_keymap_new_from_string(
                        impl->xkbCtx, static_cast<const char*>(mapped), XKB_KEYMAP_FORMAT_TEXT_V1,
                        XKB_KEYMAP_COMPILE_NO_FLAGS);
                    if (impl->xkbKeymap != nullptr) {
                        impl->xkbState = xkb_state_new(impl->xkbKeymap);
                    }
                }
                ::munmap(mapped, size);
            }
        }
        ::close(fd);
    },
    .enter = [](void* data, wl_keyboard*, uint32_t, wl_surface* surface, wl_array*) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        if (impl->activeOverlay == nullptr) {
            for (const auto& ov : impl->overlays) {
                if (ov->surface == surface) {
                    impl->activeOverlay = ov.get();
                    break;
                }
            }
        }
    },
    .leave = [](void* data, wl_keyboard*, uint32_t, wl_surface*) {
        static_cast<WaylandCaptureSession::Impl*>(data)->pendingConfirmKey.reset();
    },
    .key = [](void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
            if (impl->pendingConfirmKey != key) return;
            impl->pendingConfirmKey.reset();
            if (impl->currentSel.isEmpty() && impl->activeOverlay != nullptr) {
                impl->currentSel = impl->activeOverlay->cap->bounds;
            }
            if (!impl->currentSel.isEmpty()) {
                impl->selConfirmed = true;
                impl->selRunning = false;
            }
            return;
        }
        if (state != WL_KEYBOARD_KEY_STATE_PRESSED) return;

        xkb_keysym_t sym = XKB_KEY_NoSymbol;
        if (impl->xkbState != nullptr) {
            sym = xkb_state_key_get_one_sym(impl->xkbState, key + 8);
        }
        const bool isEsc = (sym == XKB_KEY_Escape || key == KEY_ESC);
        const bool isConfirm =
            (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space ||
             key == KEY_ENTER || key == KEY_KPENTER || key == KEY_SPACE);

        if (isEsc) {
            impl->pendingConfirmKey.reset();
            impl->selCancelled = true;
            impl->selRunning = false;
            return;
        }
        if (isConfirm && !impl->pendingConfirmKey &&
            (!impl->currentSel.isEmpty() || impl->activeOverlay != nullptr)) {
            impl->pendingConfirmKey = key;
        }
    },
    .modifiers = [](void* data, wl_keyboard*, uint32_t, uint32_t modsDep, uint32_t modsLat, uint32_t modsLocked,
                    uint32_t group) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        if (impl->xkbState != nullptr) {
            xkb_state_update_mask(impl->xkbState, modsDep, modsLat, modsLocked, 0, 0, group);
        }
    },
    .repeat_info = [](void*, wl_keyboard*, int32_t, int32_t) {},
};

const wl_seat_listener kSeatListener = {
    .capabilities = [](void* data, wl_seat* seat, uint32_t caps) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        if ((caps & WL_SEAT_CAPABILITY_POINTER) != 0 && impl->pointer == nullptr) {
            impl->pointer = wl_seat_get_pointer(seat);
            wl_pointer_add_listener(impl->pointer, &kPointerListener, impl);
        }
        if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && impl->keyboard == nullptr) {
            impl->keyboard = wl_seat_get_keyboard(seat);
            wl_keyboard_add_listener(impl->keyboard, &kKeyboardListener, impl);
        }
    },
    .name = [](void*, wl_seat*, const char*) {},
};

const wl_registry_listener kRegistryListener = {
    .global = [](void* data, wl_registry* reg, uint32_t name, const char* iface, uint32_t version) {
        auto* impl = static_cast<WaylandCaptureSession::Impl*>(data);
        const std::string_view iv(iface);
        if (iv == wl_compositor_interface.name) {
            impl->compositor = static_cast<wl_compositor*>(
                wl_registry_bind(reg, name, &wl_compositor_interface, std::min(version, 4u)));
        } else if (iv == wl_shm_interface.name) {
            impl->shm = static_cast<wl_shm*>(wl_registry_bind(reg, name, &wl_shm_interface, 1));
        } else if (iv == zwlr_screencopy_manager_v1_interface.name) {
            impl->screencopyVersion = std::min(version, 3u);
            impl->screencopy = static_cast<zwlr_screencopy_manager_v1*>(
                wl_registry_bind(reg, name, &zwlr_screencopy_manager_v1_interface, impl->screencopyVersion));
        } else if (iv == zxdg_output_manager_v1_interface.name) {
            impl->xdgOutputMgr = static_cast<zxdg_output_manager_v1*>(
                wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, std::min(version, 3u)));
        } else if (iv == zwlr_layer_shell_v1_interface.name) {
            impl->layerShell = static_cast<zwlr_layer_shell_v1*>(
                wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, std::min(version, 4u)));
        } else if (iv == wp_viewporter_interface.name) {
            impl->viewporter = static_cast<wp_viewporter*>(
                wl_registry_bind(reg, name, &wp_viewporter_interface, 1));
        } else if (iv == wp_cursor_shape_manager_v1_interface.name) {
            impl->cursorShapeMgr = static_cast<wp_cursor_shape_manager_v1*>(
                wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1));
        } else if (iv == wl_seat_interface.name && impl->seat == nullptr) {
            impl->seat = static_cast<wl_seat*>(
                wl_registry_bind(reg, name, &wl_seat_interface, std::min(version, 8u)));
            wl_seat_add_listener(impl->seat, &kSeatListener, impl);
        } else if (iv == wl_output_interface.name) {
            auto node = std::make_unique<RawOutputNode>();
            node->globalName = name;
            node->wlOut = static_cast<wl_output*>(
                wl_registry_bind(reg, name, &wl_output_interface, std::min(version, 4u)));
            wl_output_add_listener(node->wlOut, &kOutputListener, node.get());
            impl->rawOutputs.push_back(std::move(node));
        }
    },
    .global_remove = [](void*, wl_registry*, uint32_t) {},
};

const zwlr_layer_surface_v1_listener kLayerSurfListener = {
    .configure = [](void* data, zwlr_layer_surface_v1* surf, uint32_t serial, uint32_t, uint32_t) {
        auto* ov = static_cast<OverlaySurface*>(data);
        zwlr_layer_surface_v1_ack_configure(surf, serial);
        ov->configured = true;
        ov->needsRedraw = true;
    },
    .closed = [](void*, zwlr_layer_surface_v1*) {},
};

bool captureFrameInternal(
    wl_display* display,
    wl_shm* shm,
    uint32_t scVersion,
    zwlr_screencopy_frame_v1* frame,
    const RawOutputNode& node,
    CapturedFrame& outFrame,
    std::string& errOut) {
    struct FrameState {
        wl_shm* shm = nullptr;
        uint32_t scVersion = 1;
        zwlr_screencopy_frame_v1* frame = nullptr;
        uint32_t bestFmt = 0;
        int bestRank = -1;
        int bestW = 0;
        int bestH = 0;
        int bestStride = 0;
        bool yInverted = false;
        bool copyIssued = false;
        bool done = false;
        bool failed = false;
        std::unique_ptr<ShmWlBuffer> buf;

        void issueCopy() {
            if (copyIssued || bestRank < 0) {
                failed = true;
                done = true;
                return;
            }
            copyIssued = true;
            buf = ShmWlBuffer::create(shm, bestW, bestH, bestStride, bestFmt);
            if (buf == nullptr) {
                failed = true;
                done = true;
                return;
            }
            zwlr_screencopy_frame_v1_copy(frame, buf->wlBuf);
        }
    } st{};
    st.shm = shm;
    st.scVersion = scVersion;
    st.frame = frame;

    static const zwlr_screencopy_frame_v1_listener kFrameListener = {
        .buffer = [](void* data, zwlr_screencopy_frame_v1*, uint32_t format, uint32_t width, uint32_t height,
                     uint32_t stride) {
            auto* s = static_cast<FrameState*>(data);
            const int rank = formatRank(format);
            if (rank > s->bestRank) {
                s->bestRank = rank;
                s->bestFmt = format;
                s->bestW = static_cast<int>(width);
                s->bestH = static_cast<int>(height);
                s->bestStride = static_cast<int>(stride);
            }
            if (s->scVersion < 3 && !s->copyIssued) {
                s->issueCopy();
            }
        },
        .flags = [](void* data, zwlr_screencopy_frame_v1*, uint32_t flags) {
            static_cast<FrameState*>(data)->yInverted =
                (flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
        },
        .ready = [](void* data, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t) {
            auto* s = static_cast<FrameState*>(data);
            s->done = true;
            s->failed = false;
        },
        .failed = [](void* data, zwlr_screencopy_frame_v1*) {
            auto* s = static_cast<FrameState*>(data);
            s->done = true;
            s->failed = true;
        },
        .damage = [](void*, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t, uint32_t) {},
        .linux_dmabuf = [](void*, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t) {},
        .buffer_done = [](void* data, zwlr_screencopy_frame_v1*) {
            auto* s = static_cast<FrameState*>(data);
            if (!s->copyIssued) {
                s->issueCopy();
            }
        },
    };

    zwlr_screencopy_frame_v1_add_listener(frame, &kFrameListener, &st);
    while (!st.done) {
        if (wl_display_dispatch(display) < 0) {
            zwlr_screencopy_frame_v1_destroy(frame);
            errOut = "wayland display dispatch error during screencopy";
            return false;
        }
    }
    zwlr_screencopy_frame_v1_destroy(frame);

    if (st.failed || st.buf == nullptr) {
        errOut = "screencopy frame failed";
        return false;
    }

    ImageBuffer rawImg = normalizeShmPixels(
        st.buf->data, st.buf->width, st.buf->height, st.buf->stride, st.buf->format, st.yInverted);
    const bool swapped =
        (node.info.transform == WL_OUTPUT_TRANSFORM_90 || node.info.transform == WL_OUTPUT_TRANSFORM_270 ||
         node.info.transform == WL_OUTPUT_TRANSFORM_FLIPPED_90 ||
         node.info.transform == WL_OUTPUT_TRANSFORM_FLIPPED_270);
    const bool alreadyLogical =
        node.info.transform == WL_OUTPUT_TRANSFORM_NORMAL ||
        (swapped && node.info.modeWidth != node.info.modeHeight && rawImg.width == node.info.modeHeight &&
         rawImg.height == node.info.modeWidth);

    outFrame.image = alreadyLogical ? std::move(rawImg) : applyInverseTransform(rawImg, node.info.transform);
    outFrame.region = node.info.logicalBounds();
    outFrame.scale = node.info.effectiveScale();
    return outFrame.image.valid();
}

const RawOutputNode* findNodeByName(const WaylandCaptureSession::Impl* impl, const std::string& name) {
    if (impl->rawOutputs.empty()) {
        return nullptr;
    }
    if (!name.empty()) {
        for (const auto& n : impl->rawOutputs) {
            if (n->info.name == name) {
                return n.get();
            }
        }
    }
    return impl->rawOutputs.front().get();
}

std::optional<CapturedFrame> compositeOutputsRegion(
    const std::vector<CapturedOutput>& captured, const Region& reg) {
    if (captured.empty() || reg.isEmpty()) {
        return std::nullopt;
    }

    // If selection is completely within a single output, crop losslessly at that output's native pixels.
    for (const auto& cap : captured) {
        const Region& ob = cap.bounds;
        if (reg.x >= ob.x && reg.y >= ob.y &&
            (reg.x + reg.width) <= (ob.x + ob.width) &&
            (reg.y + reg.height) <= (ob.y + ob.height)) {
            const int lx = static_cast<int>(std::llround(static_cast<double>(reg.x - ob.x) * cap.scale));
            const int ly = static_cast<int>(std::llround(static_cast<double>(reg.y - ob.y) * cap.scale));
            const int lw = std::max(1, static_cast<int>(std::llround(static_cast<double>(reg.width) * cap.scale)));
            const int lh = std::max(1, static_cast<int>(std::llround(static_cast<double>(reg.height) * cap.scale)));
            CapturedFrame res;
            res.image = cropImage(cap.image, lx, ly, lw, lh);
            res.region = reg;
            res.region.output = ob.output;
            res.scale = cap.scale;
            if (!res.image.valid()) {
                return std::nullopt;
            }
            return res;
        }
    }

    double maxScale = 1.0;
    for (const auto& cap : captured) {
        maxScale = std::max(maxScale, cap.scale);
    }
    const int canvasW = std::max(1, static_cast<int>(std::llround(static_cast<double>(reg.width) * maxScale)));
    const int canvasH = std::max(1, static_cast<int>(std::llround(static_cast<double>(reg.height) * maxScale)));
    ImageBuffer canvas;
    canvas.width = canvasW;
    canvas.height = canvasH;
    canvas.rgba.assign(static_cast<size_t>(canvasW) * static_cast<size_t>(canvasH) * 4U, 0);

    for (const auto& cap : captured) {
        const int dstX = static_cast<int>(std::llround(static_cast<double>(cap.bounds.x - reg.x) * maxScale));
        const int dstY = static_cast<int>(std::llround(static_cast<double>(cap.bounds.y - reg.y) * maxScale));
        const int dstW = static_cast<int>(std::llround(static_cast<double>(cap.bounds.width) * maxScale));
        const int dstH = static_cast<int>(std::llround(static_cast<double>(cap.bounds.height) * maxScale));
        blitScaledImage(canvas, cap.image, dstX, dstY, dstW, dstH);
    }

    return CapturedFrame{.image = std::move(canvas), .region = reg, .scale = maxScale};
}

}  // namespace

WaylandCaptureSession::WaylandCaptureSession() : impl_(new Impl()) {}

WaylandCaptureSession::~WaylandCaptureSession() {
    disconnect();
    delete impl_;
    impl_ = nullptr;
}

bool WaylandCaptureSession::connect(std::string& errOut) {
    disconnect();
    impl_->display = wl_display_connect(nullptr);
    if (impl_->display == nullptr) {
        errOut = "failed to connect to Wayland display";
        return false;
    }
    impl_->registry = wl_display_get_registry(impl_->display);
    wl_registry_add_listener(impl_->registry, &kRegistryListener, impl_);
    if (wl_display_roundtrip(impl_->display) < 0) {
        errOut = "wayland initial roundtrip failed";
        return false;
    }

    if (impl_->xdgOutputMgr != nullptr) {
        for (const auto& node : impl_->rawOutputs) {
            node->xdgOut = zxdg_output_manager_v1_get_xdg_output(impl_->xdgOutputMgr, node->wlOut);
            zxdg_output_v1_add_listener(node->xdgOut, &kXdgOutputListener, node.get());
        }
    }
    if (wl_display_roundtrip(impl_->display) < 0) {
        errOut = "wayland output info roundtrip failed";
        return false;
    }

    if (impl_->shm == nullptr || impl_->screencopy == nullptr) {
        errOut = "compositor does not expose wl_shm / zwlr_screencopy_manager_v1";
        return false;
    }

    outputs_.clear();
    outputs_.reserve(impl_->rawOutputs.size());
    for (const auto& n : impl_->rawOutputs) {
        outputs_.push_back(n->info);
    }
    return !outputs_.empty() || (errOut = "no Wayland outputs found", false);
}

void WaylandCaptureSession::disconnect() {
    if (impl_ == nullptr) return;
    auto* fresh = new Impl();
    delete impl_;
    impl_ = fresh;
    outputs_.clear();
}

std::optional<CapturedFrame> WaylandCaptureSession::captureFullOutput(
    const std::string& preferredName, bool includeCursor, std::string& errOut) {
    const RawOutputNode* node = findNodeByName(impl_, preferredName);
    if (node == nullptr) {
        errOut = "no matching output found";
        return std::nullopt;
    }
    zwlr_screencopy_frame_v1* frame =
        zwlr_screencopy_manager_v1_capture_output(impl_->screencopy, includeCursor ? 1 : 0, node->wlOut);
    if (frame == nullptr) {
        errOut = "zwlr_screencopy_manager_v1_capture_output returned null";
        return std::nullopt;
    }
    CapturedFrame res;
    if (!captureFrameInternal(impl_->display, impl_->shm, impl_->screencopyVersion, frame, *node, res, errOut)) {
        return std::nullopt;
    }
    return res;
}

std::optional<CapturedFrame> WaylandCaptureSession::captureNamedOutput(
    const std::string& name, bool includeCursor, std::string& errOut) {
    for (const auto& n : impl_->rawOutputs) {
        if (n->info.name == name) {
            return captureFullOutput(name, includeCursor, errOut);
        }
    }
    errOut = "output not found: " + name;
    return std::nullopt;
}

std::optional<CapturedFrame> WaylandCaptureSession::captureAllOutputs(bool includeCursor, std::string& errOut) {
    if (impl_->rawOutputs.size() == 1) {
        return captureFullOutput(impl_->rawOutputs.front()->info.name, includeCursor, errOut);
    }

    std::vector<CapturedOutput> caps;
    caps.reserve(impl_->rawOutputs.size());
    int32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
    bool first = true;

    for (const auto& n : impl_->rawOutputs) {
        zwlr_screencopy_frame_v1* frame =
            zwlr_screencopy_manager_v1_capture_output(impl_->screencopy, includeCursor ? 1 : 0, n->wlOut);
        if (frame == nullptr) continue;
        CapturedFrame cf;
        std::string subErr;
        if (!captureFrameInternal(impl_->display, impl_->shm, impl_->screencopyVersion, frame, *n, cf, subErr)) {
            continue;
        }
        if (first) {
            minX = cf.region.x;
            minY = cf.region.y;
            maxX = cf.region.x + cf.region.width;
            maxY = cf.region.y + cf.region.height;
            first = false;
        } else {
            minX = std::min(minX, cf.region.x);
            minY = std::min(minY, cf.region.y);
            maxX = std::max(maxX, cf.region.x + cf.region.width);
            maxY = std::max(maxY, cf.region.y + cf.region.height);
        }
        caps.push_back(CapturedOutput{n->info, cf.region, cf.scale, std::move(cf.image), n->wlOut});
    }

    if (caps.empty()) {
        errOut = "failed to capture any output";
        return std::nullopt;
    }
    return compositeOutputsRegion(caps, Region{minX, minY, maxX - minX, maxY - minY, {}});
}

std::optional<CapturedFrame> WaylandCaptureSession::captureLogicalRegion(
    const Region& region, bool includeCursor, std::string& errOut) {
    if (region.isEmpty()) {
        errOut = "empty capture region";
        return std::nullopt;
    }

    std::vector<CapturedOutput> caps;
    for (const auto& n : impl_->rawOutputs) {
        const Region ob = n->info.logicalBounds();
        const bool overlaps =
            !(region.x + region.width <= ob.x || ob.x + ob.width <= region.x ||
              region.y + region.height <= ob.y || ob.y + ob.height <= region.y);
        if (!overlaps) continue;
        zwlr_screencopy_frame_v1* frame =
            zwlr_screencopy_manager_v1_capture_output(impl_->screencopy, includeCursor ? 1 : 0, n->wlOut);
        if (frame == nullptr) continue;
        CapturedFrame cf;
        if (captureFrameInternal(impl_->display, impl_->shm, impl_->screencopyVersion, frame, *n, cf, errOut)) {
            caps.push_back(CapturedOutput{n->info, cf.region, cf.scale, std::move(cf.image), n->wlOut});
        }
    }
    auto out = compositeOutputsRegion(caps, region);
    if (!out.has_value()) {
        errOut = "requested region lies outside available outputs";
    }
    return out;
}

InteractiveOutcome WaylandCaptureSession::selectAndCaptureRegion(
    const ScreenshotOptions& opts, const std::optional<Region>& initialSelection, std::string& errOut) {
    InteractiveOutcome outcome;
    if (impl_->compositor == nullptr || impl_->layerShell == nullptr) {
        errOut = "compositor does not expose wl_compositor / zwlr_layer_shell_v1";
        return outcome;
    }

    std::vector<CapturedOutput> caps;
    caps.reserve(impl_->rawOutputs.size());
    for (const auto& n : impl_->rawOutputs) {
        zwlr_screencopy_frame_v1* frame =
            zwlr_screencopy_manager_v1_capture_output(impl_->screencopy, opts.cursor ? 1 : 0, n->wlOut);
        if (frame == nullptr) continue;
        CapturedFrame cf;
        std::string subErr;
        if (captureFrameInternal(impl_->display, impl_->shm, impl_->screencopyVersion, frame, *n, cf, subErr)) {
            caps.push_back(CapturedOutput{n->info, cf.region, cf.scale, std::move(cf.image), n->wlOut});
        }
    }
    if (caps.empty()) {
        errOut = "failed to capture screens for region selection";
        return outcome;
    }

    impl_->selRunning = true;
    impl_->selCancelled = false;
    impl_->selConfirmed = false;
    impl_->pendingConfirmKey.reset();
    impl_->selNoConfirm = opts.noConfirm;
    impl_->selDragging = false;
    impl_->currentSel = (initialSelection.has_value() && !initialSelection->isEmpty()) ? *initialSelection : Region{};
    impl_->activeOverlay = nullptr;
    impl_->overlays.clear();

    for (auto& cap : caps) {
        auto ov = std::make_unique<OverlaySurface>();
        ov->cap = &cap;
        ov->prevSelGlobal = Region{-1, -1, -1, -1, {}};
        ov->surface = wl_compositor_create_surface(impl_->compositor);
        ov->buffer = ShmWlBuffer::create(
            impl_->shm, cap.image.width, cap.image.height, cap.image.width * 4, WL_SHM_FORMAT_ARGB8888);
        if (ov->buffer == nullptr) {
            errOut = "failed to create SHM overlay buffer";
            impl_->overlays.clear();
            return outcome;
        }
        buildArgbOverlayCaches(cap.image, ov->brightArgb, ov->dimmedArgb);
        ov->layerSurf = zwlr_layer_shell_v1_get_layer_surface(
            impl_->layerShell, ov->surface, cap.wlOut, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "dms-screenshot");
        zwlr_layer_surface_v1_set_anchor(
            ov->layerSurf,
            ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_exclusive_zone(ov->layerSurf, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(
            ov->layerSurf, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
        zwlr_layer_surface_v1_add_listener(ov->layerSurf, &kLayerSurfListener, ov.get());

        if (impl_->viewporter != nullptr) {
            ov->viewport = wp_viewporter_get_viewport(impl_->viewporter, ov->surface);
            wp_viewport_set_destination(ov->viewport, cap.bounds.width, cap.bounds.height);
        } else if (cap.info.scale > 1) {
            wl_surface_set_buffer_scale(ov->surface, cap.info.scale);
        }

        wl_surface_commit(ov->surface);
        impl_->overlays.push_back(std::move(ov));
    }

    wl_display_roundtrip(impl_->display);

    while (impl_->selRunning) {
        for (const auto& ov : impl_->overlays) {
            redrawOverlayIfReady(impl_, ov.get(), impl_->currentSel);
        }
        if (wl_display_dispatch(impl_->display) < 0) {
            errOut = "wayland display dispatch failed during region selection";
            impl_->selCancelled = true;
            break;
        }
    }

    // Tear down overlay surfaces immediately before encoding/saving.
    impl_->activeOverlay = nullptr;
    impl_->overlays.clear();
    wl_display_roundtrip(impl_->display);

    if (impl_->selCancelled || !impl_->selConfirmed || impl_->currentSel.isEmpty()) {
        outcome.cancelled = true;
        return outcome;
    }

    if (opts.geometryOnly) {
        outcome.hasCapture = true;
        outcome.capture.region = impl_->currentSel;
        outcome.capture.scale = caps.front().scale;
        return outcome;
    }

    auto cropped = compositeOutputsRegion(caps, impl_->currentSel);
    if (!cropped.has_value()) {
        errOut = "selected region is empty or outside output bounds";
        return outcome;
    }
    outcome.hasCapture = true;
    outcome.capture = std::move(*cropped);
    return outcome;
}

}  // namespace dms::screenshot
