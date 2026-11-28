#include "dgop/system_monitors.hpp"

#include "dgop/proc_helpers.hpp"

#include <QDateTime>
#include <QProcess>
#include <QStandardPaths>

#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>
#include <unordered_map>

namespace fs = std::filesystem;

namespace dms::dgop {

namespace {

std::string toLowerCopy(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

uint16_t readLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readLe32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

std::string dmiStringAt(const std::string& raw, size_t structLen, uint8_t strIndex) {
    if (strIndex == 0 || structLen >= raw.size()) {
        return {};
    }
    size_t pos = structLen;
    uint8_t cur = 1;
    while (pos < raw.size()) {
        if (raw[pos] == '\0') {
            break;
        }
        const size_t end = raw.find('\0', pos);
        const size_t len = (end == std::string::npos) ? (raw.size() - pos) : (end - pos);
        if (cur == strIndex) {
            return trimCopy(std::string_view(raw.data() + pos, len));
        }
        if (end == std::string::npos) {
            break;
        }
        pos = end + 1;
        ++cur;
    }
    return {};
}

const char* dmiMemoryTypeName(uint8_t code) noexcept {
    switch (code) {
    case 0x12: return "DDR";
    case 0x13: return "DDR2";
    case 0x18: return "DDR3";
    case 0x1A: return "DDR4";
    case 0x1B: return "LPDDR";
    case 0x1C: return "LPDDR2";
    case 0x1D: return "LPDDR3";
    case 0x1E: return "LPDDR4";
    case 0x22: return "DDR5";
    case 0x23: return "LPDDR5";
    default: return "";
    }
}

const char* dmiFormFactorName(uint8_t code) noexcept {
    switch (code) {
    case 0x09: return "DIMM";
    case 0x0D: return "SODIMM";
    case 0x0C: return "RIMM";
    case 0x0F: return "FB-DIMM";
    case 0x10: return "Die";
    default: return "";
    }
}

uint64_t parseCacheSizeBytes(std::string_view sv) noexcept {
    sv = trimView(sv);
    if (sv.empty()) {
        return 0;
    }
    uint64_t mult = 1;
    if (sv.back() == 'K' || sv.back() == 'k') {
        mult = 1024ULL;
        sv.remove_suffix(1);
    } else if (sv.back() == 'M' || sv.back() == 'm') {
        mult = 1024ULL * 1024ULL;
        sv.remove_suffix(1);
    } else if (sv.back() == 'G' || sv.back() == 'g') {
        mult = 1024ULL * 1024ULL * 1024ULL;
        sv.remove_suffix(1);
    }
    uint64_t val = 0;
    if (!parseU64(sv, val)) {
        return 0;
    }
    return val * mult;
}

std::string stripHexPrefix(std::string_view s) {
    s = trimView(s);
    if (s.starts_with("0x") || s.starts_with("0X")) {
        s.remove_prefix(2);
    }
    return toLowerCopy(s);
}

bool gpuMatchesFilter(const GpuSample& g, const std::vector<std::string>& filter) {
    if (filter.empty()) {
        return false;
    }
    for (const auto& id : filter) {
        if (equalsIgnoreCase(id, g.pciId) || (!g.busId.empty() && equalsIgnoreCase(id, g.busId))) {
            return true;
        }
    }
    return false;
}

std::optional<double> parseActiveDpmClockMhz(const std::string& path, std::optional<double>* maxOut = nullptr) {
    const std::string text = readFileDynamic(path, 16384);
    if (text.empty()) {
        return std::nullopt;
    }
    std::optional<double> cur;
    double best = 0.0;
    std::string_view sv(text);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
        const bool active = line.find('*') != std::string_view::npos;
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        std::string_view rest = trimView(line.substr(colon + 1));
        const std::string_view tok = nextWsToken(rest);
        std::string_view digits = tok;
        if (digits.ends_with("Mhz") || digits.ends_with("MHz") || digits.ends_with("mhz")) {
            digits.remove_suffix(3);
        }
        uint64_t mhz = 0;
        if (parseU64(digits, mhz)) {
            best = std::max(best, static_cast<double>(mhz));
            if (active) {
                cur = static_cast<double>(mhz);
            }
        }
    }
    if (maxOut && best > 0.0) {
        *maxOut = best;
    }
    return cur;
}

int maskPrefixLen4(const struct sockaddr_in* mask) noexcept {
    if (!mask) return 0;
    uint32_t m = ntohl(mask->sin_addr.s_addr);
    int bits = 0;
    while ((m & 0x80000000U) != 0) {
        ++bits;
        m <<= 1;
    }
    return bits;
}

int maskPrefixLen6(const struct sockaddr_in6* mask) noexcept {
    if (!mask) return 0;
    int bits = 0;
    for (int i = 0; i < 16; ++i) {
        uint8_t b = mask->sin6_addr.s6_addr[i];
        while ((b & 0x80U) != 0) {
            ++bits;
            b = static_cast<uint8_t>(b << 1);
        }
        if (b != 0) break;
    }
    return bits;
}

std::unordered_map<std::string, std::pair<std::vector<std::string>, std::vector<std::string>>> collectInterfaceAddrs() {
    std::unordered_map<std::string, std::pair<std::vector<std::string>, std::vector<std::string>>> out;
    struct ifaddrs* ifa = nullptr;
    if (::getifaddrs(&ifa) != 0 || !ifa) {
        return out;
    }
    for (auto* cur = ifa; cur != nullptr; cur = cur->ifa_next) {
        if (!cur->ifa_name || !cur->ifa_addr) {
            continue;
        }
        const int fam = cur->ifa_addr->sa_family;
        if (fam == AF_INET) {
            char buf[INET_ADDRSTRLEN]{};
            const auto* sin = reinterpret_cast<const struct sockaddr_in*>(cur->ifa_addr);
            if (::inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                const int pfx = maskPrefixLen4(reinterpret_cast<const struct sockaddr_in*>(cur->ifa_netmask));
                out[cur->ifa_name].first.push_back(pfx > 0 ? (std::string(buf) + "/" + std::to_string(pfx)) : std::string(buf));
            }
        } else if (fam == AF_INET6) {
            char buf[INET6_ADDRSTRLEN]{};
            const auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(cur->ifa_addr);
            if (::inet_ntop(AF_INET6, &sin6->sin6_addr, buf, sizeof(buf))) {
                const int pfx = maskPrefixLen6(reinterpret_cast<const struct sockaddr_in6*>(cur->ifa_netmask));
                out[cur->ifa_name].second.push_back(pfx > 0 ? (std::string(buf) + "/" + std::to_string(pfx)) : std::string(buf));
            }
        }
    }
    ::freeifaddrs(ifa);
    return out;
}

std::string classifyNetLinkType(const std::string& sysRoot, const std::string& iface) {
    const std::string base = sysRoot + "/class/net/" + iface;
    std::error_code ec;
    if (fs::exists(base + "/wireless", ec) || fs::exists(base + "/phy80211", ec)) {
        return "wireless";
    }
    const std::string typeStr = trimCopy(readFileDynamic(base + "/type", 64));
    uint64_t typeNum = 0;
    if (parseU64(typeStr, typeNum)) {
        if (typeNum == 772) return "loopback";
        if (typeNum == 65534 || typeNum == 24) return "tunnel";
        if (typeNum == 1) return "ethernet";
    }
    return {};
}

struct PrevDiskEntry {
    uint64_t read = 0;
    uint64_t write = 0;
    uint64_t rComp = 0;
    uint64_t wComp = 0;
    uint64_t ioMs = 0;
    uint64_t weightedMs = 0;
};

struct PrevNetEntry {
    uint64_t rx = 0;
    uint64_t tx = 0;
};

}  // namespace

SystemMonitors::SystemMonitors(std::string procRoot, std::string sysRoot)
    : procRoot_(std::move(procRoot)), sysRoot_(std::move(sysRoot)) {}

std::vector<NetIfaceSample> SystemMonitors::parseProcNetDev(std::string_view text) {
    std::vector<NetIfaceSample> out;
    int lineNo = 0;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
        text = (nl == std::string_view::npos) ? std::string_view{} : text.substr(nl + 1);
        ++lineNo;
        if (lineNo <= 2) {
            continue;
        }
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        const std::string_view ifaceView = trimView(line.substr(0, colon));
        if (ifaceView.empty() || ifaceView == "lo") {
            continue;
        }
        std::string_view rest = line.substr(colon + 1);
        uint64_t rxBytes = 0, txBytes = 0, dummy = 0;
        if (!parseNextU64(rest, rxBytes)) continue;
        bool ok = true;
        for (int col = 1; col <= 7; ++col) {
            if (!parseNextU64(rest, dummy)) {
                ok = false;
                break;
            }
        }
        if (!ok || !parseNextU64(rest, txBytes)) {
            continue;
        }
        out.push_back({std::string(ifaceView), rxBytes, txBytes});
    }
    return out;
}

