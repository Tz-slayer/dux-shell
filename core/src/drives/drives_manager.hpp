#pragma once

#include "ipc/ipc_server.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dms::drives {

struct QueueInfo {
    std::string scheduler;
    int logicalBlock = 0;
    int physicalBlock = 0;
    std::string writeCache;
    bool trim = false;
    int depth = 0;
};

struct Partition {
    std::string device;
    uint32_t number = 0;
    uint64_t size = 0;
    std::string fsType;
    std::string label;
    std::string mountPoint;
    bool encrypted = false;
    std::string encryption;
    bool swap = false;
};

struct Drive {
    std::string id;
    std::string model;
    std::string serial;
    std::string firmware;
    uint64_t size = 0;
    std::string kind;
    std::string device;
    std::string name;
    bool removable = false;
    std::string connectionBus;
    int32_t rotationRate = 0;
    bool asleep = false;
    std::optional<double> temperature;
    std::string health;
    std::string wwn;
    std::optional<QueueInfo> queue;
    std::vector<Partition> partitions;
};

struct ListResult {
    std::vector<Drive> drives;
    std::string smartctl;
    std::string installCommand;
};

/// Discovers physical drives and queue/mount metadata from /sys/block, /proc/self/mountinfo, and UDisks2.
class DrivesManager {
public:
    DrivesManager(std::string sysBlockRoot = "/sys/block", std::string mountInfoPath = "/proc/self/mountinfo");

    [[nodiscard]] ListResult list() const;
    void registerIpc(ipc::IpcServer& server);

    static std::string activeScheduler(std::string_view raw) noexcept;
    static std::optional<QueueInfo> readQueueInfo(const std::string& blockDir);

private:
    std::string sysBlockRoot_;
    std::string mountInfoPath_;
};

}  // namespace dms::drives
