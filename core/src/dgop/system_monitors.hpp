#pragma once

#include "ipc/json_codec.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dms::dgop {

struct NetIfaceSample {
    std::string interface;
    uint64_t rx = 0;
    uint64_t tx = 0;
};

struct DiskStatSample {
    std::string device;
    uint64_t read = 0;   // 512-byte sectors read
    uint64_t write = 0;  // 512-byte sectors written
};

struct DiskMountSample {
    std::string device;
    std::string mount;
    std::string fstype;
    std::string size;
    std::string used;
    std::string avail;
    std::string percent;
    uint64_t totalBytes = 0;
    uint64_t usedBytes = 0;
    uint64_t availBytes = 0;
};

struct SystemInfoSample {
    std::string boottime;
    std::string loadavg;
    int processes = 0;
    int threads = 0;
    int64_t openFiles = 0;
};

struct HardwareInfoSample {
    std::string hostname;
    std::string kernel;
    std::string distro;
    std::string arch;
    std::string initSystem;
    std::string motherboard;
    std::string biosVersion;
};

struct GpuSample {
    std::string pciId;
    std::string vendor;
    std::string name;
    std::string displayName;
    std::string fullName;
    std::string driver;
    std::string state = "active";
    double usage = 0.0;
    double temperature = 0.0;
    uint64_t memoryUsed = 0;
    uint64_t memoryTotal = 0;
};

struct ProcessSample {
    int32_t pid = 0;
    int32_t ppid = 0;
    double cpu = 0.0;
    double memoryPercent = 0.0;
    uint64_t memoryKb = 0;
    uint64_t rssKb = 0;
    std::string command;
    std::string fullCommand;
    std::string executablePath;
    std::string username;
    int childCount = 0;
    uint64_t pticks = 0;
    std::string status;
    int threads = 0;
    int nice = 0;
    uint64_t startTime = 0;
};

/// Reads non-CPU/memory Linux /proc & /sys metrics (network, disk, mounts, system, hardware, GPU, processes).
class SystemMonitors {
public:
    explicit SystemMonitors(std::string procRoot = "/proc", std::string sysRoot = "/sys");

    [[nodiscard]] static std::vector<NetIfaceSample> parseProcNetDev(std::string_view text);
    [[nodiscard]] static std::vector<DiskStatSample> parseProcDiskstats(std::string_view text);
    [[nodiscard]] static std::string formatSizeHuman(uint64_t bytes);

    [[nodiscard]] std::vector<NetIfaceSample> sampleNetwork() const;
    [[nodiscard]] std::vector<DiskStatSample> sampleDisk() const;
    [[nodiscard]] std::vector<DiskMountSample> sampleDiskMounts() const;
    [[nodiscard]] SystemInfoSample sampleSystem() const;
    [[nodiscard]] HardwareInfoSample sampleHardware() const;
    [[nodiscard]] std::vector<GpuSample> sampleGpus(const std::vector<std::string>& pciIds) const;
    [[nodiscard]] std::vector<ProcessSample> sampleProcesses(
        uint64_t totalMemKb,
        std::string_view sortBy,
        int limit,
        bool enableCpu,
        std::string_view cursorIn,
        std::string& cursorOut);
    [[nodiscard]] std::optional<ProcessSample> sampleSingleProcess(int32_t pid, uint64_t totalMemKb) const;

    [[nodiscard]] double readCpuFreqMhz() const;
    [[nodiscard]] double readCpuTempCelsius() const;

    static void serializeHardware(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const HardwareInfoSample& hw);
    static void serializeGpus(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const std::vector<GpuSample>& gpus);
    static void serializeProcess(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ProcessSample& p);

private:
    std::string procRoot_;
    std::string sysRoot_;
    std::mutex procMu_;
    std::unordered_map<int32_t, uint64_t> prevProcTicks_;
    uint64_t prevTotalCpuTicks_ = 0;
};

}  // namespace dms::dgop
