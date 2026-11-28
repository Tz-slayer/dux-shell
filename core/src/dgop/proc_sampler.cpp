#include "dgop/proc_sampler.hpp"

#include "dgop/dgop_json.hpp"
#include "dgop/proc_helpers.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace dms::dgop {
namespace {

constexpr std::array<std::string_view, 17> kAvailableModules = {
    "cpu",
    "memory",
    "memory-modules",
    "network",
    "net-rate",
    "disk",
    "disk-rate",
    "diskmounts",
    "processes",
    "process-members",
    "process-io",
    "process-net",
    "process-gpu",
    "system",
    "hardware",
    "sensors",
    "gpu",
};

bool isKnownModule(std::string_view mod) noexcept {
    if (mod == "all") {
        return true;
    }
    return std::find(kAvailableModules.begin(), kAvailableModules.end(), mod) != kAvailableModules.end();
}

template <typename Fn>
void forEachLineView(std::string_view text, Fn&& fn) {
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        const size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            fn(line);
        }
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
}

std::optional<CpuTickSnapshot> parseCpuLine(std::string_view line) noexcept {
    (void)nextWsToken(line);  // Skip "cpu" / "cpuN".

    uint64_t user = 0;
    uint64_t nice = 0;
    uint64_t system = 0;
    uint64_t idle = 0;
    uint64_t iowait = 0;
    uint64_t irq = 0;
    uint64_t softirq = 0;
    uint64_t steal = 0;

    if (!parseNextU64(line, user)) return std::nullopt;
    if (!parseNextU64(line, nice)) return std::nullopt;
    if (!parseNextU64(line, system)) return std::nullopt;
    if (!parseNextU64(line, idle)) return std::nullopt;
    (void)parseNextU64(line, iowait);
    (void)parseNextU64(line, irq);
    (void)parseNextU64(line, softirq);
    (void)parseNextU64(line, steal);

    CpuTickSnapshot snap;
    snap.idle = idle + iowait;
    snap.total = user + nice + system + idle + iowait + irq + softirq + steal;
    return snap;
}

std::vector<std::string> extractStringArray(yyjson_val* params, const char* key) {
    std::vector<std::string> out;
    if (params == nullptr || !yyjson_is_obj(params)) {
        return out;
    }
    yyjson_val* arr = yyjson_obj_get(params, key);
    if (arr == nullptr || !yyjson_is_arr(arr)) {
        return out;
    }
    size_t idx = 0;
    size_t max = 0;
    yyjson_val* val = nullptr;
    yyjson_arr_foreach(arr, idx, max, val) {
        if (val != nullptr && yyjson_is_str(val)) {
            out.emplace_back(yyjson_get_str(val), yyjson_get_len(val));
        }
    }
    return out;
}

template <typename Fn>
auto runWithOptionalWorker(LowPrioWorker* worker, Fn&& fn) -> decltype(fn()) {
    if (worker != nullptr) {
        return worker->runSync(std::forward<Fn>(fn));
    }
    return fn();
}

}  // namespace

ProcSampler::ProcSampler(std::string procRoot, std::string sysRoot)
    : procRoot_(std::move(procRoot)),
      monitors_(procRoot_, std::move(sysRoot)),
      collector_(procRoot_) {}

std::optional<ProcStatSnapshot> ProcSampler::parseProcStat(std::string_view text) {
    ProcStatSnapshot out;
    bool hasAggregate = false;

    forEachLineView(text, [&](std::string_view line) {
        if (!line.starts_with("cpu")) {
            return;
        }
        if (line.size() > 3 && line[3] == ' ') {
            if (auto snap = parseCpuLine(line)) {
                out.aggregate = *snap;
                hasAggregate = true;
            }
            return;
        }
        if (line.size() > 3 && line[3] >= '0' && line[3] <= '9') {
            if (auto snap = parseCpuLine(line)) {
                out.perCore.push_back(*snap);
            }
        }
    });

    if (!hasAggregate) {
        return std::nullopt;
    }
    return out;
}

