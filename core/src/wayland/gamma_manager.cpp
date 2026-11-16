#include "wayland/gamma_manager.hpp"

#include "wlr-gamma-control-unstable-v1-client-protocol.h"

#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace dms::wayland {

GammaManager::GammaManager(WlSharedContext* wlCtx, QObject* parent)
    : QObject(parent), wlCtx_(wlCtx) {
    if (wlCtx_ == nullptr || !wlCtx_->isConnected()) {
        return;
    }

    wlCtx_->addGlobalListener(
        [this](wl_registry* reg, uint32_t name, const char* iface, uint32_t version) {
            if (iface == nullptr) {
                return;
            }
            if (std::strcmp(iface, zwlr_gamma_control_manager_v1_interface.name) == 0) {
                bindGammaManager(reg, name, version);
            } else if (std::strcmp(iface, wl_output_interface.name) == 0) {
                bindOutput(reg, name, version);
            }
        },
        [this](uint32_t name) {
            if (name == gammaMgrGlobal_ && gammaMgr_ != nullptr) {
                zwlr_gamma_control_manager_v1_destroy(gammaMgr_);
                gammaMgr_ = nullptr;
                gammaMgrGlobal_ = 0;
            }
            if (auto it = outputs_.find(name); it != outputs_.end()) {
                if (it->second->gammaCtrl != nullptr) {
                    zwlr_gamma_control_v1_destroy(it->second->gammaCtrl);
                }
                if (it->second->output != nullptr) {
                    wl_output_destroy(it->second->output);
                }
                outputs_.erase(it);
                refreshState();
            }
        });
    wlCtx_->roundtrip();
}

GammaManager::~GammaManager() {
    for (auto& [_, out] : outputs_) {
        if (out->gammaCtrl != nullptr) {
            zwlr_gamma_control_v1_destroy(out->gammaCtrl);
        }
        if (out->output != nullptr) {
            wl_output_destroy(out->output);
        }
    }
    outputs_.clear();
    if (gammaMgr_ != nullptr) {
        zwlr_gamma_control_manager_v1_destroy(gammaMgr_);
        gammaMgr_ = nullptr;
    }
}

void GammaManager::bindGammaManager(wl_registry* reg, uint32_t name, uint32_t version) {
    if (gammaMgr_ != nullptr) {
        return;
    }
    gammaMgrGlobal_ = name;
    gammaMgr_ = static_cast<zwlr_gamma_control_manager_v1*>(
        wl_registry_bind(reg, name, &zwlr_gamma_control_manager_v1_interface, std::min<uint32_t>(version, 1U)));
    for (auto& [_, out] : outputs_) {
        ensureGammaControl(*out);
    }
}

