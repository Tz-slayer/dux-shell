#pragma once

#include "ipc/ipc_server.hpp"
#include "wayland/wl_shared_context.hpp"

#include <QObject>

#include <cstdint>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct zwlr_output_manager_v1;
struct zwlr_output_head_v1;
struct zwlr_output_mode_v1;

namespace dms::wlroutput {

struct OutputMode {
    int32_t width = 0;
    int32_t height = 0;
    int32_t refresh = 0;
    bool preferred = false;
    uint32_t id = 0;
};

struct Output {
    std::string name;
    std::string description;
    std::string make;
    std::string model;
    std::string serialNumber;
    int32_t physicalWidth = 0;
    int32_t physicalHeight = 0;
    bool enabled = false;
    int32_t x = 0;
    int32_t y = 0;
    int32_t transform = 0;
    double scale = 1.0;
    std::optional<OutputMode> currentMode;
    std::vector<OutputMode> modes;
    uint32_t adaptiveSync = 0;
    bool adaptiveSyncSupported = false;
    uint32_t id = 0;
};

struct State {
    std::vector<Output> outputs;
    uint32_t serial = 0;
};

struct HeadConfig {
    std::string name;
    bool enabled = false;
    std::optional<uint32_t> modeId;
    struct CustomMode {
        int32_t width = 0;
        int32_t height = 0;
        int32_t refresh = 0;
    };
    std::optional<CustomMode> customMode;
    std::optional<std::pair<int32_t, int32_t>> position;
    std::optional<int32_t> transform;
    std::optional<double> scale;
    std::optional<uint32_t> adaptiveSync;
};

/// Event-driven zwlr_output_manager_v1 manager over WlSharedContext.
class WlrOutputManager : public QObject {
    Q_OBJECT

public:
    explicit WlrOutputManager(wayland::WlSharedContext* wlCtx = nullptr, QObject* parent = nullptr);
    ~WlrOutputManager() override;

    [[nodiscard]] bool isAvailable() const noexcept { return manager_ != nullptr; }
    [[nodiscard]] State getState() const;

    bool applyConfiguration(const std::vector<HeadConfig>& heads, bool testOnly, std::string* errOut = nullptr);
    void registerIpc(ipc::IpcServer& server);

    static bool parseHeadsJson(yyjson_val* headsArr, std::vector<HeadConfig>& out, std::string* errOut = nullptr);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& state);

private:
    struct ModeHandle {
        WlrOutputManager* mgr = nullptr;
        uint32_t id = 0;
        zwlr_output_mode_v1* proxy = nullptr;
        OutputMode info;
    };

    struct HeadHandle {
        WlrOutputManager* mgr = nullptr;
        uint32_t id = 0;
        zwlr_output_head_v1* proxy = nullptr;
        Output info;
        zwlr_output_mode_v1* currentModeProxy = nullptr;
        std::vector<uint32_t> modeIds;
    };

    void bindManager(wl_registry* reg, uint32_t name, uint32_t version);
    void rebuildState(uint32_t serial);
    void removeHead(uint32_t headId);
    void removeMode(uint32_t modeId);

    wayland::WlSharedContext* wlCtx_ = nullptr;
    zwlr_output_manager_v1* manager_ = nullptr;
    uint32_t managerGlobalName_ = 0;
    uint32_t managerVersion_ = 0;
    uint32_t nextId_ = 1;

    std::unordered_map<uint32_t, std::unique_ptr<HeadHandle>> heads_;
    std::unordered_map<uint32_t, std::unique_ptr<ModeHandle>> modes_;
    mutable std::shared_mutex stateMu_;
    State state_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::wlroutput
