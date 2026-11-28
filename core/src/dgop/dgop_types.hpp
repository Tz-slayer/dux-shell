#pragma once

#include <cstdint>
#include <optional>
#include <string>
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

struct CpuCacheInfo {
    uint64_t l1d = 0;
    uint64_t l1i = 0;
    uint64_t l2 = 0;
    uint64_t l3 = 0;
};

struct CpuSample {
    double usage = 0.0;
    double frequency = 0.0;
    double temperature = 0.0;
    int count = 0;
    int physicalCores = 0;
    int sockets = 0;
    double baseFrequency = 0.0;
    double maxFrequency = 0.0;
    std::string governor;
    std::string virtualization;
    std::string model;
    std::vector<double> coreUsage;
    std::vector<double> coreFrequencies;
    CpuCacheInfo cache;
    std::string cursor;
};

struct SwapDeviceSample {
    std::string name;
    std::string kind;
    uint64_t used = 0;
    uint64_t size = 0;
};

struct MemorySample {
    uint64_t totalKb = 0;
    uint64_t availableKb = 0;
    uint64_t freeKb = 0;
    uint64_t usedKb = 0;
    double usedPercent = 0.0;
    uint64_t swapTotalKb = 0;
    uint64_t swapFreeKb = 0;
    uint64_t cachedKb = 0;
    uint64_t buffersKb = 0;
    uint64_t sharedKb = 0;
    uint64_t committedKb = 0;
    uint64_t commitLimitKb = 0;
    uint64_t zramOrigKb = 0;
    uint64_t zramComprKb = 0;
    std::vector<SwapDeviceSample> swapDevices;
};

struct MemoryModuleInfo {
    uint64_t sizeKb = 0;
    std::string type;
    int speedMt = 0;
    int configuredSpeedMt = 0;
    std::string formFactor;
    std::string locator;
};

struct MemoryModulesSample {
    int slotCount = 0;
    std::vector<MemoryModuleInfo> modules;
};

struct SensorSample {
    std::string chip;
    std::string device;
    std::string label;
    std::string kind;  // "temperature" | "fan" | "power"
    double value = 0.0;
    std::optional<double> max;
    std::optional<double> critical;
};

struct NetIfaceSample {
    std::string interface;
    uint64_t rx = 0;
    uint64_t tx = 0;
};

struct NetRateSample {
    std::string interface;
    double rxRate = 0.0;
    double txRate = 0.0;
    uint64_t rxTotal = 0;
    uint64_t txTotal = 0;
    int mtu = 0;
    int speed = 0;
    std::string duplex;
    std::string linkType;
    std::string driver;
    std::vector<std::string> ipv4;
    std::vector<std::string> ipv6;
};

struct NetRateResponse {
    std::vector<NetRateSample> interfaces;
    std::string cursor;
};

struct DiskStatSample {
    std::string device;
    uint64_t read = 0;   // 512-byte sectors read
    uint64_t write = 0;  // 512-byte sectors written
    uint64_t rComp = 0;
    uint64_t wComp = 0;
    uint64_t ioMs = 0;
    uint64_t weightedMs = 0;
};

struct DiskRateSample {
    std::string device;
    double readRate = 0.0;
    double writeRate = 0.0;
    uint64_t readTotal = 0;
    uint64_t writeTotal = 0;
    std::optional<double> busy;
    std::optional<double> responseTime;
};

struct DiskRateResponse {
    std::vector<DiskRateSample> disks;
    std::string cursor;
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
    std::string biosDate;
};

struct GpuSample {
    std::string pciId;
    std::string busId;
    std::string vendor;
    std::string name;
    std::string displayName;
    std::string fullName;
    std::string driver;
    std::string state = "active";
    std::optional<double> usage;
    std::optional<double> temperature;
    std::optional<double> hotspot;
    std::optional<uint64_t> memoryUsed;   // KB
    std::optional<uint64_t> memoryTotal;  // KB
    std::optional<uint64_t> gttUsed;      // KB
    std::optional<uint64_t> gttTotal;     // KB
    std::optional<double> memoryBusy;
    std::optional<double> coreClock;
    std::optional<double> coreClockMax;
    std::optional<double> memoryClock;
    std::optional<double> memoryClockMax;
    std::optional<double> power;
    std::optional<double> powerLimit;
    std::optional<int> fanRpm;
    std::optional<double> fanPercent;
    std::optional<double> encoderUsage;
    std::optional<double> decoderUsage;
};

struct ProcessRemote {
    std::string remote;
    std::string protocol;
    bool local = false;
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

    std::optional<double> gpu;
    std::optional<double> gpuVideo;
    std::optional<uint64_t> vramKb;
    std::optional<uint64_t> gpuGttKb;
    bool gpuUnmonitored = true;

    std::optional<double> diskRead;
    std::optional<double> diskWrite;
    uint64_t rawIoRead = 0;
    uint64_t rawIoWrite = 0;
    bool hasRawIo = false;

    std::optional<int> connections;
    std::optional<int> localConnections;
    std::vector<ProcessRemote> remotes;
    std::optional<double> netRx;
    std::optional<double> netTx;
    bool netPartial = false;
    uint64_t rawNetRx = 0;
    uint64_t rawNetTx = 0;
    bool hasRawNet = false;

    uint64_t rawGpuNs = 0;
    uint64_t rawGpuVideoNs = 0;
    bool hasRawGpu = false;

    std::vector<ProcessSample> children;
};

struct ProcessListenEntry {
    std::string protocol;
    std::string address;
    uint16_t port = 0;
};

struct ProcessSandbox {
    std::string kind;
    std::string id;
};

struct ProcessPrivileges {
    bool setuid = false;
    std::vector<std::string> capabilities;
};

struct ProcessDetailSample {
    std::optional<uint32_t> uid;
    std::optional<uint32_t> gid;
    std::string group;
    std::optional<int> openFiles;
    std::optional<uint64_t> readTotal;
    std::optional<uint64_t> writeTotal;
    std::optional<double> userTime;
    std::optional<double> systemTime;
    std::optional<int> lastCpu;
    std::string affinity;
    std::string policy;
    std::optional<int> priority;
    std::string ioClass;
    std::optional<int> ioLevel;
    std::optional<uint64_t> voluntarySwitches;
    std::optional<uint64_t> involuntarySwitches;
    std::optional<uint64_t> rssKb;
    std::optional<uint64_t> rssAnonKb;
    std::optional<uint64_t> rssFileKb;
    std::optional<uint64_t> rssShmemKb;
    std::optional<uint64_t> peakKb;
    std::optional<uint64_t> virtualKb;
    std::optional<uint64_t> swapKb;
    std::optional<uint64_t> minorFaults;
    std::optional<uint64_t> majorFaults;
    std::optional<int> oomScore;
    std::optional<int> oomScoreAdj;
    std::string tty;
    std::optional<uint64_t> session;
    std::string cwd;
    std::string cgroup;
    std::string unit;
    bool terminal = false;
    std::optional<ProcessPrivileges> privileges;
    std::optional<ProcessSandbox> sandbox;
    std::vector<ProcessListenEntry> listening;
};

struct ProcessSampleOptions {
    uint64_t totalMemKb = 0;
    std::string_view sortBy = "cpu";
    int limit = 100;
    bool enableCpu = true;
    bool mergeChildren = true;
    bool wantIo = false;
    bool wantNet = false;
    bool wantGpu = false;
    bool wantMembers = true;
    std::vector<std::string> gpuPciIds;
};

}  // namespace dms::dgop
