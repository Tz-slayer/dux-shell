#include "wayland/output_power.hpp"

#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"

#include <QDeadlineTimer>

#include <wayland-client.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <poll.h>

namespace dms::wayland {
namespace {

struct Output {
    std::string name;
    wl_output* proxy = nullptr;
    zxdg_output_v1* description = nullptr;
    zwlr_output_power_v1* power = nullptr;
    std::optional<uint32_t> mode;
    bool failed = false;
    bool removed = false;

    ~Output() {
        if (power) zwlr_output_power_v1_destroy(power);
        if (description) zxdg_output_v1_destroy(description);
        if (!proxy) return;
        if (wl_output_get_version(proxy) >= WL_OUTPUT_RELEASE_SINCE_VERSION) wl_output_release(proxy);
        else wl_output_destroy(proxy);
    }
};

struct Client {
    wl_display* display = wl_display_connect(nullptr);
    wl_registry* registry = nullptr;
    zwlr_output_power_manager_v1* manager = nullptr;
    zxdg_output_manager_v1* xdg = nullptr;
    std::map<uint32_t, Output> outputs;

    ~Client() {
        outputs.clear();
        if (manager) zwlr_output_power_manager_v1_destroy(manager);
        if (xdg) zxdg_output_manager_v1_destroy(xdg);
        if (registry) wl_registry_destroy(registry);
        if (display) wl_display_disconnect(display);
    }

    template <typename Predicate>
    bool wait(const QDeadlineTimer& deadline, Predicate ready) {
        for (;;) {
            if (wl_display_dispatch_pending(display) < 0) return false;
            if (ready()) return true;
            const auto remaining = deadline.remainingTime();
            if (remaining <= 0) return false;
            const int flushed = wl_display_flush(display);
            if (flushed < 0 && errno != EAGAIN) return false;
            const auto events = static_cast<short>(POLLIN | (flushed < 0 ? POLLOUT : 0));
            pollfd fd{wl_display_get_fd(display), events, 0};
            const int result = ::poll(&fd, 1, static_cast<int>(remaining));
            if (result < 0 && errno == EINTR) continue;
            if (result <= 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) return false;
            if ((fd.revents & POLLIN) != 0 && wl_display_dispatch(display) < 0) return false;
        }
    }

