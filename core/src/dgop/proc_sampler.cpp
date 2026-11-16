#include "dgop/proc_sampler.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>

namespace dms::dgop {

namespace {

bool parseU64Token(std::string_view& line, uint64_t& out) noexcept {
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
        line.remove_prefix(1);
    }
    if (line.empty()) {
        return false;
    }
    const char* begin = line.data();
    const char* end = begin + line.size();
    auto [ptr, ec] = std::from_chars(begin, end, out);
    if (ec != std::errc{}) {
        return false;
    }
    line.remove_prefix(static_cast<size_t>(ptr - begin));
    return true;
}

std::optional<CpuTickSnapshot> parseCpuLine(std::string_view line) noexcept {
    const size_t firstSpace = line.find(' ');
    if (firstSpace == std::string_view::npos) {
        return std::nullopt;
    }
    line.remove_prefix(firstSpace + 1);

    uint64_t total = 0;
    uint64_t idle = 0;
    uint64_t val = 0;
    int col = 0;
    while (parseU64Token(line, val)) {
        total += val;
        // Columns 3 (idle) and 4 (iowait) represent non-busy CPU time in /proc/stat.
        if (col == 3 || col == 4) {
            idle += val;
        }
        ++col;
    }
    if (col < 4) {
        return std::nullopt;
    }
    return CpuTickSnapshot{total, idle};
}

}  // namespace

ProcSampler::ProcSampler(std::string procRoot)
    : procRoot_(std::move(procRoot)), monitors_(procRoot_) {
    probeStaticCpuInfo();
}

bool ProcSampler::readSmallFile(const std::string& path, char* buf, size_t cap, size_t& outLen) noexcept {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }

    size_t total = 0;
    while (total < cap) {
        const ssize_t n = ::read(fd, buf + total, cap - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return false;
        }
        if (n == 0) {
            break;
        }
        total += static_cast<size_t>(n);
    }
    ::close(fd);
    outLen = total;
    return true;
}

std::optional<ProcStatSnapshot> ProcSampler::parseProcStat(std::string_view text) {
    ProcStatSnapshot snap;
    bool hasAgg = false;

    while (!text.empty()) {
        const size_t nl = text.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
        text = (nl == std::string_view::npos) ? std::string_view{} : text.substr(nl + 1);

        if (!line.starts_with("cpu")) {
            if (hasAgg) {
                break;  // cpu lines are always contiguous at the top of /proc/stat.
            }
            continue;
        }

        if (line.size() >= 4 && line[3] == ' ') {
            if (auto agg = parseCpuLine(line)) {
                snap.aggregate = *agg;
                hasAgg = true;
            }
        } else if (line.size() >= 4 && line[3] >= '0' && line[3] <= '9') {
            if (auto core = parseCpuLine(line)) {
                snap.perCore.push_back(*core);
            }
        }
    }

    if (!hasAgg) {
        return std::nullopt;
    }
    return snap;
}

std::optional<MemorySample> ProcSampler::parseProcMeminfo(std::string_view text) {
    MemorySample mem;
    bool hasTotal = false;
    bool hasAvail = false;

    while (!text.empty()) {
        const size_t nl = text.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
        text = (nl == std::string_view::npos) ? std::string_view{} : text.substr(nl + 1);

        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        const std::string_view key = line.substr(0, colon);
        std::string_view rest = line.substr(colon + 1);
        uint64_t value = 0;
        if (!parseU64Token(rest, value)) {
            continue;
        }

        if (key == "MemTotal") {
            mem.totalKb = value;
            hasTotal = true;
        } else if (key == "MemFree") {
            mem.freeKb = value;
        } else if (key == "MemAvailable") {
            mem.availableKb = value;
            hasAvail = true;
        } else if (key == "SwapTotal") {
            mem.swapTotalKb = value;
        } else if (key == "SwapFree") {
            mem.swapFreeKb = value;
        }
    }

    if (!hasTotal) {
        return std::nullopt;
    }
    if (!hasAvail) {
        mem.availableKb = mem.freeKb;
    }
    mem.usedKb = (mem.totalKb > mem.availableKb) ? (mem.totalKb - mem.availableKb) : 0;
    if (mem.totalKb > 0) {
        mem.usedPercent = (static_cast<double>(mem.usedKb) / static_cast<double>(mem.totalKb)) * 100.0;
    }
    return mem;
}

