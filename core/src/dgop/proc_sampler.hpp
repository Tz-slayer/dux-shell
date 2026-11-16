#pragma once

#include "dgop/low_prio_worker.hpp"
#include "dgop/system_monitors.hpp"
#include "ipc/ipc_router.hpp"
#include "ipc/json_codec.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dms::dgop {

struct CpuTickSnapshot {
    uint64_t total = 0;
    uint64_t idle = 0;
};

struct ProcStatSnapshot {
    CpuTickSnapshot aggregate;
    std::vector<CpuTickSnapshot> perCore;
};

struct CpuSample {
    double usage = 0.0;
    double frequency = 0.0;
    double temperature = 0.0;
    int count = 0;
    std::string model;
    std::vector<double> coreUsage;
    std::string cursor;
};

struct MemorySample {
    uint64_t totalKb = 0;
    uint64_t availableKb = 0;
    uint64_t freeKb = 0;
    uint64_t usedKb = 0;
    double usedPercent = 0.0;
    uint64_t swapTotalKb = 0;
    uint64_t swapFreeKb = 0;
};

/// Zero-subprocess /proc system sampler with stack-buffered POSIX reads and delta CPU calculation.
class ProcSampler {
public:
    explicit ProcSampler(std::string procRoot = "/proc");

    /// Parses /proc/stat text without heap-heavy stream allocations.
    static std::optional<ProcStatSnapshot> parseProcStat(std::string_view text);

    /// Parses /proc/meminfo text into kilobyte fields expected by DgopService.qml.
    static std::optional<MemorySample> parseProcMeminfo(std::string_view text);

    /// Parses CPU usage percentages between two snapshots (`prev` and `curr`).
    static double computeUsagePercent(const CpuTickSnapshot& prev, const CpuTickSnapshot& curr) noexcept;

    /// Parses a serialized cpuCursor (`"total:idle"`) back into a CpuTickSnapshot.
    static std::optional<CpuTickSnapshot> parseCursor(std::string_view cursor) noexcept;
    static std::string formatCursor(const CpuTickSnapshot& snap);

    CpuSample sampleCpu(std::string_view cursor = {});
    std::optional<MemorySample> sampleMemory() const;

    void registerRoutes(ipc::IpcRouter& router, LowPrioWorker& worker);

private:
    static bool readSmallFile(const std::string& path, char* buf, size_t cap, size_t& outLen) noexcept;
    void probeStaticCpuInfo();

    std::string procRoot_;
    SystemMonitors monitors_;
    std::mutex cpuMu_;
    std::optional<ProcStatSnapshot> lastStat_;
    std::string cachedCpuModel_;
    int cachedCoreCount_ = 0;
};

}  // namespace dms::dgop