std::optional<MemorySample> ProcSampler::parseProcMeminfo(std::string_view text) {
    uint64_t total = 0;
    uint64_t freeKb = 0;
    uint64_t available = 0;
    uint64_t buffers = 0;
    uint64_t cached = 0;
    uint64_t sreclaimable = 0;
    uint64_t shmem = 0;
    uint64_t committed = 0;
    uint64_t commitLimit = 0;
    uint64_t swapTotal = 0;
    uint64_t swapFree = 0;
    bool hasTotal = false;
    bool hasAvail = false;

    forEachLineView(text, [&](std::string_view line) {
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            return;
        }
        const std::string_view key = line.substr(0, colon);
        std::string_view rest = line.substr(colon + 1);
        uint64_t val = 0;
        if (!parseNextU64(rest, val)) {
            return;
        }

        if (key == "MemTotal") {
            total = val;
            hasTotal = true;
        } else if (key == "MemFree") {
            freeKb = val;
        } else if (key == "MemAvailable") {
            available = val;
            hasAvail = true;
        } else if (key == "Buffers") {
            buffers = val;
        } else if (key == "Cached") {
            cached = val;
        } else if (key == "SReclaimable") {
            sreclaimable = val;
        } else if (key == "Shmem") {
            shmem = val;
        } else if (key == "Committed_AS") {
            committed = val;
        } else if (key == "CommitLimit") {
            commitLimit = val;
        } else if (key == "SwapTotal") {
            swapTotal = val;
        } else if (key == "SwapFree") {
            swapFree = val;
        }
    });

    if (!hasTotal) {
        return std::nullopt;
    }
    if (!hasAvail) {
        available = freeKb;
    }

    MemorySample mem;
    mem.totalKb = total;
    mem.availableKb = available;
    mem.freeKb = freeKb;
    mem.usedKb = (total > available) ? (total - available) : 0;
    mem.usedPercent = (total > 0) ? (static_cast<double>(mem.usedKb) * 100.0 / static_cast<double>(total)) : 0.0;
    mem.swapTotalKb = swapTotal;
    mem.swapFreeKb = swapFree;
    mem.cachedKb = cached + sreclaimable;
    mem.buffersKb = buffers;
    mem.sharedKb = shmem;
    mem.committedKb = committed;
    mem.commitLimitKb = commitLimit;
    return mem;
}

double ProcSampler::computeUsagePercent(const CpuTickSnapshot& prev, const CpuTickSnapshot& curr) noexcept {
    if (curr.total <= prev.total) {
        return 0.0;
    }
    const uint64_t totalDiff = curr.total - prev.total;
    const uint64_t idleDiff = (curr.idle >= prev.idle) ? (curr.idle - prev.idle) : 0;
    if (totalDiff == 0 || idleDiff >= totalDiff) {
        return 0.0;
    }
    const double pct = static_cast<double>(totalDiff - idleDiff) * 100.0 / static_cast<double>(totalDiff);
    return std::clamp(std::round(pct * 100.0) / 100.0, 0.0, 100.0);
}

std::optional<CpuTickSnapshot> ProcSampler::parseCursor(std::string_view cursor) noexcept {
    const size_t pipe = cursor.find('|');
    const std::string_view agg = (pipe == std::string_view::npos) ? cursor : cursor.substr(0, pipe);
    const size_t colon = agg.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= agg.size()) {
        return std::nullopt;
    }
    CpuTickSnapshot snap;
    if (!parseU64(agg.substr(0, colon), snap.total)) {
        return std::nullopt;
    }
    if (!parseU64(agg.substr(colon + 1), snap.idle)) {
        return std::nullopt;
    }
    return snap;
}

std::string ProcSampler::formatCursor(const CpuTickSnapshot& snap) {
    return std::to_string(snap.total) + ":" + std::to_string(snap.idle);
}

std::optional<ProcStatSnapshot> ProcSampler::parseFullCursor(std::string_view cursor) {
    auto agg = parseCursor(cursor);
    if (!agg.has_value()) {
        return std::nullopt;
    }
    ProcStatSnapshot out;
    out.aggregate = *agg;

    const size_t pipe = cursor.find('|');
    if (pipe == std::string_view::npos || pipe + 1 >= cursor.size()) {
        return out;
    }

    std::string_view rest = cursor.substr(pipe + 1);
    while (!rest.empty()) {
        const size_t comma = rest.find(',');
        const std::string_view part = (comma == std::string_view::npos) ? rest : rest.substr(0, comma);
        const size_t colon = part.find(':');
        if (colon != std::string_view::npos) {
            CpuTickSnapshot core;
            if (parseU64(part.substr(0, colon), core.total) &&
                parseU64(part.substr(colon + 1), core.idle)) {
                out.perCore.push_back(core);
            }
        }
        if (comma == std::string_view::npos) {
            break;
        }
        rest = rest.substr(comma + 1);
    }
    return out;
}

