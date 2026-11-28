#pragma once

#include "dgop/dgop_types.hpp"
#include "dgop/low_prio_worker.hpp"
#include "dgop/process_collector.hpp"
#include "dgop/system_monitors.hpp"
#include "ipc/ipc_router.hpp"
#include "ipc/json_codec.hpp"

#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace dms::dgop {

/// Coordinates dgop telemetry collection, stateless cursor deltas, and IPC method dispatch.
class ProcSampler {
public:
    explicit ProcSampler(std::string procRoot = "/proc", std::string sysRoot = "/sys");

    [[nodiscard]] static std::optional<ProcStatSnapshot> parseProcStat(std::string_view text);
    [[nodiscard]] static std::optional<MemorySample> parseProcMeminfo(std::string_view text);
    [[nodiscard]] static double computeUsagePercent(
        const CpuTickSnapshot& prev, const CpuTickSnapshot& curr) noexcept;
    [[nodiscard]] static std::optional<CpuTickSnapshot> parseCursor(std::string_view cursor) noexcept;
    [[nodiscard]] static std::string formatCursor(const CpuTickSnapshot& snap);
    [[nodiscard]] static std::optional<ProcStatSnapshot> parseFullCursor(std::string_view cursor);
    [[nodiscard]] static std::string formatFullCursor(const ProcStatSnapshot& snap);

    [[nodiscard]] CpuSample sampleCpu(
        std::string_view cursor = {}, const std::vector<SensorSample>* cachedSensors = nullptr);
    [[nodiscard]] std::optional<MemorySample> sampleMemory() const;

    [[nodiscard]] SystemMonitors& monitors() noexcept { return monitors_; }
    [[nodiscard]] ProcessCollector& collector() noexcept { return collector_; }

    /// Synchronously executes a `dgop.*` method and populates `resultOut` (or `errorOut`).
    bool dispatchMethod(
        std::string_view method,
        yyjson_val* params,
        LowPrioWorker* worker,
        ipc::JsonMutDoc& doc,
        yyjson_mut_val*& resultOut,
        std::string& errorOut);

    void registerRoutes(ipc::IpcRouter& router, LowPrioWorker& worker);

private:
    std::string procRoot_;
    SystemMonitors monitors_;
    ProcessCollector collector_;
    std::mutex mu_;
    std::optional<ProcStatSnapshot> lastStat_;
};

}  // namespace dms::dgop