void GammaManager::bindOutput(wl_registry* reg, uint32_t name, uint32_t version) {
    auto handle = std::make_unique<OutputHandle>();
    handle->globalName = name;
    const uint32_t bindVer = std::min<uint32_t>(version, 4U);
    handle->output = static_cast<wl_output*>(wl_registry_bind(reg, name, &wl_output_interface, bindVer));
    if (handle->output == nullptr) {
        return;
    }

    struct OutCtx {
        GammaManager* mgr;
        uint32_t globalName;
    };
    auto* ctx = new OutCtx{this, name};
    static const wl_output_listener kOutListener = {
        .geometry = [](void*, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t) {},
        .mode = [](void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {},
        .done = [](void* d, wl_output*) {
            static_cast<OutCtx*>(d)->mgr->refreshState();
        },
        .scale = [](void*, wl_output*, int32_t) {},
        .name = [](void* d, wl_output*, const char* s) {
            auto* c = static_cast<OutCtx*>(d);
            if (auto it = c->mgr->outputs_.find(c->globalName); it != c->mgr->outputs_.end()) {
                it->second->name = s ? s : "";
            }
        },
        .description = [](void*, wl_output*, const char*) {},
    };
    wl_output_add_listener(handle->output, &kOutListener, ctx);
    OutputHandle* raw = handle.get();
    outputs_.emplace(name, std::move(handle));
    ensureGammaControl(*raw);
}

void GammaManager::ensureGammaControl(OutputHandle& out) {
    if (gammaMgr_ == nullptr || out.output == nullptr || out.gammaCtrl != nullptr) {
        return;
    }
    out.gammaCtrl = zwlr_gamma_control_manager_v1_get_gamma_control(gammaMgr_, out.output);
    if (out.gammaCtrl == nullptr) {
        return;
    }

    struct GammaCtx {
        GammaManager* mgr;
        uint32_t globalName;
    };
    auto* ctx = new GammaCtx{this, out.globalName};
    static const zwlr_gamma_control_v1_listener kGammaListener = {
        .gamma_size = [](void* d, zwlr_gamma_control_v1*, uint32_t size) {
            auto* c = static_cast<GammaCtx*>(d);
            if (auto it = c->mgr->outputs_.find(c->globalName); it != c->mgr->outputs_.end()) {
                it->second->gammaSize = size;
                if (c->mgr->getState().config.enabled) {
                    c->mgr->applyToOutput(*it->second);
                }
            }
        },
        .failed = [](void* d, zwlr_gamma_control_v1* ctrl) {
            auto* c = static_cast<GammaCtx*>(d);
            if (auto it = c->mgr->outputs_.find(c->globalName); it != c->mgr->outputs_.end()) {
                it->second->refused = true;
                if (it->second->gammaCtrl == ctrl) {
                    zwlr_gamma_control_v1_destroy(ctrl);
                    it->second->gammaCtrl = nullptr;
                }
                c->mgr->refreshState();
            }
            delete c;
        },
    };
    zwlr_gamma_control_v1_add_listener(out.gammaCtrl, &kGammaListener, ctx);
}

void GammaManager::kelvinToRgb(int kelvin, double& r, double& g, double& b) noexcept {
    const double temp = static_cast<double>(std::clamp(kelvin, 1000, 10000)) / 100.0;
    if (temp <= 66.0) {
        r = 1.0;
        g = std::clamp((99.4708025861 * std::log(temp) - 161.1195681661) / 255.0, 0.0, 1.0);
        b = (temp <= 19.0)
                ? 0.0
                : std::clamp((138.5177312231 * std::log(temp - 10.0) - 305.0447927307) / 255.0, 0.0, 1.0);
        return;
    }
    r = std::clamp((329.698727446 * std::pow(temp - 60.0, -0.1332047592)) / 255.0, 0.0, 1.0);
    g = std::clamp((288.1221695283 * std::pow(temp - 60.0, -0.0755148492)) / 255.0, 0.0, 1.0);
    b = 1.0;
}

void GammaManager::fillGammaTable(uint16_t* table, uint32_t size, int kelvin, double gamma) noexcept {
    if (table == nullptr || size == 0) {
        return;
    }
    double rMul = 1.0, gMul = 1.0, bMul = 1.0;
    kelvinToRgb(kelvin, rMul, gMul, bMul);
    const double invGamma = (gamma > 0.05) ? (1.0 / gamma) : 1.0;

    uint16_t* rOut = table;
    uint16_t* gOut = table + size;
    uint16_t* bOut = table + (2ULL * size);

    const double denom = static_cast<double>(std::max<uint32_t>(size - 1, 1));
    for (uint32_t i = 0; i < size; ++i) {
        const double x = static_cast<double>(i) / denom;
        const double curved = std::pow(x, invGamma);
        rOut[i] = static_cast<uint16_t>(std::clamp(std::llround(curved * rMul * 65535.0), 0LL, 65535LL));
        gOut[i] = static_cast<uint16_t>(std::clamp(std::llround(curved * gMul * 65535.0), 0LL, 65535LL));
        bOut[i] = static_cast<uint16_t>(std::clamp(std::llround(curved * bMul * 65535.0), 0LL, 65535LL));
    }
}

void GammaManager::applyToOutput(OutputHandle& out) {
    if (out.gammaCtrl == nullptr || out.gammaSize == 0 || out.refused) {
        return;
    }
    const GammaState st = getState();
    const int targetTemp = st.config.enabled ? st.currentTemp : 6500;
    const double targetGamma = st.config.enabled ? st.config.gamma : 1.0;

    const size_t totalBytes = static_cast<size_t>(out.gammaSize) * 3ULL * sizeof(uint16_t);
    const int fd = ::memfd_create("dms-gamma", MFD_CLOEXEC);
    if (fd < 0) {
        return;
    }
    if (::ftruncate(fd, static_cast<off_t>(totalBytes)) != 0) {
        ::close(fd);
        return;
    }

    std::vector<uint16_t> table(static_cast<size_t>(out.gammaSize) * 3ULL);
    fillGammaTable(table.data(), out.gammaSize, targetTemp, targetGamma);
    const ssize_t written = ::pwrite(fd, table.data(), totalBytes, 0);
    if (written == static_cast<ssize_t>(totalBytes)) {
        zwlr_gamma_control_v1_set_gamma(out.gammaCtrl, fd);
        if (wlCtx_ != nullptr) {
            wlCtx_->flush();
        }
    }
    ::close(fd);
}

void GammaManager::applyAllOutputs() {
    for (auto& [_, out] : outputs_) {
        applyToOutput(*out);
    }
}

void GammaManager::refreshState() {
    std::vector<std::string> names;
    std::vector<std::string> refused;
    for (const auto& [_, out] : outputs_) {
        if (out->name.empty()) {
            continue;
        }
        names.push_back(out->name);
        if (out->refused) {
            refused.push_back(out->name);
        }
    }
    std::sort(names.begin(), names.end());
    std::sort(refused.begin(), refused.end());

    {
        std::unique_lock lock(stateMu_);
        state_.outputs = std::move(names);
        state_.gammaRefused = std::move(refused);
    }

    if (ipcServer_ != nullptr) {
        const GammaState st = getState();
        ipcServer_->publishEvent("gamma", [&st](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, st);
            return obj;
        });
    }
}