double ProcSampler::computeUsagePercent(const CpuTickSnapshot& prev, const CpuTickSnapshot& curr) noexcept {
    if (curr.total <= prev.total || curr.idle < prev.idle) {
        return 0.0;
    }
    const uint64_t totalDelta = curr.total - prev.total;
    const uint64_t idleDelta = curr.idle - prev.idle;
    if (totalDelta == 0 || idleDelta >= totalDelta) {
        return 0.0;
    }
    const double busy = static_cast<double>(totalDelta - idleDelta);
    return std::clamp((busy / static_cast<double>(totalDelta)) * 100.0, 0.0, 100.0);
}

std::optional<CpuTickSnapshot> ProcSampler::parseCursor(std::string_view cursor) noexcept {
    const size_t colon = cursor.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    CpuTickSnapshot snap;
    auto [p1, e1] = std::from_chars(cursor.data(), cursor.data() + colon, snap.total);
    if (e1 != std::errc{} || p1 != cursor.data() + colon) {
        return std::nullopt;
    }
    const char* s2 = cursor.data() + colon + 1;
    const char* e2Ptr = cursor.data() + cursor.size();
    auto [p2, e2] = std::from_chars(s2, e2Ptr, snap.idle);
    if (e2 != std::errc{} || p2 != e2Ptr) {
        return std::nullopt;
    }
    return snap;
}

std::string ProcSampler::formatCursor(const CpuTickSnapshot& snap) {
    return std::to_string(snap.total) + ":" + std::to_string(snap.idle);
}

void ProcSampler::probeStaticCpuInfo() {
    std::array<char, 65536> buf{};
    size_t len = 0;
    if (!readSmallFile(procRoot_ + "/cpuinfo", buf.data(), buf.size(), len)) {
        return;
    }
    std::string_view text(buf.data(), len);
    int cores = 0;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
        text = (nl == std::string_view::npos) ? std::string_view{} : text.substr(nl + 1);

        if (line.starts_with("processor")) {
            ++cores;
        } else if (cachedCpuModel_.empty() && line.starts_with("model name")) {
            const size_t colon = line.find(':');
            if (colon != std::string_view::npos) {
                std::string_view val = line.substr(colon + 1);
                while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) {
                    val.remove_prefix(1);
                }
                cachedCpuModel_.assign(val);
            }
        }
    }
    cachedCoreCount_ = std::max(cores, 1);
}

CpuSample ProcSampler::sampleCpu(std::string_view cursor) {
    CpuSample sample;
    sample.model = cachedCpuModel_;
    sample.count = cachedCoreCount_;
    sample.frequency = monitors_.readCpuFreqMhz();
    sample.temperature = monitors_.readCpuTempCelsius();

    std::array<char, 16384> buf{};
    size_t len = 0;
    if (!readSmallFile(procRoot_ + "/stat", buf.data(), buf.size(), len)) {
        return sample;
    }

    auto curr = parseProcStat(std::string_view(buf.data(), len));
    if (!curr.has_value()) {
        return sample;
    }

    if (!curr->perCore.empty()) {
        sample.count = static_cast<int>(curr->perCore.size());
    }
    sample.cursor = formatCursor(curr->aggregate);

    std::lock_guard lock(cpuMu_);
    if (auto cursorSnap = parseCursor(cursor)) {
        sample.usage = computeUsagePercent(*cursorSnap, curr->aggregate);
    } else if (lastStat_.has_value()) {
        sample.usage = computeUsagePercent(lastStat_->aggregate, curr->aggregate);
    }

    if (lastStat_.has_value() && lastStat_->perCore.size() == curr->perCore.size()) {
        sample.coreUsage.reserve(curr->perCore.size());
        for (size_t i = 0; i < curr->perCore.size(); ++i) {
            sample.coreUsage.push_back(computeUsagePercent(lastStat_->perCore[i], curr->perCore[i]));
        }
    } else {
        sample.coreUsage.assign(curr->perCore.size(), 0.0);
    }

    lastStat_ = std::move(*curr);
    return sample;
}