std::vector<DiskStatSample> SystemMonitors::parseProcDiskstats(std::string_view text) {
    std::vector<DiskStatSample> out;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        std::string_view line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
        text = (nl == std::string_view::npos) ? std::string_view{} : text.substr(nl + 1);
        int64_t major = 0, minor = 0;
        if (!parseNextI64(line, major) || !parseNextI64(line, minor)) {
            continue;
        }
        const std::string_view dev = nextWsToken(line);
        if (dev.empty() || dev.starts_with("loop") || dev.starts_with("ram")) {
            continue;
        }
        uint64_t rComp = 0, rMerged = 0, rSectors = 0, rMs = 0, wComp = 0, wMerged = 0, wSectors = 0;
        if (!parseNextU64(line, rComp) || !parseNextU64(line, rMerged) || !parseNextU64(line, rSectors) ||
            !parseNextU64(line, rMs) || !parseNextU64(line, wComp) || !parseNextU64(line, wMerged) ||
            !parseNextU64(line, wSectors)) {
            continue;
        }
        uint64_t wMs = 0, inFlight = 0, ioMs = 0, weightedMs = 0;
        parseNextU64(line, wMs);
        parseNextU64(line, inFlight);
        parseNextU64(line, ioMs);
        parseNextU64(line, weightedMs);
        out.push_back({std::string(dev), rSectors, wSectors, rComp, wComp, ioMs, weightedMs});
    }
    return out;
}

MemoryModulesSample SystemMonitors::parseDmiMemoryTables(const std::string& dmiEntriesRoot) {
    MemoryModulesSample out;
    std::error_code ec;
    if (!fs::exists(dmiEntriesRoot, ec)) {
        return out;
    }

    for (const auto& entry : fs::directory_iterator(dmiEntriesRoot, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.starts_with("16-")) {
            const std::string raw = readFileDynamic((entry.path() / "raw").string(), 4096);
            if (raw.size() >= 15) {
                out.slotCount += static_cast<int>(readLe16(reinterpret_cast<const uint8_t*>(raw.data()) + 0x0D));
            }
            continue;
        }
        if (!name.starts_with("17-")) {
            continue;
        }
        const std::string raw = readFileDynamic((entry.path() / "raw").string(), 4096);
        if (raw.size() < 21) {
            continue;
        }
        const uint8_t structLen = static_cast<uint8_t>(raw[1]);
        const auto* bytes = reinterpret_cast<const uint8_t*>(raw.data());
        if (structLen < 0x15 || structLen > raw.size()) {
            continue;
        }

        const uint16_t rawSize = readLe16(bytes + 0x0C);
        if (rawSize == 0 || rawSize == 0xFFFFU) {
            continue;  // Empty DIMM slot
        }

        uint64_t sizeKb = 0;
        if (rawSize == 0x7FFFU && structLen >= 0x20) {
            const uint32_t extMb = readLe32(bytes + 0x1C) & 0x7FFFFFFFU;
            sizeKb = static_cast<uint64_t>(extMb) * 1024ULL;
        } else if ((rawSize & 0x8000U) != 0) {
            sizeKb = static_cast<uint64_t>(rawSize & 0x7FFFU);
        } else {
            sizeKb = static_cast<uint64_t>(rawSize) * 1024ULL;
        }

        MemoryModuleInfo mod;
        mod.sizeKb = sizeKb;
        mod.formFactor = dmiFormFactorName(bytes[0x0E]);
        mod.locator = dmiStringAt(raw, structLen, bytes[0x10]);
        mod.type = dmiMemoryTypeName(bytes[0x12]);
        if (structLen >= 0x17) {
            mod.speedMt = static_cast<int>(readLe16(bytes + 0x15));
        }
        if (structLen >= 0x22) {
            mod.configuredSpeedMt = static_cast<int>(readLe16(bytes + 0x20));
        }
        out.modules.push_back(std::move(mod));
    }

    if (out.slotCount < static_cast<int>(out.modules.size())) {
        out.slotCount = static_cast<int>(out.modules.size());
    }
    return out;
}

