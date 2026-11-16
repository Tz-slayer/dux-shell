#include "wayland/wl_shared_context.hpp"

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace dms::wayland {

WlSharedContext::WlSharedContext(QObject* parent) : QObject(parent) {}

WlSharedContext::~WlSharedContext() {
    disconnectDisplay();
}

bool WlSharedContext::connectDisplay(const char* displayName) {
    disconnectDisplay();
    display_ = wl_display_connect(displayName);
    if (display_ == nullptr) {
        return false;
    }

    registry_ = wl_display_get_registry(display_);
    if (registry_ == nullptr) {
        disconnectDisplay();
        return false;
    }

    static const wl_registry_listener kRegistryListener = {
        .global = &WlSharedContext::onRegistryGlobal,
        .global_remove = &WlSharedContext::onRegistryGlobalRemove,
    };
    wl_registry_add_listener(registry_, &kRegistryListener, this);
    wl_display_roundtrip(display_);

    const int fd = wl_display_get_fd(display_);
    if (fd >= 0) {
        readNotifier_ = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read, this);
        connect(readNotifier_.get(), &QSocketNotifier::activated, this, &WlSharedContext::onDisplayReadable);
    }
    wl_display_flush(display_);
    return true;
}

void WlSharedContext::disconnectDisplay() {
    readNotifier_.reset();
    knownGlobals_.clear();
    if (registry_ != nullptr) {
        wl_registry_destroy(registry_);
        registry_ = nullptr;
    }
    if (display_ != nullptr) {
        wl_display_disconnect(display_);
        display_ = nullptr;
    }
}

void WlSharedContext::addGlobalListener(GlobalAddedFn onAdd, GlobalRemovedFn onRemove) {
    if (registry_ != nullptr && onAdd) {
        for (const auto& g : knownGlobals_) {
            onAdd(registry_, g.name, g.interface.c_str(), g.version);
        }
    }
    listeners_.push_back(ListenerEntry{std::move(onAdd), std::move(onRemove)});
}

void WlSharedContext::roundtrip() {
    if (display_ != nullptr) {
        wl_display_roundtrip(display_);
    }
}

void WlSharedContext::flush() {
    if (display_ != nullptr) {
        wl_display_flush(display_);
    }
}

void WlSharedContext::onRegistryGlobal(
    void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    auto* self = static_cast<WlSharedContext*>(data);
    self->knownGlobals_.push_back(KnownGlobal{name, interface ? interface : "", version});
    for (const auto& l : self->listeners_) {
        if (l.onAdd) {
            l.onAdd(registry, name, interface, version);
        }
    }
}

void WlSharedContext::onRegistryGlobalRemove(void* data, wl_registry*, uint32_t name) {
    auto* self = static_cast<WlSharedContext*>(data);
    self->knownGlobals_.erase(
        std::remove_if(self->knownGlobals_.begin(), self->knownGlobals_.end(),
                       [name](const KnownGlobal& g) { return g.name == name; }),
        self->knownGlobals_.end());
    for (const auto& l : self->listeners_) {
        if (l.onRemove) {
            l.onRemove(name);
        }
    }
}

void WlSharedContext::onDisplayReadable() {
    if (display_ == nullptr) {
        return;
    }

    while (wl_display_prepare_read(display_) != 0) {
        if (wl_display_dispatch_pending(display_) < 0) {
            emit fatalError(QString::fromUtf8(std::strerror(errno)));
            return;
        }
    }

    if (wl_display_read_events(display_) < 0) {
        emit fatalError(QString::fromUtf8(std::strerror(errno)));
        return;
    }

    if (wl_display_dispatch_pending(display_) < 0) {
        emit fatalError(QString::fromUtf8(std::strerror(errno)));
        return;
    }

    wl_display_flush(display_);
}

}  // namespace dms::wayland
