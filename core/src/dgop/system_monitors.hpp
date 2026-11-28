#pragma once

#include "dgop/dgop_types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace dms::dgop {

/// Reads system, hardware, memory, sensor, network, disk, mount, and GPU telemetry from /proc and /sys.
class SystemMonitors {
public:
    explicit SystemMonitors(std::string procRoot = "/proc", std::string sysRoot = "/sys");

    [[nodiscard]] static std::vector<NetIfaceSample> parseProcNetDev(std::string_view text);
    [[nodiscard]] static std::vector<DiskStatSample> parseProcDiskstats(std::string_view text);
    [[nodiscard]] static MemoryModulesSample parseDmiMemoryTables(const std::string& dmiEntriesRoot);
    [[nodiscard]] static std::string formatSizeHuman(uint64_t bytes);

    void enrichCpuSample(CpuSample& sample, const std::vector<SensorSample>* cachedSensors = nullptr) const;
    void enrichMemorySample(MemorySample& sample, std::string_view meminfoText) const;

    [[nodiscard]] MemoryModulesSample sampleMemoryModules() const;
    [[nodiscard]] std::vector<SensorSample> sampleSensors() const;
    [[nodiscard]] std::vector<NetIfaceSample> sampleNetwork() const;
    [[nodiscard]] NetRateResponse sampleNetRates(std::string_view cursorIn, bool allInterfaces) const;
    [[nodiscard]] std::vector<DiskStatSample> sampleDisk() const;
    [[nodiscard]] DiskRateResponse sampleDiskRates(std::string_view cursorIn) const;
    [[nodiscard]] std::vector<DiskMountSample> sampleDiskMounts() const;
    [[nodiscard]] SystemInfoSample sampleSystem() const;
    [[nodiscard]] HardwareInfoSample sampleHardware() const;
    [[nodiscard]] std::vector<GpuSample> sampleGpus(const std::vector<std::string>& pciIds,
                                                    const std::vector<SensorSample>* cachedSensors = nullptr) const;

    [[nodiscard]] double readCpuFreqMhz() const;
    [[nodiscard]] double readCpuTempCelsius(const std::vector<SensorSample>* cachedSensors = nullptr) const;
    [[nodiscard]] uint64_t readBootTimeEpoch() const;

private:
    std::string procRoot_;
    std::string sysRoot_;
};

}  // namespace dms::dgop