MemoryModulesSample SystemMonitors::sampleMemoryModules() const {
    return parseDmiMemoryTables(sysRoot_ + "/firmware/dmi/entries");
}

std::string SystemMonitors::formatSizeHuman(uint64_t bytes) {
    return dms::dgop::formatSizeHuman(bytes);
}

void SystemMonitors::enrichCpuSample(CpuSample& sample, const std::vector<SensorSample>* cachedSensors) const {
    sample.temperature = readCpuTempCelsius(cachedSensors);

    const std::string cpuInfoText = readFileDynamic(procRoot_ + "/cpuinfo", 1024 * 1024);
    std::set<std::pair<int64_t, int64_t>> physCores;
    std::set<int64_t> socketIds;
    std::vector<double> cpuinfoFreqs;
    std::string virt;

    int64_t curPhysId = 0;
    int64_t curCoreId = -1;
    std::string_view sv(cpuInfoText);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);

        if (trimView(line).empty()) {
            if (curCoreId >= 0) {
                physCores.emplace(curPhysId, curCoreId);
                socketIds.insert(curPhysId);
                curCoreId = -1;
            }
            continue;
        }
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trimView(line.substr(0, colon));
        const std::string_view val = trimView(line.substr(colon + 1));
        if (key == "model name" && sample.model.empty()) {
            sample.model = std::string(val);
        } else if (key == "physical id") {
            parseI64(val, curPhysId);
        } else if (key == "core id") {
            parseI64(val, curCoreId);
        } else if (key == "cpu MHz") {
            std::string tmp(val);
            cpuinfoFreqs.push_back(std::strtod(tmp.c_str(), nullptr));
        } else if (key == "flags" && virt.empty()) {
            if (val.find(" vmx") != std::string_view::npos || val.starts_with("vmx ")) {
                virt = "VT-x";
            } else if (val.find(" svm") != std::string_view::npos || val.starts_with("svm ")) {
                virt = "AMD-V";
            }
        }
    }
    if (curCoreId >= 0) {
        physCores.emplace(curPhysId, curCoreId);
        socketIds.insert(curPhysId);
    }

    const int nCores = std::max(sample.count, static_cast<int>(cpuinfoFreqs.size()));
    sample.coreFrequencies.resize(static_cast<size_t>(nCores), 0.0);
    double sumMhz = 0.0;
    int onlineCount = 0;

    for (int i = 0; i < nCores; ++i) {
        const std::string cpufreqBase = sysRoot_ + "/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq";
        uint64_t khz = 0;
        double mhz = (static_cast<size_t>(i) < cpuinfoFreqs.size()) ? cpuinfoFreqs[static_cast<size_t>(i)] : 0.0;
        if (parseU64(readFileDynamic(cpufreqBase + "/scaling_cur_freq", 64), khz) && khz > 0) {
            mhz = static_cast<double>(khz) / 1000.0;
        }
        sample.coreFrequencies[static_cast<size_t>(i)] = mhz;
        if (mhz > 0.0) {
            sumMhz += mhz;
            ++onlineCount;
        }
        if (i == 0) {
            if (parseU64(readFileDynamic(cpufreqBase + "/base_frequency", 64), khz) && khz > 0) {
                sample.baseFrequency = static_cast<double>(khz) / 1000.0;
            }
            if (parseU64(readFileDynamic(cpufreqBase + "/cpuinfo_max_freq", 64), khz) && khz > 0) {
                sample.maxFrequency = static_cast<double>(khz) / 1000.0;
            }
            sample.governor = trimCopy(readFileDynamic(cpufreqBase + "/scaling_governor", 64));
        }
    }

    sample.frequency = (onlineCount > 0) ? (sumMhz / static_cast<double>(onlineCount)) : 0.0;
    sample.physicalCores = physCores.empty() ? sample.count : static_cast<int>(physCores.size());
    sample.sockets = socketIds.empty() ? 1 : static_cast<int>(socketIds.size());
    sample.virtualization = std::move(virt);

    std::error_code ec;
    const fs::path cacheDir = fs::path(sysRoot_) / "devices/system/cpu/cpu0/cache";
    if (fs::exists(cacheDir, ec)) {
        std::set<std::pair<int, std::string>> seenLevels;
        for (const auto& ent : fs::directory_iterator(cacheDir, ec)) {
            if (!ent.path().filename().string().starts_with("index")) {
                continue;
            }
            uint64_t level = 0;
            if (!parseU64(readFileDynamic((ent.path() / "level").string(), 32), level)) {
                continue;
            }
            const std::string type = trimCopy(readFileDynamic((ent.path() / "type").string(), 32));
            const uint64_t bytes = parseCacheSizeBytes(readFileDynamic((ent.path() / "size").string(), 32));
            if (bytes == 0) {
                continue;
            }
            if (level == 1 && type == "Data") sample.cache.l1d += bytes;
            else if (level == 1 && type == "Instruction") sample.cache.l1i += bytes;
            else if (level == 2 && sample.cache.l2 == 0) sample.cache.l2 = bytes;
            else if (level == 3 && sample.cache.l3 == 0) sample.cache.l3 = bytes;
        }
    }
}

