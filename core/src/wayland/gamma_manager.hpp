#pragma once

#include "ipc/ipc_server.hpp"
#include "wayland/wl_shared_context.hpp"

#include <QObject>

#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct wl_output;
struct zwlr_gamma_control_manager_v1;
struct zwlr_gamma_control_v1;

namespace dms::wayland {

struct GammaConfig {
    int lowTemp = 4500;
    int highTemp = 6500;
    double gamma = 1.0;
    double contrast = 1.0;
    bool enabled = false;
};

struct GammaState {
    GammaConfig config;
    int currentTemp = 6500;
    bool isDay = true;
    std::vector<std::string> outputs;
    std::vector<std::string> gammaRefused;
};

/// Wayland zwlr_gamma_control_manager_v1 night-light / color-temperature ramp manager.
class GammaManager : public QObject {
    Q_OBJECT

public:
    explicit GammaManager(WlSharedContext* wlCtx = nullptr, QObject* parent = nullptr);
    ~GammaManager() override;

    [[nodiscard]] bool isAvailable() const noexcept { return gammaMgr_ != nullptr; }
    [[nodiscard]] GammaState getState() const;

    bool setTemperature(int lowTemp, int highTemp, std::string* errOut = nullptr);
    bool setGamma(double gamma, std::string* errOut = nullptr);
    bool setEnabled(bool enabled, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);

    /// Computes normalized RGB multipliers for color temperature in Kelvin (1000..10000).
    static void kelvinToRgb(int kelvin, double& r, double& g, double& b) noexcept;
    /// Fills 16-bit R,G,B gamma LUT ramps (`size` entries per channel, total `3 * size` uint16_t).
    static void fillGammaTable(uint16_t* table, uint32_t size, int kelvin, double gamma) noexcept;
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const GammaState& st);

private:
    struct OutputHandle {
        uint32_t globalName = 0;
        wl_output* output = nullptr;
        zwlr_gamma_control_v1* gammaCtrl = nullptr;
        uint32_t gammaSize = 0;
        std::string name;
        bool refused = false;
    };

    void bindGammaManager(wl_registry* reg, uint32_t name, uint32_t version);
    void bindOutput(wl_registry* reg, uint32_t name, uint32_t version);
    void ensureGammaControl(OutputHandle& out);
    void applyAllOutputs();
    void applyToOutput(OutputHandle& out);
    void refreshState();

    WlSharedContext* wlCtx_ = nullptr;
    zwlr_gamma_control_manager_v1* gammaMgr_ = nullptr;
    uint32_t gammaMgrGlobal_ = 0;
    std::unordered_map<uint32_t, std::unique_ptr<OutputHandle>> outputs_;
    mutable std::shared_mutex stateMu_;
    GammaState state_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::wayland