std::string ProcSampler::formatFullCursor(const ProcStatSnapshot& snap) {
    std::string out = formatCursor(snap.aggregate);
    if (snap.perCore.empty()) {
        return out;
    }
    out.push_back('|');
    for (size_t i = 0; i < snap.perCore.size(); ++i) {
        if (i > 0) {
            out.push_back(',');
        }
        out += std::to_string(snap.perCore[i].total);
        out.push_back(':');
        out += std::to_string(snap.perCore[i].idle);
    }
    return out;
}

CpuSample ProcSampler::sampleCpu(std::string_view cursor, const std::vector<SensorSample>* cachedSensors) {
    CpuSample sample;
    const std::string statText = readFileDynamic(procRoot_ + "/stat");
    if (statText.empty()) {
        return sample;
    }
    const auto statOpt = parseProcStat(statText);
    if (!statOpt.has_value()) {
        return sample;
    }

    std::optional<ProcStatSnapshot> prev;
    if (!cursor.empty()) {
        // Explicit cursors must stay stateless so concurrent/one-shot callers never corrupt shared state.
        prev = parseFullCursor(cursor);
    } else {
        std::lock_guard lock(mu_);
        prev = lastStat_;
        lastStat_ = *statOpt;
    }

    if (prev.has_value()) {
        sample.usage = computeUsagePercent(prev->aggregate, statOpt->aggregate);
    }
    sample.count = static_cast<int>(statOpt->perCore.size());
    sample.coreUsage.reserve(statOpt->perCore.size());
    for (size_t i = 0; i < statOpt->perCore.size(); ++i) {
        if (prev.has_value() && i < prev->perCore.size()) {
            sample.coreUsage.push_back(computeUsagePercent(prev->perCore[i], statOpt->perCore[i]));
        } else {
            sample.coreUsage.push_back(0.0);
        }
    }

    monitors_.enrichCpuSample(sample, cachedSensors);
    sample.cursor = formatFullCursor(*statOpt);
    return sample;
}

std::optional<MemorySample> ProcSampler::sampleMemory() const {
    const std::string text = readFileDynamic(procRoot_ + "/meminfo");
    if (text.empty()) {
        return std::nullopt;
    }
    auto mem = parseProcMeminfo(text);
    if (!mem.has_value()) {
        return std::nullopt;
    }
    monitors_.enrichMemorySample(*mem, text);
    return mem;
}