void SystemMonitors::enrichMemorySample(MemorySample& sample, std::string_view text) const {
    uint64_t cached = 0;
    uint64_t sReclaimable = 0;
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
        uint64_t val = 0;
        if (!parseNextU64(rest, val)) {
            continue;
        }
        if (key == "Cached") cached = val;
        else if (key == "SReclaimable") sReclaimable = val;
        else if (key == "Buffers") sample.buffersKb = val;
        else if (key == "Shmem") sample.sharedKb = val;
        else if (key == "Committed_AS") sample.committedKb = val;
        else if (key == "CommitLimit") sample.commitLimitKb = val;
    }
    sample.cachedKb = cached + sReclaimable;

    const std::string swapsRaw = readFileDynamic(procRoot_ + "/swaps", 65536);
    std::string_view ssv(swapsRaw);
    const size_t hdr = ssv.find('\n');
    if (hdr != std::string_view::npos) {
        ssv.remove_prefix(hdr + 1);
        while (!ssv.empty()) {
            const size_t nl = ssv.find('\n');
            std::string_view line = (nl == std::string_view::npos) ? ssv : ssv.substr(0, nl);
            ssv = (nl == std::string_view::npos) ? std::string_view{} : ssv.substr(nl + 1);
            const std::string_view name = nextWsToken(line);
            const std::string_view kind = nextWsToken(line);
            uint64_t sz = 0, us = 0;
            if (!name.empty() && !kind.empty() && parseNextU64(line, sz) && parseNextU64(line, us)) {
                sample.swapDevices.push_back({std::string(name), std::string(kind), us, sz});
            }
        }
    }

    std::error_code ec;
    const fs::path blockDir = fs::path(sysRoot_) / "block";
    if (fs::exists(blockDir, ec)) {
        for (const auto& ent : fs::directory_iterator(blockDir, ec)) {
            if (!ent.path().filename().string().starts_with("zram")) {
                continue;
            }
            const std::string mm = readFileDynamic((ent.path() / "mm_stat").string(), 512);
            std::string_view msv(mm);
            uint64_t orig = 0, compr = 0;
            if (parseNextU64(msv, orig) && parseNextU64(msv, compr)) {
                sample.zramOrigKb += orig / 1024;
                sample.zramComprKb += compr / 1024;
            }
        }
    }
}

void scanHwmonDir(const fs::path& hmPath, std::vector<SensorSample>& out) {
    const std::string chip = trimCopy(readFileDynamic((hmPath / "name").string(), 128));
    if (chip.empty()) {
        return;
    }
    std::string device;
    std::error_code devEc;
    const fs::path devTarget = fs::canonical(hmPath / "device", devEc);
    if (!devEc) {
        device = devTarget.filename().string();
    }

    std::error_code ec;
    std::vector<fs::path> files;
    for (const auto& f : fs::directory_iterator(hmPath, ec)) {
        files.push_back(f.path());
    }
    std::sort(files.begin(), files.end());

    for (const auto& fp : files) {
        const std::string fn = fp.filename().string();
        auto readOptScaled = [&](const std::string& suf, double div) -> std::optional<double> {
            const size_t us = fn.find('_');
            if (us == std::string::npos) return std::nullopt;
            const std::string p = (hmPath / (fn.substr(0, us) + "_" + suf)).string();
            int64_t iv = 0;
            if (!parseI64(readFileDynamic(p, 64), iv)) return std::nullopt;
            return static_cast<double>(iv) / div;
        };
        auto readLabel = [&]() -> std::string {
            const size_t us = fn.find('_');
            if (us == std::string::npos) return {};
            const std::string base = fn.substr(0, us);
            std::string lbl = trimCopy(readFileDynamic((hmPath / (base + "_label")).string(), 128));
            return lbl.empty() ? base : lbl;
        };

        if (fn.starts_with("temp") && fn.ends_with("_input")) {
            int64_t milliC = 0;
            if (parseI64(readFileDynamic(fp.string(), 64), milliC)) {
                SensorSample s;
                s.chip = chip;
                s.device = device;
                s.label = readLabel();
                s.kind = "temperature";
                s.value = static_cast<double>(milliC) / 1000.0;
                s.max = readOptScaled("max", 1000.0);
                s.critical = readOptScaled("crit", 1000.0);
                out.push_back(std::move(s));
            }
        } else if (fn.starts_with("fan") && fn.ends_with("_input")) {
            uint64_t rpm = 0;
            if (parseU64(readFileDynamic(fp.string(), 64), rpm)) {
                SensorSample s;
                s.chip = chip;
                s.device = device;
                s.label = readLabel();
                s.kind = "fan";
                s.value = static_cast<double>(rpm);
                s.max = readOptScaled("max", 1.0);
                out.push_back(std::move(s));
            }
        } else if (fn.starts_with("power") && (fn.ends_with("_input") || fn.ends_with("_average"))) {
            if (fn.ends_with("_average") && fs::exists(hmPath / (fn.substr(0, fn.size() - 8) + "_input"), devEc)) {
                continue;
            }
            uint64_t microW = 0;
            if (parseU64(readFileDynamic(fp.string(), 64), microW)) {
                SensorSample s;
                s.chip = chip;
                s.device = device;
                s.label = readLabel();
                s.kind = "power";
                s.value = static_cast<double>(microW) / 1e6;
                s.max = readOptScaled("cap", 1e6);
                out.push_back(std::move(s));
            }
        }
    }
}

std::vector<SensorSample> SystemMonitors::sampleSensors() const {
    std::vector<SensorSample> out;
    std::error_code ec;
    const fs::path hwmonRoot = fs::path(sysRoot_) / "class/hwmon";
    if (!fs::exists(hwmonRoot, ec)) {
        return out;
    }

    std::vector<fs::path> hmDirs;
    for (const auto& hm : fs::directory_iterator(hwmonRoot, ec)) {
        hmDirs.push_back(hm.path());
    }
    std::sort(hmDirs.begin(), hmDirs.end());

    for (const auto& hmPath : hmDirs) {
        scanHwmonDir(hmPath, out);
    }
    return out;
}