    bool sync(const QDeadlineTimer& deadline) {
        auto* callback = wl_display_sync(display);
        if (!callback) return false;
        bool done = false;
        static const wl_callback_listener listener{.done = [](void* data, wl_callback*, uint32_t) {
            *static_cast<bool*>(data) = true;
        }};
        wl_callback_add_listener(callback, &listener, &done);
        const bool synced = wait(deadline, [&] { return done; });
        wl_callback_destroy(callback);
        return synced;
    }
};

const wl_output_listener outputListener{
    .geometry = [](void*, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t) {},
    .mode = [](void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {},
    .done = [](void*, wl_output*) {},
    .scale = [](void*, wl_output*, int32_t) {},
    .name = [](void* data, wl_output*, const char* name) { static_cast<Output*>(data)->name = name; },
    .description = [](void*, wl_output*, const char*) {},
};

const zxdg_output_v1_listener descriptionListener{
    .logical_position = [](void*, zxdg_output_v1*, int32_t, int32_t) {},
    .logical_size = [](void*, zxdg_output_v1*, int32_t, int32_t) {},
    .done = [](void*, zxdg_output_v1*) {},
    .name = [](void* data, zxdg_output_v1*, const char* name) {
        auto& output = *static_cast<Output*>(data);
        if (output.name.empty()) output.name = name;
    },
    .description = [](void*, zxdg_output_v1*, const char*) {},
};

const zwlr_output_power_v1_listener powerListener{
    .mode = [](void* data, zwlr_output_power_v1*, uint32_t value) { static_cast<Output*>(data)->mode = value; },
    .failed = [](void* data, zwlr_output_power_v1*) { static_cast<Output*>(data)->failed = true; },
};

const wl_registry_listener registryListener{
    .global = [](void* data, wl_registry* registry, uint32_t id, const char* name, uint32_t version) {
        auto& client = *static_cast<Client*>(data);
        if (std::strcmp(name, wl_output_interface.name) == 0) {
            auto& output = client.outputs.try_emplace(id).first->second;
            output.proxy = static_cast<wl_output*>(wl_registry_bind(registry, id, &wl_output_interface, std::min(version, 4U)));
            if (output.proxy) wl_output_add_listener(output.proxy, &outputListener, &output);
        } else if (!client.manager && std::strcmp(name, zwlr_output_power_manager_v1_interface.name) == 0) {
            client.manager = static_cast<zwlr_output_power_manager_v1*>(
                wl_registry_bind(registry, id, &zwlr_output_power_manager_v1_interface, 1));
        } else if (!client.xdg && version >= 2 && std::strcmp(name, zxdg_output_manager_v1_interface.name) == 0) {
            client.xdg = static_cast<zxdg_output_manager_v1*>(
                wl_registry_bind(registry, id, &zxdg_output_manager_v1_interface, std::min(version, 3U)));
        }
    },
    .global_remove = [](void* data, wl_registry*, uint32_t id) {
        auto& client = *static_cast<Client*>(data);
        if (const auto iter = client.outputs.find(id); iter != client.outputs.end()) iter->second.removed = true;
    },
};

}  // namespace

int runOutputPowerCommand(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    const auto verb = args.size() > 1 ? args[1] : "list";
    if ((verb != "on" && verb != "off" && verb != "list") || args.size() > 3 ||
        (verb == "list" && args.size() > 2)) {
        err << "Usage: dms dpms <list|on [output]|off [output]>\n";
        return 2;
    }
    Client client;
    if (!client.display) {
        err << "Could not connect to the Wayland display\n";
        return 1;
    }
    const QDeadlineTimer deadline(verb == "list" ? 4000 : 10000);
    client.registry = wl_display_get_registry(client.display);
    if (!client.registry || wl_registry_add_listener(client.registry, &registryListener, &client) < 0 ||
        !client.sync(deadline) || !client.manager) {
        err << "The Wayland compositor does not provide output power management\n";
        return 1;
    }

    for (auto& [_, output] : client.outputs) {
        if (output.removed || !output.proxy) continue;
        if (client.xdg && wl_output_get_version(output.proxy) < WL_OUTPUT_NAME_SINCE_VERSION) {
            output.description = zxdg_output_manager_v1_get_xdg_output(client.xdg, output.proxy);
            if (output.description) zxdg_output_v1_add_listener(output.description, &descriptionListener, &output);
        }
        output.power = zwlr_output_power_manager_v1_get_output_power(client.manager, output.proxy);
        if (output.power) zwlr_output_power_v1_add_listener(output.power, &powerListener, &output);
    }
    if (!client.sync(deadline)) {
        err << "Could not enumerate Wayland outputs\n";
        return 1;
    }
    if (verb == "list") {
        for (const auto& [_, output] : client.outputs) {
            if (!output.removed && !output.failed && output.power && !output.name.empty()) out << output.name << '\n';
        }
        return 0;
    }
    const auto requested = args.size() == 3 ? args[2] : "all";
    const uint32_t mode = verb == "on" ? ZWLR_OUTPUT_POWER_V1_MODE_ON : ZWLR_OUTPUT_POWER_V1_MODE_OFF;
    std::vector<const Output*> pending;
    bool found = false;
    for (const auto& [_, output] : client.outputs) {
        if (output.removed || output.failed || !output.power ||
            (requested != "all" && requested != output.name)) continue;
        found = true;
        if (output.mode == mode) continue;
        zwlr_output_power_v1_set_mode(output.power, mode);
        pending.push_back(&output);
    }
    if (!found) {
        err << "No controllable Wayland output matched " << requested << '\n';
        return 1;
    }
    if (!client.wait(deadline, [&] {
            return std::ranges::all_of(pending, [mode](const Output* output) {
                return output->removed || output->failed || output->mode == mode;
            });
        })) {
        err << "Timed out waiting for display power change\n";
        return 1;
    }
    if (std::ranges::any_of(pending, [mode](const Output* output) { return !output->removed && output->mode != mode; })) {
        err << "A Wayland output refused the power change\n";
        return 1;
    }
    return 0;
}

}  // namespace dms::wayland