bool ProcSampler::dispatchMethod(
    std::string_view method,
    yyjson_val* params,
    LowPrioWorker* worker,
    ipc::JsonMutDoc& doc,
    yyjson_mut_val*& resultOut,
    std::string& errorOut) {
    if (method == "dgop.modules") {
        yyjson_mut_val* root = doc.newObj();
        yyjson_mut_val* arr = doc.newArr();
        for (std::string_view m : kAvailableModules) {
            doc.arrAddStr(arr, m);
        }
        doc.addVal(root, "available", arr);
        resultOut = root;
        return true;
    }

    if (method == "dgop.hardware") {
        const auto hw = runWithOptionalWorker(worker, [this]() { return monitors_.sampleHardware(); });
        yyjson_mut_val* root = doc.newObj();
        serializeHardware(doc, root, hw);
        resultOut = root;
        return true;
    }

    if (method == "dgop.gpu") {
        const auto pciIds = extractStringArray(params, "gpuPciIds");
        const auto gpus = runWithOptionalWorker(worker, [this, pciIds]() {
            return monitors_.sampleGpus(pciIds, nullptr);
        });
        yyjson_mut_val* root = doc.newObj();
        serializeGpus(doc, root, gpus);
        resultOut = root;
        return true;
    }

    if (method == "dgop.process") {
        const auto pidOpt = ipc::json::getInt(params, "pid");
        if (!pidOpt.has_value() || *pidOpt <= 0 || *pidOpt > std::numeric_limits<int32_t>::max()) {
            errorOut = "pid must be > 0";
            return false;
        }
        const auto pid = static_cast<int32_t>(*pidOpt);
        const auto detail = runWithOptionalWorker(worker, [this, pid]() {
            const auto mem = sampleMemory();
            const uint64_t totalKb = mem.has_value() ? mem->totalKb : 0;
            return collector_.sampleSingleProcess(pid, totalKb);
        });
        if (!detail.has_value()) {
            errorOut = "process not found";
            return false;
        }
        yyjson_mut_val* root = doc.newObj();
        serializeProcessDetail(doc, root, detail->first, detail->second);
        resultOut = root;
        return true;
    }

    if (method != "dgop.meta") {
        errorOut = "unknown dgop method";
        return false;
    }

    auto modules = extractStringArray(params, "modules");
    if (modules.empty()) {
        if (ipc::json::getBool(params, "all").value_or(false)) {
            modules.emplace_back("all");
        }
    }
    if (modules.empty()) {
        errorOut = "modules is required";
        return false;
    }

    bool wantAll = false;
    bool wantCpu = false;
    bool wantMemory = false;
    bool wantMemModules = false;
    bool wantSensors = false;
    bool wantNetwork = false;
    bool wantNetRate = false;
    bool wantDisk = false;
    bool wantDiskRate = false;
    bool wantDiskMounts = false;
    bool wantSystem = false;
    bool wantHardware = false;
    bool wantGpu = false;
    bool wantProcesses = false;
    bool wantProcMembers = false;
    bool wantProcIo = false;
    bool wantProcNet = false;
    bool wantProcGpu = false;

    for (const auto& mod : modules) {
        if (!isKnownModule(mod)) {
            errorOut = "unknown module: " + mod;
            return false;
        }
        if (mod == "all") wantAll = true;
        else if (mod == "cpu") wantCpu = true;
        else if (mod == "memory") wantMemory = true;
        else if (mod == "memory-modules") wantMemModules = true;
        else if (mod == "sensors") wantSensors = true;
        else if (mod == "network") wantNetwork = true;
        else if (mod == "net-rate") wantNetRate = true;
        else if (mod == "disk") wantDisk = true;
        else if (mod == "disk-rate") wantDiskRate = true;
        else if (mod == "diskmounts") wantDiskMounts = true;
        else if (mod == "system") wantSystem = true;
        else if (mod == "hardware") wantHardware = true;
        else if (mod == "gpu") wantGpu = true;
        else if (mod == "processes") wantProcesses = true;
        else if (mod == "process-members") wantProcMembers = true;
        else if (mod == "process-io") wantProcIo = true;
        else if (mod == "process-net") wantProcNet = true;
        else if (mod == "process-gpu") wantProcGpu = true;
    }

    if (wantAll) {
        wantCpu = wantMemory = wantMemModules = wantSensors = true;
        wantNetwork = wantNetRate = wantDisk = wantDiskRate = wantDiskMounts = true;
        wantSystem = wantHardware = wantGpu = true;
        wantProcesses = wantProcMembers = wantProcIo = wantProcNet = wantProcGpu = true;
    }

    std::string cpuCursor;
    if (auto s = ipc::json::getStr(params, "cpuCursor"); s.has_value()) {
        cpuCursor.assign(*s);
    } else if (auto s2 = ipc::json::getStr(params, "cursor"); s2.has_value()) {
        cpuCursor.assign(*s2);
    }

    std::string procCursor;
    if (auto s = ipc::json::getStr(params, "procCursor"); s.has_value()) {
        procCursor.assign(*s);
    } else if (auto s2 = ipc::json::getStr(params, "cursor"); s2.has_value()) {
        procCursor.assign(*s2);
    }

    std::string netRateCursor;
    if (auto s = ipc::json::getStr(params, "netRateCursor"); s.has_value()) {
        netRateCursor.assign(*s);
    }
    const bool netRateAll = ipc::json::getBool(params, "netRateAllInterfaces").value_or(true);

    std::string diskRateCursor;
    if (auto s = ipc::json::getStr(params, "diskRateCursor"); s.has_value()) {
        diskRateCursor.assign(*s);
    }

    ProcessSampleOptions procOpts;
    if (auto s = ipc::json::getStr(params, "sort"); s.has_value() && !s->empty()) {
        if (*s == "cpu" || *s == "memory" || *s == "pid" || *s == "gpu" || *s == "vram") {
            procOpts.sortBy = *s;
        }
    }
    const auto limitOpt = ipc::json::getInt(params, "limit");
    if (limitOpt.has_value()) {
        procOpts.limit = static_cast<int>(std::clamp<int64_t>(*limitOpt, 0, 100000));
    }
    const bool noCpu = ipc::json::getBool(params, "noCpu").value_or(false);
    procOpts.enableCpu = !noCpu;
    procOpts.mergeChildren = ipc::json::getBool(params, "mergeChildren").value_or(true);
    procOpts.wantIo = wantProcIo;
    procOpts.wantNet = wantProcNet;
    procOpts.wantMembers = wantAll || wantProcMembers;
    procOpts.gpuPciIds = extractStringArray(params, "gpuPciIds");
    procOpts.wantGpu = wantProcGpu && !procOpts.gpuPciIds.empty();

    std::string sortBuf(procOpts.sortBy);
    const auto res = runWithOptionalWorker(worker, [=, &sortBuf, this]() {
        MetaResponse meta;
        std::vector<SensorSample> sampledSensors;
        const std::vector<SensorSample>* sensorsPtr = nullptr;
        if (wantSensors || wantCpu || wantGpu) {
            sampledSensors = monitors_.sampleSensors();
            sensorsPtr = &sampledSensors;
        }
        if (wantSensors) {
            meta.sensors = sampledSensors;
        }
        if (wantCpu) {
            meta.cpu = sampleCpu(cpuCursor, sensorsPtr);
        }

        std::optional<MemorySample> mem;
        if (wantMemory || wantProcesses) {
            mem = sampleMemory();
        }
        if (wantMemory && mem.has_value()) {
            meta.mem = *mem;
        }
        if (wantMemModules) {
            meta.memModules = monitors_.sampleMemoryModules();
        }
        if (wantNetwork) {
            meta.network = monitors_.sampleNetwork();
        }
        if (wantNetRate) {
            meta.netRate = monitors_.sampleNetRates(netRateCursor, netRateAll);
        }
        if (wantDisk) {
            meta.disk = monitors_.sampleDisk();
        }
        if (wantDiskRate) {
            meta.diskRate = monitors_.sampleDiskRates(diskRateCursor);
        }
        if (wantDiskMounts) {
            meta.diskMounts = monitors_.sampleDiskMounts();
        }
        if (wantSystem) {
            meta.system = monitors_.sampleSystem();
        }
        if (wantHardware) {
            meta.hardware = monitors_.sampleHardware();
        }
        if (wantGpu) {
            meta.gpus = monitors_.sampleGpus(procOpts.gpuPciIds, sensorsPtr);
        }
        if (wantProcesses) {
            ProcessSampleOptions opts = procOpts;
            opts.sortBy = sortBuf;
            opts.totalMemKb = mem.has_value() ? mem->totalKb : 0;
            meta.processes = collector_.sampleProcesses(opts, procCursor, meta.nextProcCursor);
        }
        return meta;
    });

    yyjson_mut_val* root = doc.newObj();
    serializeMeta(doc, root, res);
    resultOut = root;
    return true;
}

