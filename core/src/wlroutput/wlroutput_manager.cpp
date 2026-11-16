#include "wlroutput/wlroutput_manager.hpp"

#include "wlr-output-management-unstable-v1-client-protocol.h"

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace dms::wlroutput {

namespace {

struct ConfigResult {
    bool done = false;
    bool succeeded = false;
    bool cancelled = false;
};

void serializeMode(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const OutputMode& m) {
    doc.addInt(obj, "width", m.width);
    doc.addInt(obj, "height", m.height);
    doc.addInt(obj, "refresh", m.refresh);
    doc.addBool(obj, "preferred", m.preferred);
    doc.addUInt(obj, "id", m.id);
}

}  // namespace

WlrOutputManager::WlrOutputManager(wayland::WlSharedContext* wlCtx, QObject* parent)
    : QObject(parent), wlCtx_(wlCtx) {
    if (wlCtx_ == nullptr || !wlCtx_->isConnected()) {
        return;
    }

    wlCtx_->addGlobalListener(
        [this](wl_registry* reg, uint32_t name, const char* iface, uint32_t version) {
            if (iface != nullptr && std::strcmp(iface, zwlr_output_manager_v1_interface.name) == 0) {
                bindManager(reg, name, version);
            }
        },
        [this](uint32_t name) {
            if (name == managerGlobalName_ && manager_ != nullptr) {
                zwlr_output_manager_v1_destroy(manager_);
                manager_ = nullptr;
                managerGlobalName_ = 0;
                heads_.clear();
                modes_.clear();
                rebuildState(0);
            }
        });
    wlCtx_->roundtrip();
}

WlrOutputManager::~WlrOutputManager() {
    for (auto& [_, m] : modes_) {
        if (m->proxy != nullptr) {
            if (managerVersion_ >= ZWLR_OUTPUT_MODE_V1_RELEASE_SINCE_VERSION) {
                zwlr_output_mode_v1_release(m->proxy);
            } else {
                zwlr_output_mode_v1_destroy(m->proxy);
            }
        }
    }
    modes_.clear();
    for (auto& [_, h] : heads_) {
        if (h->proxy != nullptr) {
            if (managerVersion_ >= ZWLR_OUTPUT_HEAD_V1_RELEASE_SINCE_VERSION) {
                zwlr_output_head_v1_release(h->proxy);
            } else {
                zwlr_output_head_v1_destroy(h->proxy);
            }
        }
    }
    heads_.clear();
    if (manager_ != nullptr) {
        zwlr_output_manager_v1_stop(manager_);
        zwlr_output_manager_v1_destroy(manager_);
        manager_ = nullptr;
    }
}

void WlrOutputManager::bindManager(wl_registry* reg, uint32_t name, uint32_t version) {
    if (manager_ != nullptr) {
        return;
    }
    managerGlobalName_ = name;
    managerVersion_ = std::min<uint32_t>(version, 4U);
    manager_ = static_cast<zwlr_output_manager_v1*>(
        wl_registry_bind(reg, name, &zwlr_output_manager_v1_interface, managerVersion_));
    if (manager_ == nullptr) {
        return;
    }

    static const zwlr_output_manager_v1_listener kMgrListener = {
        .head = [](void* data, zwlr_output_manager_v1*, zwlr_output_head_v1* headProxy) {
            auto* self = static_cast<WlrOutputManager*>(data);
            auto handle = std::make_unique<HeadHandle>();
            handle->mgr = self;
            handle->id = self->nextId_++;
            handle->proxy = headProxy;
            handle->info.id = handle->id;
            HeadHandle* rawHead = handle.get();

            static const zwlr_output_head_v1_listener kHeadListener = {
                .name = [](void* d, zwlr_output_head_v1*, const char* s) {
                    static_cast<HeadHandle*>(d)->info.name = s ? s : "";
                },
                .description = [](void* d, zwlr_output_head_v1*, const char* s) {
                    static_cast<HeadHandle*>(d)->info.description = s ? s : "";
                },
                .physical_size = [](void* d, zwlr_output_head_v1*, int32_t w, int32_t h) {
                    auto* hnd = static_cast<HeadHandle*>(d);
                    hnd->info.physicalWidth = w;
                    hnd->info.physicalHeight = h;
                },
                .mode = [](void* d, zwlr_output_head_v1*, zwlr_output_mode_v1* modeProxy) {
                    auto* hnd = static_cast<HeadHandle*>(d);
                    auto mode = std::make_unique<ModeHandle>();
                    mode->mgr = hnd->mgr;
                    mode->id = hnd->mgr->nextId_++;
                    mode->proxy = modeProxy;
                    mode->info.id = mode->id;
                    hnd->modeIds.push_back(mode->id);
                    ModeHandle* rawMode = mode.get();

                    static const zwlr_output_mode_v1_listener kModeListener = {
                        .size = [](void* md, zwlr_output_mode_v1*, int32_t w, int32_t h) {
                            auto* m = static_cast<ModeHandle*>(md);
                            m->info.width = w;
                            m->info.height = h;
                        },
                        .refresh = [](void* md, zwlr_output_mode_v1*, int32_t r) {
                            static_cast<ModeHandle*>(md)->info.refresh = r;
                        },
                        .preferred = [](void* md, zwlr_output_mode_v1*) {
                            static_cast<ModeHandle*>(md)->info.preferred = true;
                        },
                        .finished = [](void* md, zwlr_output_mode_v1*) {
                            auto* m = static_cast<ModeHandle*>(md);
                            m->mgr->removeMode(m->id);
                        },
                    };
                    hnd->mgr->modes_.emplace(mode->id, std::move(mode));
                    zwlr_output_mode_v1_add_listener(modeProxy, &kModeListener, rawMode);
                },
                .enabled = [](void* d, zwlr_output_head_v1*, int32_t enabled) {
                    static_cast<HeadHandle*>(d)->info.enabled = (enabled != 0);
                },
                .current_mode = [](void* d, zwlr_output_head_v1*, zwlr_output_mode_v1* modeProxy) {
                    static_cast<HeadHandle*>(d)->currentModeProxy = modeProxy;
                },
                .position = [](void* d, zwlr_output_head_v1*, int32_t x, int32_t y) {
                    auto* hnd = static_cast<HeadHandle*>(d);
                    hnd->info.x = x;
                    hnd->info.y = y;
                },
                .transform = [](void* d, zwlr_output_head_v1*, int32_t tr) {
                    static_cast<HeadHandle*>(d)->info.transform = tr;
                },
                .scale = [](void* d, zwlr_output_head_v1*, wl_fixed_t s) {
                    static_cast<HeadHandle*>(d)->info.scale = wl_fixed_to_double(s);
                },
                .finished = [](void* d, zwlr_output_head_v1*) {
                    auto* hnd = static_cast<HeadHandle*>(d);
                    hnd->mgr->removeHead(hnd->id);
                },
                .make = [](void* d, zwlr_output_head_v1*, const char* s) {
                    static_cast<HeadHandle*>(d)->info.make = s ? s : "";
                },
                .model = [](void* d, zwlr_output_head_v1*, const char* s) {
                    static_cast<HeadHandle*>(d)->info.model = s ? s : "";
                },
                .serial_number = [](void* d, zwlr_output_head_v1*, const char* s) {
                    static_cast<HeadHandle*>(d)->info.serialNumber = s ? s : "";
                },
                .adaptive_sync = [](void* d, zwlr_output_head_v1*, uint32_t state) {
                    auto* hnd = static_cast<HeadHandle*>(d);
                    hnd->info.adaptiveSync = state;
                    hnd->info.adaptiveSyncSupported = true;
                },
            };

            self->heads_.emplace(rawHead->id, std::move(handle));
            zwlr_output_head_v1_add_listener(headProxy, &kHeadListener, rawHead);
        },
        .done = [](void* data, zwlr_output_manager_v1*, uint32_t serial) {
            static_cast<WlrOutputManager*>(data)->rebuildState(serial);
        },
        .finished = [](void* data, zwlr_output_manager_v1*) {
            auto* self = static_cast<WlrOutputManager*>(data);
            if (self->manager_ != nullptr) {
                zwlr_output_manager_v1_destroy(self->manager_);
                self->manager_ = nullptr;
            }
        },
    };

    zwlr_output_manager_v1_add_listener(manager_, &kMgrListener, this);
}

void WlrOutputManager::removeHead(uint32_t headId) {
    heads_.erase(headId);
}

void WlrOutputManager::removeMode(uint32_t modeId) {
    modes_.erase(modeId);
    for (auto& [_, h] : heads_) {
        h->modeIds.erase(
            std::remove(h->modeIds.begin(), h->modeIds.end(), modeId), h->modeIds.end());
    }
}

void WlrOutputManager::rebuildState(uint32_t serial) {
    State next;
    next.serial = serial;
    next.outputs.reserve(heads_.size());

    for (const auto& [_, head] : heads_) {
        Output out = head->info;
        out.modes.clear();
        out.currentMode.reset();
        for (uint32_t mid : head->modeIds) {
            auto mIt = modes_.find(mid);
            if (mIt == modes_.end()) {
                continue;
            }
            out.modes.push_back(mIt->second->info);
            if (mIt->second->proxy == head->currentModeProxy) {
                out.currentMode = mIt->second->info;
            }
        }
        next.outputs.push_back(std::move(out));
    }

    std::sort(next.outputs.begin(), next.outputs.end(), [](const Output& a, const Output& b) {
        return a.name < b.name;
    });

    {
        std::unique_lock lock(stateMu_);
        state_ = std::move(next);
    }

    if (ipcServer_ != nullptr) {
        const State snapshot = getState();
        ipcServer_->publishEvent("wlroutput", [&snapshot](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, snapshot);
            return obj;
        });
    }
}

