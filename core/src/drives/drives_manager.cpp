#include "drives/drives_manager.hpp"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QStandardPaths>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace dms::drives {

namespace {

std::string readTrimmed(const fs::path& p) {
    std::ifstream in(p);
    if (!in.is_open()) {
        return {};
    }
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
        line.pop_back();
    }
    size_t start = 0;
    while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) {
        ++start;
    }
    return line.substr(start);
}

std::optional<uint64_t> readU64(const fs::path& p) {
    const std::string s = readTrimmed(p);
    if (s.empty()) {
        return std::nullopt;
    }
    uint64_t v = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return v;
}

bool isVirtualBlock(std::string_view name) noexcept {
    return name.starts_with("loop") || name.starts_with("ram") || name.starts_with("zram") ||
           name.starts_with("dm-") || name.starts_with("md") || name.starts_with("sr");
}

std::unordered_map<std::string, std::string> readMountsByDevice(const std::string& mountInfoPath) {
    std::unordered_map<std::string, std::string> mounts;
    std::ifstream in(mountInfoPath);
    std::string line;
    while (std::getline(in, line)) {
        const size_t sep = line.find(" - ");
        if (sep == std::string::npos) {
            continue;
        }
        std::istringstream left(line.substr(0, sep));
        std::string id, parent, majmin, root, mountPoint;
        if (!(left >> id >> parent >> majmin >> root >> mountPoint)) {
            continue;
        }
        std::istringstream right(line.substr(sep + 3));
        std::string fsType, source;
        if (!(right >> fsType >> source)) {
            continue;
        }
        if (source.starts_with("/dev/")) {
            mounts.try_emplace(source, mountPoint);
        }
    }
    return mounts;
}

uint32_t trailingNumber(std::string_view name) noexcept {
    size_t i = name.size();
    while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') {
        --i;
    }
    if (i == name.size()) {
        return 0;
    }
    uint32_t num = 0;
    std::from_chars(name.data() + i, name.data() + name.size(), num);
    return num;
}

}  // namespace

DrivesManager::DrivesManager(std::string sysBlockRoot, std::string mountInfoPath)
    : sysBlockRoot_(std::move(sysBlockRoot)), mountInfoPath_(std::move(mountInfoPath)) {}

std::string DrivesManager::activeScheduler(std::string_view raw) noexcept {
    const size_t open = raw.find('[');
    const size_t close = (open == std::string_view::npos) ? std::string_view::npos : raw.find(']', open + 1);
    if (open != std::string_view::npos && close != std::string_view::npos && close > open + 1) {
        return std::string(raw.substr(open + 1, close - open - 1));
    }
    return std::string(raw);
}

std::optional<QueueInfo> DrivesManager::readQueueInfo(const std::string& blockDir) {
    const fs::path qDir = fs::path(blockDir) / "queue";
    std::error_code ec;
    if (!fs::exists(qDir, ec)) {
        return std::nullopt;
    }
    QueueInfo info;
    const std::string rawSched = readTrimmed(qDir / "scheduler");
    if (!rawSched.empty()) {
        info.scheduler = activeScheduler(rawSched);
    }
    if (auto lb = readU64(qDir / "logical_block_size")) {
        info.logicalBlock = static_cast<int>(*lb);
    }
    if (auto pb = readU64(qDir / "physical_block_size")) {
        info.physicalBlock = static_cast<int>(*pb);
    }
    info.writeCache = readTrimmed(qDir / "write_cache");
    if (auto discard = readU64(qDir / "discard_max_bytes")) {
        info.trim = (*discard > 0);
    }
    if (auto nr = readU64(qDir / "nr_requests")) {
        info.depth = static_cast<int>(*nr);
    }
    return info;
}