std::vector<NetIfaceSample> SystemMonitors::sampleNetwork() const {
    return parseProcNetDev(readFileDynamic(procRoot_ + "/net/dev", 131072));
}

NetRateResponse SystemMonitors::sampleNetRates(std::string_view cursorIn, bool allInterfaces) const {
    NetRateResponse res;
    const uint64_t nowMs = monotonicNowMs();
    uint64_t prevMs = 0;
    std::unordered_map<std::string, PrevNetEntry> prevMap;

    if (!cursorIn.empty()) {
        const size_t sep = cursorIn.find('|');
        if (sep != std::string_view::npos && parseU64(cursorIn.substr(0, sep), prevMs)) {
            std::string_view rest = cursorIn.substr(sep + 1);
            while (!rest.empty()) {
                const size_t comma = rest.find(',');
                std::string_view item = (comma == std::string_view::npos) ? rest : rest.substr(0, comma);
                rest = (comma == std::string_view::npos) ? std::string_view{} : rest.substr(comma + 1);
                const size_t c1 = item.find(':');
                const size_t c2 = (c1 == std::string_view::npos) ? std::string_view::npos : item.find(':', c1 + 1);
                if (c2 == std::string_view::npos) continue;
                uint64_t rx = 0, tx = 0;
                if (parseU64(item.substr(c1 + 1, c2 - c1 - 1), rx) && parseU64(item.substr(c2 + 1), tx)) {
                    prevMap.emplace(std::string(item.substr(0, c1)), PrevNetEntry{rx, tx});
                }
            }
        }
    }

    const double dtSec = (prevMs > 0 && nowMs > prevMs) ? static_cast<double>(nowMs - prevMs) / 1000.0 : 0.0;
    const auto addrs = collectInterfaceAddrs();
    const std::string rawDev = readFileDynamic(procRoot_ + "/net/dev", 131072);
    auto ifaces = parseProcNetDev(rawDev);
    (void)allInterfaces;

    std::string nextCursor = std::to_string(nowMs) + "|";
    bool first = true;
    for (const auto& s : ifaces) {
        NetRateSample nr;
        nr.interface = s.interface;
        nr.rxTotal = s.rx;
        nr.txTotal = s.tx;
        if (dtSec > 0.0) {
            if (auto it = prevMap.find(s.interface); it != prevMap.end()) {
                if (s.rx >= it->second.rx) nr.rxRate = static_cast<double>(s.rx - it->second.rx) / dtSec;
                if (s.tx >= it->second.tx) nr.txRate = static_cast<double>(s.tx - it->second.tx) / dtSec;
            }
        }
        const std::string netDir = sysRoot_ + "/class/net/" + s.interface;
        uint64_t val = 0;
        if (parseU64(readFileDynamic(netDir + "/mtu", 32), val)) nr.mtu = static_cast<int>(val);
        int64_t spd = 0;
        if (parseI64(readFileDynamic(netDir + "/speed", 32), spd) && spd > 0) nr.speed = static_cast<int>(spd);
        nr.duplex = trimCopy(readFileDynamic(netDir + "/duplex", 32));
        nr.linkType = classifyNetLinkType(sysRoot_, s.interface);
        const std::string drvLink = readSymlinkTarget(netDir + "/device/driver");
        if (!drvLink.empty()) {
            const size_t sl = drvLink.rfind('/');
            nr.driver = (sl == std::string::npos) ? drvLink : drvLink.substr(sl + 1);
        }
        if (auto ait = addrs.find(s.interface); ait != addrs.end()) {
            nr.ipv4 = ait->second.first;
            nr.ipv6 = ait->second.second;
        }
        if (!first) nextCursor.push_back(',');
        first = false;
        nextCursor += s.interface + ":" + std::to_string(s.rx) + ":" + std::to_string(s.tx);
        res.interfaces.push_back(std::move(nr));
    }
    res.cursor = std::move(nextCursor);
    return res;
}

std::vector<DiskStatSample> SystemMonitors::sampleDisk() const {
    return parseProcDiskstats(readFileDynamic(procRoot_ + "/diskstats", 131072));
}

DiskRateResponse SystemMonitors::sampleDiskRates(std::string_view cursorIn) const {
    DiskRateResponse res;
    const uint64_t nowMs = monotonicNowMs();
    uint64_t prevMs = 0;
    std::unordered_map<std::string, PrevDiskEntry> prevMap;

    if (!cursorIn.empty()) {
        const size_t sep = cursorIn.find('|');
        if (sep != std::string_view::npos && parseU64(cursorIn.substr(0, sep), prevMs)) {
            std::string_view rest = cursorIn.substr(sep + 1);
            while (!rest.empty()) {
                const size_t comma = rest.find(',');
                std::string_view item = (comma == std::string_view::npos) ? rest : rest.substr(0, comma);
                rest = (comma == std::string_view::npos) ? std::string_view{} : rest.substr(comma + 1);
                std::array<std::string_view, 7> parts{};
                size_t p = 0;
                while (p < 7 && !item.empty()) {
                    const size_t col = item.find(':');
                    parts[p++] = (col == std::string_view::npos) ? item : item.substr(0, col);
                    if (col == std::string_view::npos) break;
                    item.remove_prefix(col + 1);
                }
                if (p < 7) continue;
                PrevDiskEntry pe;
                if (parseU64(parts[1], pe.read) && parseU64(parts[2], pe.write) && parseU64(parts[3], pe.rComp) &&
                    parseU64(parts[4], pe.wComp) && parseU64(parts[5], pe.ioMs) && parseU64(parts[6], pe.weightedMs)) {
                    prevMap.emplace(std::string(parts[0]), pe);
                }
            }
        }
    }

    const uint64_t elapsedMs = (prevMs > 0 && nowMs > prevMs) ? (nowMs - prevMs) : 0;
    const double dtSec = static_cast<double>(elapsedMs) / 1000.0;
    const auto stats = sampleDisk();

    std::string nextCursor = std::to_string(nowMs) + "|";
    bool first = true;
    for (const auto& d : stats) {
        DiskRateSample dr;
        dr.device = d.device;
        dr.readTotal = d.read * 512ULL;
        dr.writeTotal = d.write * 512ULL;
        if (dtSec > 0.0) {
            if (auto it = prevMap.find(d.device); it != prevMap.end()) {
                if (d.read >= it->second.read) {
                    dr.readRate = (static_cast<double>(d.read - it->second.read) * 512.0) / dtSec;
                }
                if (d.write >= it->second.write) {
                    dr.writeRate = (static_cast<double>(d.write - it->second.write) * 512.0) / dtSec;
                }
                if (d.ioMs >= it->second.ioMs && elapsedMs > 0) {
                    dr.busy = std::clamp((static_cast<double>(d.ioMs - it->second.ioMs) / static_cast<double>(elapsedMs)) * 100.0,
                                         0.0, 100.0);
                }
                const uint64_t ios = (d.rComp >= it->second.rComp ? d.rComp - it->second.rComp : 0) +
                                     (d.wComp >= it->second.wComp ? d.wComp - it->second.wComp : 0);
                if (ios > 0 && d.weightedMs >= it->second.weightedMs) {
                    dr.responseTime = static_cast<double>(d.weightedMs - it->second.weightedMs) / static_cast<double>(ios);
                } else {
                    dr.responseTime = 0.0;
                }
            }
        }
        if (!first) nextCursor.push_back(',');
        first = false;
        nextCursor += d.device + ":" + std::to_string(d.read) + ":" + std::to_string(d.write) + ":" +
                      std::to_string(d.rComp) + ":" + std::to_string(d.wComp) + ":" + std::to_string(d.ioMs) + ":" +
                      std::to_string(d.weightedMs);
        res.disks.push_back(std::move(dr));
    }
    res.cursor = std::move(nextCursor);
    return res;
}