State WlrOutputManager::getState() const {
    std::shared_lock lock(stateMu_);
    return state_;
}

bool WlrOutputManager::applyConfiguration(
    const std::vector<HeadConfig>& heads, bool testOnly, std::string* errOut) {
    if (manager_ == nullptr || wlCtx_ == nullptr || !wlCtx_->isConnected()) {
        if (errOut != nullptr) {
            *errOut = "wlroutput manager unavailable";
        }
        return false;
    }

    const uint32_t serial = getState().serial;
    zwlr_output_configuration_v1* cfg = zwlr_output_manager_v1_create_configuration(manager_, serial);
    if (cfg == nullptr) {
        if (errOut != nullptr) {
            *errOut = "failed to create wlr output configuration";
        }
        return false;
    }

    ConfigResult result;
    static const zwlr_output_configuration_v1_listener kCfgListener = {
        .succeeded = [](void* d, zwlr_output_configuration_v1*) {
            auto* r = static_cast<ConfigResult*>(d);
            r->succeeded = true;
            r->done = true;
        },
        .failed = [](void* d, zwlr_output_configuration_v1*) {
            auto* r = static_cast<ConfigResult*>(d);
            r->succeeded = false;
            r->done = true;
        },
        .cancelled = [](void* d, zwlr_output_configuration_v1*) {
            auto* r = static_cast<ConfigResult*>(d);
            r->cancelled = true;
            r->done = true;
        },
    };
    zwlr_output_configuration_v1_add_listener(cfg, &kCfgListener, &result);

    for (const auto& hc : heads) {
        HeadHandle* target = nullptr;
        for (const auto& [_, h] : heads_) {
            if (h->info.name == hc.name) {
                target = h.get();
                break;
            }
        }
        if (target == nullptr) {
            zwlr_output_configuration_v1_destroy(cfg);
            if (errOut != nullptr) {
                *errOut = "output not found: " + hc.name;
            }
            return false;
        }
        if (!hc.enabled) {
            zwlr_output_configuration_v1_disable_head(cfg, target->proxy);
            continue;
        }

        zwlr_output_configuration_head_v1* cfgHead =
            zwlr_output_configuration_v1_enable_head(cfg, target->proxy);
        if (hc.modeId.has_value()) {
            if (auto mIt = modes_.find(*hc.modeId); mIt != modes_.end()) {
                zwlr_output_configuration_head_v1_set_mode(cfgHead, mIt->second->proxy);
            }
        } else if (hc.customMode.has_value()) {
            zwlr_output_configuration_head_v1_set_custom_mode(
                cfgHead, hc.customMode->width, hc.customMode->height, hc.customMode->refresh);
        }
        if (hc.position.has_value()) {
            zwlr_output_configuration_head_v1_set_position(cfgHead, hc.position->first, hc.position->second);
        }
        if (hc.transform.has_value()) {
            zwlr_output_configuration_head_v1_set_transform(cfgHead, *hc.transform);
        }
        if (hc.scale.has_value()) {
            zwlr_output_configuration_head_v1_set_scale(cfgHead, wl_fixed_from_double(*hc.scale));
        }
        if (hc.adaptiveSync.has_value() &&
            managerVersion_ >= ZWLR_OUTPUT_CONFIGURATION_HEAD_V1_SET_ADAPTIVE_SYNC_SINCE_VERSION) {
            zwlr_output_configuration_head_v1_set_adaptive_sync(cfgHead, *hc.adaptiveSync);
        }
    }

    if (testOnly) {
        zwlr_output_configuration_v1_test(cfg);
    } else {
        zwlr_output_configuration_v1_apply(cfg);
    }

    wlCtx_->flush();
    while (!result.done) {
        if (wl_display_dispatch(wlCtx_->display()) < 0) {
            break;
        }
    }
    zwlr_output_configuration_v1_destroy(cfg);

    if (!result.succeeded) {
        if (errOut != nullptr) {
            *errOut = result.cancelled ? "configuration cancelled (stale serial)" : "configuration rejected";
        }
        return false;
    }
    return true;
}