ListResult DrivesManager::list() const {
    ListResult res;
    res.smartctl = QStandardPaths::findExecutable(QStringLiteral("smartctl")).toStdString();
    const auto mounts = readMountsByDevice(mountInfoPath_);

    std::error_code ec;
    if (!fs::exists(sysBlockRoot_, ec)) {
        return res;
    }

    for (const auto& entry : fs::directory_iterator(sysBlockRoot_, ec)) {
        if (ec) {
            break;
        }
        const std::string name = entry.path().filename().string();
        if (isVirtualBlock(name)) {
            continue;
        }

        const uint64_t sectors = readU64(entry.path() / "size").value_or(0);
        if (sectors == 0) {
            continue;
        }

        Drive d;
        d.name = name;
        d.device = "/dev/" + name;
        d.id = name;
        d.size = sectors * 512ULL;
        d.model = readTrimmed(entry.path() / "device/model");
        if (d.model.empty()) {
            d.model = name;
        }
        d.serial = readTrimmed(entry.path() / "device/serial");
        d.firmware = readTrimmed(entry.path() / "device/firmware_rev");
        if (d.firmware.empty()) {
            d.firmware = readTrimmed(entry.path() / "device/rev");
        }
        d.removable = (readU64(entry.path() / "removable").value_or(0) != 0);
        d.wwn = readTrimmed(entry.path() / "wwid");

        const uint64_t rotational = readU64(entry.path() / "queue/rotational").value_or(1);
        if (name.starts_with("nvme")) {
            d.kind = "NVMe";
            d.connectionBus = "PCIe";
        } else if (rotational == 0) {
            d.kind = "SSD";
        } else {
            d.kind = "HDD";
        }
        d.queue = readQueueInfo(entry.path().string());

        for (const auto& sub : fs::directory_iterator(entry.path(), ec)) {
            if (ec) {
                break;
            }
            const std::string subName = sub.path().filename().string();
            if (!subName.starts_with(name) || subName == name) {
                continue;
            }
            if (!fs::exists(sub.path() / "partition", ec)) {
                continue;
            }
            Partition part;
            part.device = "/dev/" + subName;
            part.number = readU64(sub.path() / "partition").value_or(trailingNumber(subName));
            part.size = readU64(sub.path() / "size").value_or(0) * 512ULL;
            if (auto mIt = mounts.find(part.device); mIt != mounts.end()) {
                part.mountPoint = mIt->second;
            }
            d.partitions.push_back(std::move(part));
        }

        std::sort(d.partitions.begin(), d.partitions.end(), [](const Partition& a, const Partition& b) {
            return a.number < b.number;
        });
        res.drives.push_back(std::move(d));
    }

    std::sort(res.drives.begin(), res.drives.end(), [](const Drive& a, const Drive& b) {
        return a.name < b.name;
    });
    return res;
}

void DrivesManager::registerIpc(ipc::IpcServer& server) {
    server.addCapability("drives");
    server.router().handlePrefix("drives.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method != "drives.list") {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }
        const ListResult res = list();
        conn.respondWith(req.id, [&res](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            yyjson_mut_val* arr = doc.newArr();
            for (const auto& d : res.drives) {
                yyjson_mut_val* item = doc.newObj();
                doc.addStr(item, "id", d.id);
                doc.addStr(item, "model", d.model);
                if (!d.serial.empty()) {
                    doc.addStr(item, "serial", d.serial);
                }
                if (!d.firmware.empty()) {
                    doc.addStr(item, "firmware", d.firmware);
                }
                doc.addUInt(item, "size", d.size);
                doc.addStr(item, "kind", d.kind);
                doc.addStr(item, "device", d.device);
                doc.addStr(item, "name", d.name);
                doc.addBool(item, "removable", d.removable);
                if (!d.connectionBus.empty()) {
                    doc.addStr(item, "connectionBus", d.connectionBus);
                }
                doc.addBool(item, "asleep", d.asleep);
                if (d.temperature.has_value()) {
                    doc.addDouble(item, "temperature", *d.temperature);
                }
                if (!d.wwn.empty()) {
                    doc.addStr(item, "wwn", d.wwn);
                }
                if (d.queue.has_value()) {
                    yyjson_mut_val* q = doc.newObj();
                    if (!d.queue->scheduler.empty()) {
                        doc.addStr(q, "scheduler", d.queue->scheduler);
                    }
                    if (d.queue->logicalBlock > 0) {
                        doc.addInt(q, "logicalBlock", d.queue->logicalBlock);
                    }
                    if (d.queue->physicalBlock > 0) {
                        doc.addInt(q, "physicalBlock", d.queue->physicalBlock);
                    }
                    if (!d.queue->writeCache.empty()) {
                        doc.addStr(q, "writeCache", d.queue->writeCache);
                    }
                    doc.addBool(q, "trim", d.queue->trim);
                    if (d.queue->depth > 0) {
                        doc.addInt(q, "depth", d.queue->depth);
                    }
                    doc.addVal(item, "queue", q);
                }
                yyjson_mut_val* parts = doc.newArr();
                for (const auto& p : d.partitions) {
                    yyjson_mut_val* po = doc.newObj();
                    doc.addStr(po, "device", p.device);
                    doc.addUInt(po, "number", p.number);
                    doc.addUInt(po, "size", p.size);
                    if (!p.mountPoint.empty()) {
                        doc.addStr(po, "mountPoint", p.mountPoint);
                    }
                    doc.addBool(po, "encrypted", p.encrypted);
                    doc.arrAddVal(parts, po);
                }
                doc.addVal(item, "partitions", parts);
                doc.arrAddVal(arr, item);
            }
            doc.addVal(obj, "drives", arr);
            doc.addStr(obj, "smartctl", res.smartctl);
            doc.addStr(obj, "installCommand", res.installCommand);
            return obj;
        });
    });
}

}  // namespace dms::drives