std::vector<DiskMountSample> SystemMonitors::sampleDiskMounts() const {
    std::vector<DiskMountSample> out;
    const std::string raw = readFileDynamic(procRoot_ + "/self/mounts", 262144);
    std::string_view sv(raw);
    std::set<std::string> seenMounts;
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
        const std::string_view dev = nextWsToken(line);
        const std::string_view mountView = nextWsToken(line);
        const std::string_view fstype = nextWsToken(line);
        if (dev.empty() || mountView.empty() || fstype.empty()) {
            continue;
        }
        if (!dev.starts_with("/dev/") && fstype != "btrfs" && fstype != "zfs") {
            continue;
        }
        std::string mount(mountView);
        if (!seenMounts.insert(mount).second) {
            continue;
        }

        struct statvfs stv {};
        if (::statvfs(mount.c_str(), &stv) != 0 || stv.f_blocks == 0) {
            continue;
        }
        const uint64_t total = static_cast<uint64_t>(stv.f_blocks) * stv.f_frsize;
        const uint64_t avail = static_cast<uint64_t>(stv.f_bavail) * stv.f_frsize;
        const uint64_t free = static_cast<uint64_t>(stv.f_bfree) * stv.f_frsize;
        const uint64_t used = (total > free) ? (total - free) : 0;
        const double pct = (total > 0) ? (static_cast<double>(used) / static_cast<double>(total)) * 100.0 : 0.0;

        DiskMountSample m;
        m.device.assign(dev);
        m.mount = std::move(mount);
        m.fstype.assign(fstype);
        m.totalBytes = total;
        m.usedBytes = used;
        m.availBytes = avail;
        m.size = formatSizeHuman(total);
        m.used = formatSizeHuman(used);
        m.avail = formatSizeHuman(avail);
        m.percent = std::to_string(static_cast<int>(std::llround(pct))) + "%";
        out.push_back(std::move(m));
    }
    return out;
}

uint64_t SystemMonitors::readBootTimeEpoch() const {
    const std::string statText = readFileDynamic(procRoot_ + "/stat", 16384);
    std::string_view sv(statText);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
        if (line.starts_with("btime ")) {
            uint64_t btime = 0;
            if (parseU64(line.substr(6), btime)) {
                return btime;
            }
        }
    }
    const std::string upText = readFileDynamic(procRoot_ + "/uptime", 128);
    const double upSec = std::strtod(upText.c_str(), nullptr);
    if (upSec > 0.0) {
        const int64_t nowEpoch = QDateTime::currentSecsSinceEpoch();
        return (nowEpoch > static_cast<int64_t>(upSec)) ? static_cast<uint64_t>(nowEpoch - static_cast<int64_t>(upSec)) : 0;
    }
    return 0;
}

SystemInfoSample SystemMonitors::sampleSystem() const {
    SystemInfoSample s;
    const uint64_t btime = readBootTimeEpoch();
    if (btime > 0) {
        s.boottime = QDateTime::fromSecsSinceEpoch(static_cast<qint64>(btime)).toString(Qt::ISODate).toStdString();
    }
    std::array<char, 256> buf{};
    size_t len = 0;
    if (readSmallFd((procRoot_ + "/loadavg").c_str(), buf.data(), buf.size() - 1, len) && len > 0) {
        std::string_view sv(buf.data(), len);
        const std::string_view l1 = nextWsToken(sv);
        const std::string_view l5 = nextWsToken(sv);
        const std::string_view l15 = nextWsToken(sv);
        const std::string_view runFrac = nextWsToken(sv);
        if (!l1.empty() && !l5.empty() && !l15.empty()) {
            s.loadavg = std::string(l1) + " " + std::string(l5) + " " + std::string(l15);
            const size_t slash = runFrac.find('/');
            if (slash != std::string_view::npos) {
                uint64_t threads = 0;
                if (parseU64(runFrac.substr(slash + 1), threads)) {
                    s.threads = static_cast<int>(threads);
                }
            }
        }
    }
    if (readSmallFd((procRoot_ + "/sys/fs/file-nr").c_str(), buf.data(), buf.size() - 1, len) && len > 0) {
        std::string_view sv(buf.data(), len);
        int64_t val = 0;
        if (parseNextI64(sv, val)) {
            s.openFiles = val;
        }
    }

    if (DIR* dir = ::opendir(procRoot_.c_str())) {
        while (struct dirent* ent = ::readdir(dir)) {
            if (ent->d_name[0] >= '1' && ent->d_name[0] <= '9') {
                ++s.processes;
            }
        }
        ::closedir(dir);
    }
    return s;
}