void ProcSampler::registerRoutes(ipc::IpcRouter& router, LowPrioWorker& worker) {
    for (std::string_view m : {"dgop.meta", "dgop.modules", "dgop.hardware", "dgop.gpu", "dgop.process"}) {
        std::string method(m);
        router.handle(method, [this, &worker, method](ipc::ConnWriter& conn, const ipc::Request& req) {
            if (method == "dgop.process") {
                const auto pidOpt = ipc::json::getInt(req.params, "pid");
                if (!pidOpt.has_value() || *pidOpt <= 0 || *pidOpt > std::numeric_limits<int32_t>::max()) {
                    conn.respondError(req.id, "pid must be > 0");
                    return;
                }
                const auto pid = static_cast<int32_t>(*pidOpt);
                const auto detail = worker.runSync([this, pid]() {
                    const auto mem = sampleMemory();
                    return collector_.sampleSingleProcess(pid, mem.has_value() ? mem->totalKb : 0);
                });
                if (!detail.has_value()) {
                    conn.respondError(req.id, "process not found");
                    return;
                }
                conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                    yyjson_mut_val* root = doc.newObj();
                    serializeProcessDetail(doc, root, detail->first, detail->second);
                    return root;
                });
                return;
            }

            if (method == "dgop.meta") {
                const auto mods = extractStringArray(req.params, "modules");
                const bool allFlag = ipc::json::getBool(req.params, "all").value_or(false);
                if (mods.empty() && !allFlag) {
                    conn.respondError(req.id, "modules is required");
                    return;
                }
                for (const auto& mod : mods) {
                    if (!isKnownModule(mod)) {
                        conn.respondError(req.id, "unknown module: " + mod);
                        return;
                    }
                }
            }

            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* root = nullptr;
                std::string err;
                if (!dispatchMethod(method, req.params, &worker, doc, root, err)) {
                    return doc.newObj();
                }
                return root;
            });
        });
    }
}

}  // namespace dms::dgop