std::optional<MemorySample> ProcSampler::sampleMemory() const {
    std::array<char, 8192> buf{};
    size_t len = 0;
    if (!readSmallFile(procRoot_ + "/meminfo", buf.data(), buf.size(), len)) {
        return std::nullopt;
    }
    return parseProcMeminfo(std::string_view(buf.data(), len));
}

void ProcSampler::registerRoutes(ipc::IpcRouter& router, LowPrioWorker& worker) {
    router.handle("dgop.modules", [](ipc::ConnWriter& conn, const ipc::Request& req) {
        conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            yyjson_mut_val* arr = doc.newArr();
            for (const char* m :
                 {"cpu", "memory", "network", "disk", "diskmounts", "processes", "system", "gpu", "hardware"}) {
                doc.arrAddStr(arr, m);
            }
            doc.addVal(obj, "available", arr);
            return obj;
        });
    });

    router.handle("dgop.hardware", [this, &worker](ipc::ConnWriter& conn, const ipc::Request& req) {
        const HardwareInfoSample hw = worker.runSync([&]() { return monitors_.sampleHardware(); });
        conn.respondWith(req.id, [&hw](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            SystemMonitors::serializeHardware(doc, obj, hw);
            return obj;
        });
    });

    router.handle("dgop.gpu", [this, &worker](ipc::ConnWriter& conn, const ipc::Request& req) {
        const auto gpus = worker.runSync([&]() { return monitors_.sampleGpus({}); });
        conn.respondWith(req.id, [&gpus](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            SystemMonitors::serializeGpus(doc, obj, gpus);
            return obj;
        });
    });

    router.handle("dgop.process", [this, &worker](ipc::ConnWriter& conn, const ipc::Request& req) {
        const auto pidOpt = ipc::json::getInt(req.params, "pid");
        if (!pidOpt.has_value() || *pidOpt <= 0) {
            conn.respondError(req.id, "pid is required");
            return;
        }
        const int32_t pid = static_cast<int32_t>(*pidOpt);
        const auto detail = worker.runSync([&]() {
            const auto mem = sampleMemory();
            return monitors_.sampleSingleProcess(pid, mem.has_value() ? mem->totalKb : 0);
        });
        if (!detail.has_value()) {
            conn.respondError(req.id, "process not found");
            return;
        }
        conn.respondWith(req.id, [&detail](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            SystemMonitors::serializeProcess(doc, obj, *detail);
            return obj;
        });
    });

    router.handle("dgop.meta", [this, &worker](ipc::ConnWriter& conn, const ipc::Request& req) {
        bool wantCpu = false;
        bool wantMem = false;
        bool wantNet = false;
        bool wantDisk = false;
        bool wantDiskMounts = false;
        bool wantSystem = false;
        bool wantProcesses = false;
        bool wantGpu = false;
        bool wantHardware = false;
        std::string cpuCursor;
        std::string procCursor;
        std::string sortBy = "cpu";
        int procLimit = 100;
        bool enableCpu = true;
        std::vector<std::string> gpuPciIds;

        if (req.params != nullptr && yyjson_is_obj(req.params)) {
            if (auto c = ipc::json::getStr(req.params, "cpuCursor")) {
                cpuCursor.assign(*c);
            }
            if (auto pc = ipc::json::getStr(req.params, "procCursor")) {
                procCursor.assign(*pc);
            }
            if (auto s = ipc::json::getStr(req.params, "sort")) {
                sortBy.assign(*s);
            }
            if (auto l = ipc::json::getInt(req.params, "limit")) {
                procLimit = static_cast<int>(*l);
            }
            if (ipc::json::getBool(req.params, "noCpu").value_or(false)) {
                enableCpu = false;
            }
            yyjson_val* mods = yyjson_obj_get(req.params, "modules");
            if (mods != nullptr && yyjson_is_arr(mods)) {
                size_t idx = 0;
                size_t max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(mods, idx, max, item) {
                    if (!yyjson_is_str(item)) {
                        continue;
                    }
                    const std::string_view m(yyjson_get_str(item), yyjson_get_len(item));
                    const bool all = (m == "all");
                    wantCpu = wantCpu || all || m == "cpu";
                    wantMem = wantMem || all || m == "memory";
                    wantNet = wantNet || all || m == "network";
                    wantDisk = wantDisk || all || m == "disk";
                    wantDiskMounts = wantDiskMounts || all || m == "diskmounts";
                    wantSystem = wantSystem || all || m == "system";
                    wantProcesses = wantProcesses || all || m == "processes";
                    wantGpu = wantGpu || all || m == "gpu";
                    wantHardware = wantHardware || all || m == "hardware";
                }
            }
        }

        if (!wantCpu && !wantMem && !wantNet && !wantDisk && !wantDiskMounts && !wantSystem && !wantProcesses &&
            !wantGpu && !wantHardware) {
            conn.respondError(req.id, "modules is required");
            return;
        }

        struct MetaResult {
            std::optional<CpuSample> cpu;
            std::optional<MemorySample> mem;
            std::vector<NetIfaceSample> network;
            std::vector<DiskStatSample> disk;
            std::vector<DiskMountSample> diskMounts;
            std::optional<SystemInfoSample> system;
            std::optional<HardwareInfoSample> hardware;
            std::vector<GpuSample> gpus;
            std::vector<ProcessSample> processes;
            std::string nextProcCursor;
        };

        MetaResult res = worker.runSync([&]() {
            MetaResult r;
            if (wantCpu) {
                r.cpu = sampleCpu(cpuCursor);
            }
            if (wantMem || wantProcesses) {
                r.mem = sampleMemory();
            }
            if (wantNet) {
                r.network = monitors_.sampleNetwork();
            }
            if (wantDisk) {
                r.disk = monitors_.sampleDisk();
            }
            if (wantDiskMounts) {
                r.diskMounts = monitors_.sampleDiskMounts();
            }
            if (wantSystem) {
                r.system = monitors_.sampleSystem();
            }
            if (wantHardware) {
                r.hardware = monitors_.sampleHardware();
            }
            if (wantGpu) {
                r.gpus = monitors_.sampleGpus(gpuPciIds);
            }
            if (wantProcesses) {
                const uint64_t totalMem = r.mem.has_value() ? r.mem->totalKb : 0;
                r.processes = monitors_.sampleProcesses(
                    totalMem, sortBy, procLimit, enableCpu, procCursor, r.nextProcCursor);
            }
            return r;
        });

        conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            if (res.cpu.has_value()) {
                const auto& c = *res.cpu;
                yyjson_mut_val* cpuObj = doc.newObj();
                doc.addDouble(cpuObj, "usage", c.usage);
                doc.addDouble(cpuObj, "frequency", c.frequency);
                doc.addDouble(cpuObj, "temperature", c.temperature);
                doc.addInt(cpuObj, "count", c.count);
                doc.addStr(cpuObj, "model", c.model);
                doc.addStr(cpuObj, "cursor", c.cursor);
                yyjson_mut_val* cores = doc.newArr();
                for (double u : c.coreUsage) {
                    yyjson_mut_arr_add_real(doc.raw(), cores, u);
                }
                doc.addVal(cpuObj, "coreUsage", cores);
                doc.addVal(obj, "cpu", cpuObj);
            }
            if (wantMem && res.mem.has_value()) {
                const auto& m = *res.mem;
                yyjson_mut_val* memObj = doc.newObj();
                doc.addUInt(memObj, "total", m.totalKb);
                doc.addUInt(memObj, "available", m.availableKb);
                doc.addUInt(memObj, "free", m.freeKb);
                doc.addUInt(memObj, "used", m.usedKb);
                doc.addDouble(memObj, "usedPercent", m.usedPercent);
                doc.addUInt(memObj, "swaptotal", m.swapTotalKb);
                doc.addUInt(memObj, "swapfree", m.swapFreeKb);
                doc.addVal(obj, "memory", memObj);
            }
            if (wantNet) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& n : res.network) {
                    yyjson_mut_val* no = doc.newObj();
                    doc.addStr(no, "interface", n.interface);
                    doc.addUInt(no, "rx", n.rx);
                    doc.addUInt(no, "tx", n.tx);
                    doc.arrAddVal(arr, no);
                }
                doc.addVal(obj, "network", arr);
            }
            if (wantDisk) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& d : res.disk) {
                    yyjson_mut_val* dio = doc.newObj();
                    doc.addStr(dio, "device", d.device);
                    doc.addUInt(dio, "read", d.read);
                    doc.addUInt(dio, "write", d.write);
                    doc.arrAddVal(arr, dio);
                }
                doc.addVal(obj, "disk", arr);
            }
            if (wantDiskMounts) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& m : res.diskMounts) {
                    yyjson_mut_val* mo = doc.newObj();
                    doc.addStr(mo, "device", m.device);
                    doc.addStr(mo, "mount", m.mount);
                    doc.addStr(mo, "mountpoint", m.mount);
                    doc.addStr(mo, "fstype", m.fstype);
                    doc.addStr(mo, "size", m.size);
                    doc.addStr(mo, "used", m.used);
                    doc.addStr(mo, "avail", m.avail);
                    doc.addStr(mo, "percent", m.percent);
                    doc.addUInt(mo, "totalBytes", m.totalBytes);
                    doc.addUInt(mo, "usedBytes", m.usedBytes);
                    doc.addUInt(mo, "availBytes", m.availBytes);
                    doc.arrAddVal(arr, mo);
                }
                doc.addVal(obj, "diskmounts", arr);
            }
            if (wantSystem && res.system.has_value()) {
                yyjson_mut_val* so = doc.newObj();
                doc.addStr(so, "boottime", res.system->boottime);
                doc.addStr(so, "loadavg", res.system->loadavg);
                doc.addInt(so, "processes", res.system->processes);
                doc.addInt(so, "threads", res.system->threads);
                doc.addInt(so, "openFiles", res.system->openFiles);
                doc.addVal(obj, "system", so);
            }
            if (wantHardware && res.hardware.has_value()) {
                yyjson_mut_val* hwo = doc.newObj();
                SystemMonitors::serializeHardware(doc, hwo, *res.hardware);
                doc.addVal(obj, "hardware", hwo);
            }
            if (wantGpu) {
                yyjson_mut_val* go = doc.newObj();
                SystemMonitors::serializeGpus(doc, go, res.gpus);
                doc.addVal(obj, "gpu", go);
            }
            if (wantProcesses) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& p : res.processes) {
                    yyjson_mut_val* po = doc.newObj();
                    SystemMonitors::serializeProcess(doc, po, p);
                    doc.arrAddVal(arr, po);
                }
                doc.addVal(obj, "processes", arr);
                doc.addStr(obj, "cursor", res.nextProcCursor);
            }
            return obj;
        });
    });
}

}  // namespace dms::dgop