HardwareInfoSample SystemMonitors::sampleHardware() const {
    HardwareInfoSample hw;
    struct utsname u {};
    if (::uname(&u) == 0) {
        hw.hostname = u.nodename;
        hw.kernel = u.release;
        hw.arch = u.machine;
    }
    const std::string osText = readFileDynamic("/etc/os-release", 16384);
    std::string_view sv(osText);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
        if (line.starts_with("PRETTY_NAME=")) {
            std::string_view val = line.substr(12);
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            hw.distro.assign(val);
            break;
        }
    }
    hw.initSystem = trimCopy(readFileDynamic(procRoot_ + "/1/comm", 128));
    hw.motherboard = trimCopy(readFileDynamic(sysRoot_ + "/class/dmi/id/board_name", 256));
    hw.biosVersion = trimCopy(readFileDynamic(sysRoot_ + "/class/dmi/id/bios_version", 256));
    hw.biosDate = trimCopy(readFileDynamic(sysRoot_ + "/class/dmi/id/bios_date", 128));
    return hw;
}

std::vector<GpuSample> SystemMonitors::sampleGpus(
    const std::vector<std::string>& pciIds, const std::vector<SensorSample>* cachedSensors) const {
    std::vector<GpuSample> out;
    std::error_code ec;
    const fs::path drmDir = fs::path(sysRoot_) / "class/drm";
    if (!fs::exists(drmDir, ec)) {
        return out;
    }

    const bool hasFilter = !pciIds.empty();
    std::vector<SensorSample> localSensors;
    const std::vector<SensorSample>* sensorsPtr = cachedSensors;

    std::vector<fs::path> cardPaths;
    for (const auto& entry : fs::directory_iterator(drmDir, ec)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("card") || name.find('-') != std::string::npos) {
            continue;
        }
        cardPaths.push_back(entry.path());
    }
    std::sort(cardPaths.begin(), cardPaths.end());

    for (const auto& cardPath : cardPaths) {
        const std::string name = cardPath.filename().string();
        const fs::path dev = cardPath / "device";
        if (!fs::exists(dev, ec)) {
            continue;
        }

        GpuSample g;
        const std::string vendorHex = stripHexPrefix(readFileDynamic((dev / "vendor").string(), 32));
        const std::string deviceHex = stripHexPrefix(readFileDynamic((dev / "device").string(), 32));
        g.vendor = "0x" + vendorHex;
        g.pciId = (!vendorHex.empty() && !deviceHex.empty()) ? (vendorHex + ":" + deviceHex) : g.vendor;

        const std::string ueventText = readFileDynamic((dev / "uevent").string(), 4096);
        std::string_view usv(ueventText);
        while (!usv.empty()) {
            const size_t nl = usv.find('\n');
            const std::string_view line = (nl == std::string_view::npos) ? usv : usv.substr(0, nl);
            usv = (nl == std::string_view::npos) ? std::string_view{} : usv.substr(nl + 1);
            if (line.starts_with("DRIVER=")) {
                g.driver.assign(line.substr(7));
            } else if (line.starts_with("PCI_SLOT_NAME=")) {
                g.busId.assign(line.substr(14));
            }
        }
        if (g.pciId.empty() || g.pciId == "0x") {
            g.pciId = g.busId;
        }

        if (vendorHex == "1002") g.name = "AMD GPU";
        else if (vendorHex == "10de") g.name = "NVIDIA GPU";
        else if (vendorHex == "8086") g.name = "Intel GPU";
        else g.name = name;
        g.displayName = g.name;
        g.fullName = g.busId.empty() ? g.name : (g.name + " (" + g.busId + ")");

        const std::string powerState = trimCopy(readFileDynamic((dev / "power/runtime_status").string(), 32));
        if (powerState == "suspended") {
            g.state = "suspended";
        } else {
            g.state = "active";
        }

        if (!hasFilter || !gpuMatchesFilter(g, pciIds) || g.state == "suspended") {
            out.push_back(std::move(g));
            continue;
        }

        uint64_t val = 0;
        if (parseU64(readFileDynamic((dev / "gpu_busy_percent").string(), 32), val)) {
            g.usage = static_cast<double>(val);
        }
        if (parseU64(readFileDynamic((dev / "mem_busy_percent").string(), 32), val)) {
            g.memoryBusy = static_cast<double>(val);
        }
        if (parseU64(readFileDynamic((dev / "mem_info_vram_used").string(), 64), val)) {
            g.memoryUsed = val / 1024ULL;
        }
        if (parseU64(readFileDynamic((dev / "mem_info_vram_total").string(), 64), val)) {
            g.memoryTotal = val / 1024ULL;
        }
        if (parseU64(readFileDynamic((dev / "mem_info_gtt_used").string(), 64), val)) {
            g.gttUsed = val / 1024ULL;
        }
        if (parseU64(readFileDynamic((dev / "mem_info_gtt_total").string(), 64), val)) {
            g.gttTotal = val / 1024ULL;
        }

        std::optional<double> maxSclk, maxMclk;
        if (auto c = parseActiveDpmClockMhz((dev / "pp_dpm_sclk").string(), &maxSclk)) {
            g.coreClock = *c;
        }
        g.coreClockMax = maxSclk;
        if (auto m = parseActiveDpmClockMhz((dev / "pp_dpm_mclk").string(), &maxMclk)) {
            g.memoryClock = *m;
        }
        g.memoryClockMax = maxMclk;

        // Intel i915 / xe frequency sysfs fallback
        if (!g.coreClock.has_value()) {
            const fs::path gt0 = cardPath / "gt/gt0";
            if (parseU64(readFileDynamic((cardPath / "gt_act_freq_mhz").string(), 32), val) ||
                parseU64(readFileDynamic((gt0 / "rps_act_freq_mhz").string(), 32), val)) {
                g.coreClock = static_cast<double>(val);
            }
            if (parseU64(readFileDynamic((cardPath / "gt_max_freq_mhz").string(), 32), val) ||
                parseU64(readFileDynamic((gt0 / "rps_max_freq_mhz").string(), 32), val)) {
                g.coreClockMax = static_cast<double>(val);
            }
        }

        auto applySensorList = [&](const std::vector<SensorSample>& list, bool matchDevice) {
            for (const auto& s : list) {
                if (matchDevice && !equalsIgnoreCase(s.device, g.busId)) {
                    continue;
                }
                if (s.kind == "temperature") {
                    const std::string lbl = toLowerCopy(s.label);
                    if (lbl.find("junction") != std::string::npos || lbl.find("hotspot") != std::string::npos) {
                        g.hotspot = s.value;
                    } else if (!g.temperature.has_value() || lbl == "edge" || lbl == "temp1") {
                        g.temperature = s.value;
                    }
                } else if (s.kind == "fan" && !g.fanRpm.has_value()) {
                    g.fanRpm = static_cast<int>(std::llround(s.value));
                } else if (s.kind == "power" && !g.power.has_value()) {
                    g.power = s.value;
                    g.powerLimit = s.max;
                }
            }
        };

        // Device hwmon readings (temperature, hotspot, fan, power)
        if (sensorsPtr == nullptr && !g.busId.empty()) {
            localSensors = sampleSensors();
            sensorsPtr = &localSensors;
        }
        if (sensorsPtr != nullptr && !g.busId.empty()) {
            applySensorList(*sensorsPtr, true);
        }
        if (!g.temperature.has_value() && fs::exists(dev / "hwmon", ec)) {
            std::vector<SensorSample> directSensors;
            for (const auto& hm : fs::directory_iterator(dev / "hwmon", ec)) {
                scanHwmonDir(hm.path(), directSensors);
            }
            applySensorList(directSensors, false);
        }

        // Proprietary NVIDIA sysfs has no telemetry; query nvidia-smi only when an active NVIDIA GPU is monitored.
        if (g.driver == "nvidia" && !g.busId.empty()) {
            const QString smi = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));
            if (!smi.isEmpty()) {
                QProcess proc;
                proc.start(smi,
                           {QStringLiteral("-i"),
                            QString::fromStdString(g.busId),
                            QStringLiteral("--query-gpu=utilization.gpu,utilization.memory,utilization.encoder,utilization.decoder,temperature.gpu,memory.used,memory.total,clocks.current.graphics,clocks.max.graphics,clocks.current.memory,clocks.max.memory,power.draw,power.limit,fan.speed"),
                            QStringLiteral("--format=csv,noheader,nounits")});
                if (proc.waitForFinished(1200) && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
                    const QString line = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
                    const QStringList cols = line.split(QLatin1Char(','));
                    auto optD = [&](int idx) -> std::optional<double> {
                        if (idx >= cols.size()) return std::nullopt;
                        bool ok = false;
                        const double v = cols[idx].trimmed().toDouble(&ok);
                        return ok ? std::optional<double>(v) : std::nullopt;
                    };
                    if (auto u = optD(0)) g.usage = *u;
                    if (auto mb = optD(1)) g.memoryBusy = *mb;
                    if (auto enc = optD(2)) g.encoderUsage = *enc;
                    if (auto dec = optD(3)) g.decoderUsage = *dec;
                    if (auto t = optD(4)) g.temperature = *t;
                    if (auto mu = optD(5)) g.memoryUsed = static_cast<uint64_t>(*mu) * 1024ULL;
                    if (auto mt = optD(6)) g.memoryTotal = static_cast<uint64_t>(*mt) * 1024ULL;
                    if (auto cc = optD(7)) g.coreClock = *cc;
                    if (auto cm = optD(8)) g.coreClockMax = *cm;
                    if (auto mc = optD(9)) g.memoryClock = *mc;
                    if (auto mm = optD(10)) g.memoryClockMax = *mm;
                    if (auto pw = optD(11)) g.power = *pw;
                    if (auto pl = optD(12)) g.powerLimit = *pl;
                    if (auto fs = optD(13)) g.fanPercent = *fs;
                }
            }
        }

        out.push_back(std::move(g));
    }

    return out;
}