GammaState GammaManager::getState() const {
    std::shared_lock lock(stateMu_);
    return state_;
}

bool GammaManager::setTemperature(int lowTemp, int highTemp, std::string* errOut) {
    if (lowTemp < 1000 || lowTemp > 10000 || highTemp < 1000 || highTemp > 10000) {
        if (errOut != nullptr) {
            *errOut = "temperature must be between 1000 and 10000";
        }
        return false;
    }
    {
        std::unique_lock lock(stateMu_);
        state_.config.lowTemp = lowTemp;
        state_.config.highTemp = highTemp;
        state_.currentTemp = state_.config.enabled ? lowTemp : highTemp;
    }
    applyAllOutputs();
    refreshState();
    return true;
}

bool GammaManager::setGamma(double gamma, std::string* errOut) {
    if (gamma < 0.1 || gamma > 5.0) {
        if (errOut != nullptr) {
            *errOut = "gamma must be between 0.1 and 5.0";
        }
        return false;
    }
    {
        std::unique_lock lock(stateMu_);
        state_.config.gamma = gamma;
    }
    applyAllOutputs();
    refreshState();
    return true;
}

bool GammaManager::setEnabled(bool enabled, std::string*) {
    {
        std::unique_lock lock(stateMu_);
        state_.config.enabled = enabled;
        state_.currentTemp = enabled ? state_.config.lowTemp : state_.config.highTemp;
    }
    applyAllOutputs();
    refreshState();
    return true;
}

void GammaManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const GammaState& st) {
    yyjson_mut_val* cfg = doc.newObj();
    doc.addInt(cfg, "LowTemp", st.config.lowTemp);
    doc.addInt(cfg, "HighTemp", st.config.highTemp);
    doc.addDouble(cfg, "Gamma", st.config.gamma);
    doc.addDouble(cfg, "Contrast", st.config.contrast);
    doc.addBool(cfg, "Enabled", st.config.enabled);
    doc.addVal(obj, "config", cfg);

    doc.addInt(obj, "currentTemp", st.currentTemp);
    doc.addBool(obj, "isDay", st.isDay);

    yyjson_mut_val* outs = doc.newArr();
    for (const auto& o : st.outputs) {
        doc.arrAddStr(outs, o);
    }
    doc.addVal(obj, "outputs", outs);

    if (!st.gammaRefused.empty()) {
        yyjson_mut_val* ref = doc.newArr();
        for (const auto& r : st.gammaRefused) {
            doc.arrAddStr(ref, r);
        }
        doc.addVal(obj, "gammaRefused", ref);
    }
}

void GammaManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (isAvailable()) {
        server.addCapability("gamma");
    }

    server.registerSubscriptionService("gamma", [this](ipc::JsonMutDoc& doc) {
        const GammaState st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("wayland.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "wayland.gamma.getState") {
            const GammaState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "wayland.gamma.setTemperature") {
            const int low = static_cast<int>(ipc::json::getInt(req.params, "low").value_or(4500));
            const int high = static_cast<int>(ipc::json::getInt(req.params, "high").value_or(6500));
            std::string err;
            if (!setTemperature(low, high, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "temperature updated");
            return;
        }
        if (req.method == "wayland.gamma.setGamma") {
            const auto g = ipc::json::getDouble(req.params, "gamma");
            if (!g.has_value()) {
                conn.respondError(req.id, "gamma is required");
                return;
            }
            std::string err;
            if (!setGamma(*g, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "gamma updated");
            return;
        }
        if (req.method == "wayland.gamma.setEnabled") {
            const auto en = ipc::json::getBool(req.params, "enabled");
            if (!en.has_value()) {
                conn.respondError(req.id, "enabled is required");
                return;
            }
            std::string err;
            if (!setEnabled(*en, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "enabled updated");
            return;
        }
        if (req.method == "wayland.icc.listOutputs") {
            const GammaState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& o : st.outputs) {
                    doc.arrAddStr(arr, o);
                }
                doc.addVal(obj, "outputs", arr);
                return obj;
            });
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::wayland