bool WlrOutputManager::parseHeadsJson(yyjson_val* headsArr, std::vector<HeadConfig>& out, std::string* errOut) {
    if (headsArr == nullptr || !yyjson_is_arr(headsArr)) {
        if (errOut != nullptr) {
            *errOut = "missing 'heads' parameter";
        }
        return false;
    }

    size_t idx = 0;
    size_t max = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(headsArr, idx, max, item) {
        if (!yyjson_is_obj(item)) {
            continue;
        }
        auto name = ipc::json::getStr(item, "name");
        if (!name.has_value() || name->empty()) {
            if (errOut != nullptr) {
                *errOut = "head missing name";
            }
            return false;
        }
        HeadConfig hc;
        hc.name.assign(*name);
        hc.enabled = ipc::json::getBool(item, "enabled").value_or(true);
        if (auto mid = ipc::json::getInt(item, "modeId")) {
            hc.modeId = static_cast<uint32_t>(*mid);
        }
        if (yyjson_val* cm = yyjson_obj_get(item, "customMode"); cm != nullptr && yyjson_is_obj(cm)) {
            HeadConfig::CustomMode custom;
            custom.width = static_cast<int32_t>(ipc::json::getInt(cm, "width").value_or(0));
            custom.height = static_cast<int32_t>(ipc::json::getInt(cm, "height").value_or(0));
            custom.refresh = static_cast<int32_t>(ipc::json::getInt(cm, "refresh").value_or(0));
            hc.customMode = custom;
        }
        if (yyjson_val* pos = yyjson_obj_get(item, "position"); pos != nullptr && yyjson_is_obj(pos)) {
            hc.position = std::make_pair(
                static_cast<int32_t>(ipc::json::getInt(pos, "x").value_or(0)),
                static_cast<int32_t>(ipc::json::getInt(pos, "y").value_or(0)));
        }
        if (auto tr = ipc::json::getInt(item, "transform")) {
            hc.transform = static_cast<int32_t>(*tr);
        }
        if (auto sc = ipc::json::getDouble(item, "scale")) {
            hc.scale = *sc;
        }
        if (auto vs = ipc::json::getInt(item, "adaptiveSync")) {
            hc.adaptiveSync = static_cast<uint32_t>(*vs);
        }
        out.push_back(std::move(hc));
    }
    return true;
}

void WlrOutputManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& o : st.outputs) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "name", o.name);
        doc.addStr(item, "description", o.description);
        doc.addStr(item, "make", o.make);
        doc.addStr(item, "model", o.model);
        doc.addStr(item, "serialNumber", o.serialNumber);
        doc.addInt(item, "physicalWidth", o.physicalWidth);
        doc.addInt(item, "physicalHeight", o.physicalHeight);
        doc.addBool(item, "enabled", o.enabled);
        doc.addInt(item, "x", o.x);
        doc.addInt(item, "y", o.y);
        doc.addInt(item, "transform", o.transform);
        doc.addDouble(item, "scale", o.scale);
        if (o.currentMode.has_value()) {
            yyjson_mut_val* cm = doc.newObj();
            serializeMode(doc, cm, *o.currentMode);
            doc.addVal(item, "currentMode", cm);
        } else {
            yyjson_mut_obj_add_null(doc.raw(), item, "currentMode");
        }
        yyjson_mut_val* modesArr = doc.newArr();
        for (const auto& m : o.modes) {
            yyjson_mut_val* mo = doc.newObj();
            serializeMode(doc, mo, m);
            doc.arrAddVal(modesArr, mo);
        }
        doc.addVal(item, "modes", modesArr);
        doc.addUInt(item, "adaptiveSync", o.adaptiveSync);
        doc.addBool(item, "adaptiveSyncSupported", o.adaptiveSyncSupported);
        doc.addUInt(item, "id", o.id);
        doc.arrAddVal(arr, item);
    }
    doc.addVal(obj, "outputs", arr);
    doc.addUInt(obj, "serial", st.serial);
}

void WlrOutputManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (!isAvailable()) {
        return;
    }
    server.addCapability("wlroutput");
    server.registerSubscriptionService("wlroutput", [this](ipc::JsonMutDoc& doc) {
        const State snapshot = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, snapshot);
        return obj;
    });

    server.router().handlePrefix("wlroutput.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "wlroutput.getState") {
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }
        if (req.method == "wlroutput.applyConfiguration" || req.method == "wlroutput.testConfiguration") {
            const bool testOnly = (req.method == "wlroutput.testConfiguration");
            yyjson_val* headsArr = (req.params != nullptr && yyjson_is_obj(req.params))
                                       ? yyjson_obj_get(req.params, "heads")
                                       : nullptr;
            std::vector<HeadConfig> heads;
            std::string err;
            if (!parseHeadsJson(headsArr, heads, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            if (!applyConfiguration(heads, testOnly, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, testOnly ? "configuration test succeeded" : "configuration applied");
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::wlroutput