double SystemMonitors::readCpuFreqMhz() const {
    const std::string text = readFileDynamic(procRoot_ + "/cpuinfo", 1024 * 1024);
    std::string_view sv(text);
    double sum = 0.0;
    int count = 0;
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
        if (line.starts_with("cpu MHz")) {
            const size_t colon = line.find(':');
            if (colon != std::string_view::npos) {
                std::string tmp(trimView(line.substr(colon + 1)));
                sum += std::strtod(tmp.c_str(), nullptr);
                ++count;
            }
        }
    }
    return count > 0 ? (sum / static_cast<double>(count)) : 0.0;
}

double SystemMonitors::readCpuTempCelsius(const std::vector<SensorSample>* cachedSensors) const {
    std::vector<SensorSample> local;
    const std::vector<SensorSample>* list = cachedSensors;
    if (list == nullptr) {
        local = sampleSensors();
        list = &local;
    }
    double bestCpu = 0.0;
    for (const auto& s : *list) {
        if (s.kind != "temperature") continue;
        if (s.chip == "k10temp" || s.chip == "coretemp" || s.chip == "zenpower" || s.chip == "cpu_thermal") {
            bestCpu = std::max(bestCpu, s.value);
        }
    }
    if (bestCpu > 0.0) {
        return bestCpu;
    }

    std::error_code ec;
    const fs::path thermal = fs::path(sysRoot_) / "class/thermal";
    if (!fs::exists(thermal, ec)) {
        return 0.0;
    }
    double best = 0.0;
    for (const auto& entry : fs::directory_iterator(thermal, ec)) {
        if (!entry.path().filename().string().starts_with("thermal_zone")) {
            continue;
        }
        int64_t milliC = 0;
        if (parseI64(readFileDynamic((entry.path() / "temp").string(), 32), milliC) && milliC > 0) {
            best = std::max(best, static_cast<double>(milliC) / 1000.0);
        }
    }
    return best;
}

}  // namespace dms::dgop
