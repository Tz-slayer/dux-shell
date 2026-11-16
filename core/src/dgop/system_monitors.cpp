#include "dgop/system_monitors.hpp"

#include <QDateTime>

#include <dirent.h>
#include <pwd.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace dms::dgop {

namespace {

std::string readText(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string trimCopy(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
        ++start;
    }
    return s.substr(start);
}

bool parseU64(std::string_view sv, uint64_t& out) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1);
    }
    if (sv.empty()) {
        return false;
    }
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc{};
}

uint64_t readTotalCpuTicks(const std::string& procRoot) {
    std::ifstream in(procRoot + "/stat");
    std::string line;
    if (!std::getline(in, line) || !line.starts_with("cpu ")) {
        return 0;
    }
    std::istringstream iss(line.substr(4));
    uint64_t sum = 0;
    uint64_t val = 0;
    while (iss >> val) {
        sum += val;
    }
    return sum;
}

std::string resolveUsername(uid_t uid) {
    struct passwd pwd {};
    struct passwd* result = nullptr;
    std::string buf(1024, '\0');
    if (::getpwuid_r(uid, &pwd, buf.data(), buf.size(), &result) == 0 && result != nullptr) {
        return result->pw_name;
    }
    return std::to_string(uid);
}

std::optional<ProcessSample> parseProcPid(
    const std::string& procRoot, int32_t pid, uint64_t totalMemKb, double cpuScalePct) {
    const std::string base = procRoot + "/" + std::to_string(pid);
    const std::string statText = readText(base + "/stat");
    if (statText.empty()) {
        return std::nullopt;
    }
    const size_t lparen = statText.find('(');
    const size_t rparen = statText.rfind(')');
    if (lparen == std::string::npos || rparen == std::string::npos || rparen <= lparen) {
        return std::nullopt;
    }

    ProcessSample ps;
    ps.pid = pid;
    ps.command = statText.substr(lparen + 1, rparen - lparen - 1);

    std::istringstream iss(statText.substr(rparen + 2));
    char stateCh = 'S';
    int32_t ppid = 0;
    long pgrp = 0, session = 0, tty = 0, tpgid = 0;
    unsigned long flags = 0, minflt = 0, cminflt = 0, majflt = 0, cmajflt = 0;
    uint64_t utime = 0, stime = 0;
    long cutime = 0, cstime = 0, priority = 0, niceVal = 0, numThreads = 0, itreal = 0;
    uint64_t startTime = 0;
    if (!(iss >> stateCh >> ppid >> pgrp >> session >> tty >> tpgid >> flags >> minflt >> cminflt >> majflt >>
          cmajflt >> utime >> stime >> cutime >> cstime >> priority >> niceVal >> numThreads >> itreal >>
          startTime)) {
        return std::nullopt;
    }
    ps.ppid = ppid;
    ps.status = std::string(1, stateCh);
    ps.pticks = utime + stime;
    ps.nice = static_cast<int>(niceVal);
    ps.threads = static_cast<int>(numThreads);
    ps.startTime = startTime;
    ps.cpu = cpuScalePct;

    std::ifstream statusIn(base + "/status");
    std::string line;
    uid_t uid = 0;
    while (std::getline(statusIn, line)) {
        if (line.rfind("Uid:", 0) == 0) {
            std::istringstream us(line.substr(4));
            us >> uid;
        } else if (line.rfind("VmRSS:", 0) == 0) {
            std::istringstream rs(line.substr(6));
            rs >> ps.rssKb;
        } else if (line.rfind("Threads:", 0) == 0 && ps.threads == 0) {
            std::istringstream ts(line.substr(8));
            ts >> ps.threads;
        }
    }
    ps.memoryKb = ps.rssKb;
    if (totalMemKb > 0) {
        ps.memoryPercent = (static_cast<double>(ps.memoryKb) / static_cast<double>(totalMemKb)) * 100.0;
    }
    ps.username = resolveUsername(uid);

    std::string cmdline = readText(base + "/cmdline");
    if (!cmdline.empty()) {
        for (char& c : cmdline) {
            if (c == '\0') {
                c = ' ';
            }
        }
        ps.fullCommand = trimCopy(std::move(cmdline));
    } else {
        ps.fullCommand = ps.command;
    }
    std::error_code ec;
    const fs::path exe = fs::read_symlink(base + "/exe", ec);
    if (!ec) {
        ps.executablePath = exe.string();
    }
    return ps;
}

}  // namespace

SystemMonitors::SystemMonitors(std::string procRoot, std::string sysRoot)
    : procRoot_(std::move(procRoot)), sysRoot_(std::move(sysRoot)) {}

std::string SystemMonitors::formatSizeHuman(uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "K", "M", "G", "T", "P"};
    double val = static_cast<double>(bytes);
    size_t idx = 0;
    while (val >= 1024.0 && idx < 5) {
        val /= 1024.0;
        ++idx;
    }
    std::ostringstream oss;
    if (val >= 100.0 || idx == 0) {
        oss << static_cast<uint64_t>(std::llround(val)) << kUnits[idx];
    } else {
        oss.setf(std::ios::fixed);
        oss.precision(1);
        oss << val << kUnits[idx];
    }
    return oss.str();
}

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
        const std::string iface = trimCopy(std::string(line.substr(0, colon)));
        if (iface.empty() || iface == "lo") {
            continue;
        }
        std::istringstream iss{std::string(line.substr(colon + 1))};
        uint64_t rxBytes = 0, txBytes = 0, dummy = 0;
        if (!(iss >> rxBytes >> dummy >> dummy >> dummy >> dummy >> dummy >> dummy >> dummy >> txBytes)) {
            continue;
        }
        out.push_back({iface, rxBytes, txBytes});
    }
    return out;
}

std::vector<DiskStatSample> SystemMonitors::parseProcDiskstats(std::string_view text) {
    std::vector<DiskStatSample> out;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
        text = (nl == std::string_view::npos) ? std::string_view{} : text.substr(nl + 1);
        std::istringstream iss{std::string(line)};
        int major = 0, minor = 0;
        std::string dev;
        uint64_t rComp = 0, rMerged = 0, rSectors = 0, rMs = 0;
        uint64_t wComp = 0, wMerged = 0, wSectors = 0;
        if (!(iss >> major >> minor >> dev >> rComp >> rMerged >> rSectors >> rMs >> wComp >> wMerged >> wSectors)) {
            continue;
        }
        if (dev.starts_with("loop") || dev.starts_with("ram")) {
            continue;
        }
        out.push_back({dev, rSectors, wSectors});
    }
    return out;
}

std::vector<NetIfaceSample> SystemMonitors::sampleNetwork() const {
    return parseProcNetDev(readText(procRoot_ + "/net/dev"));
}

std::vector<DiskStatSample> SystemMonitors::sampleDisk() const {
    return parseProcDiskstats(readText(procRoot_ + "/diskstats"));
}

std::vector<DiskMountSample> SystemMonitors::sampleDiskMounts() const {
    std::vector<DiskMountSample> out;
    std::ifstream in(procRoot_ + "/self/mounts");
    std::string line;
    std::vector<std::string> seenMounts;
    while (std::getline(in, line)) {
        std::istringstream iss(line);
        std::string dev, mount, fstype;
        if (!(iss >> dev >> mount >> fstype)) {
            continue;
        }
        if (!dev.starts_with("/dev/") && fstype != "btrfs" && fstype != "zfs") {
            continue;
        }
        if (std::find(seenMounts.begin(), seenMounts.end(), mount) != seenMounts.end()) {
            continue;
        }
        seenMounts.push_back(mount);

        struct statvfs sv {};
        if (::statvfs(mount.c_str(), &sv) != 0 || sv.f_blocks == 0) {
            continue;
        }
        const uint64_t total = static_cast<uint64_t>(sv.f_blocks) * sv.f_frsize;
        const uint64_t avail = static_cast<uint64_t>(sv.f_bavail) * sv.f_frsize;
        const uint64_t free = static_cast<uint64_t>(sv.f_bfree) * sv.f_frsize;
        const uint64_t used = (total > free) ? (total - free) : 0;
        const double pct = (total > 0) ? (static_cast<double>(used) / static_cast<double>(total)) * 100.0 : 0.0;

        DiskMountSample m;
        m.device = dev;
        m.mount = mount;
        m.fstype = fstype;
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

SystemInfoSample SystemMonitors::sampleSystem() const {
    SystemInfoSample s;
    const std::string uptimeText = readText(procRoot_ + "/uptime");
    if (!uptimeText.empty()) {
        std::istringstream us(uptimeText);
        double upSec = 0.0;
        if (us >> upSec) {
            const int64_t bootEpoch = QDateTime::currentSecsSinceEpoch() - static_cast<int64_t>(upSec);
            s.boottime = QDateTime::fromSecsSinceEpoch(bootEpoch).toString(Qt::ISODate).toStdString();
        }
    }
    const std::string loadText = readText(procRoot_ + "/loadavg");
    if (!loadText.empty()) {
        std::istringstream ls(loadText);
        std::string l1, l5, l15, runFrac;
        if (ls >> l1 >> l5 >> l15 >> runFrac) {
            s.loadavg = l1 + " " + l5 + " " + l15;
            const size_t slash = runFrac.find('/');
            if (slash != std::string::npos) {
                uint64_t threads = 0;
                if (parseU64(std::string_view(runFrac).substr(slash + 1), threads)) {
                    s.threads = static_cast<int>(threads);
                }
            }
        }
    }
    const std::string fileNr = readText(procRoot_ + "/sys/fs/file-nr");
    if (!fileNr.empty()) {
        std::istringstream fsStream(fileNr);
        fsStream >> s.openFiles;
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
    std::ifstream osIn("/etc/os-release");
    std::string line;
    while (std::getline(osIn, line)) {
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            std::string val = line.substr(12);
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            hw.distro = std::move(val);
            break;
        }
    }
    hw.initSystem = trimCopy(readText(procRoot_ + "/1/comm"));
    hw.motherboard = trimCopy(readText(sysRoot_ + "/class/dmi/id/board_name"));
    hw.biosVersion = trimCopy(readText(sysRoot_ + "/class/dmi/id/bios_version"));
    return hw;
}

std::vector<GpuSample> SystemMonitors::sampleGpus(const std::vector<std::string>&) const {
    std::vector<GpuSample> out;
    std::error_code ec;
    const fs::path drmDir = fs::path(sysRoot_) / "class/drm";
    if (!fs::exists(drmDir, ec)) {
        return out;
    }
    for (const auto& entry : fs::directory_iterator(drmDir, ec)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("card") || name.find('-') != std::string::npos) {
            continue;
        }
        const fs::path dev = entry.path() / "device";
        if (!fs::exists(dev, ec)) {
            continue;
        }
        GpuSample g;
        g.vendor = trimCopy(readText((dev / "vendor").string()));
        const fs::path uevent = dev / "uevent";
        std::ifstream uin(uevent);
        std::string line;
        while (std::getline(uin, line)) {
            if (line.rfind("DRIVER=", 0) == 0) {
                g.driver = line.substr(7);
            } else if (line.rfind("PCI_SLOT_NAME=", 0) == 0) {
                g.pciId = line.substr(14);
            }
        }
        if (g.vendor == "0x1002") {
            g.name = "AMD GPU";
        } else if (g.vendor == "0x10de") {
            g.name = "NVIDIA GPU";
        } else if (g.vendor == "0x8086") {
            g.name = "Intel GPU";
        } else {
            g.name = name;
        }
        g.displayName = g.name;
        g.fullName = g.pciId.empty() ? g.name : (g.name + " (" + g.pciId + ")");

        uint64_t val = 0;
        if (parseU64(readText((dev / "gpu_busy_percent").string()), val)) {
            g.usage = static_cast<double>(val);
        }
        if (parseU64(readText((dev / "mem_info_vram_used").string()), val)) {
            g.memoryUsed = val / (1024 * 1024);
        }
        if (parseU64(readText((dev / "mem_info_vram_total").string()), val)) {
            g.memoryTotal = val / (1024 * 1024);
        }
        out.push_back(std::move(g));
    }
    return out;
}

double SystemMonitors::readCpuFreqMhz() const {
    std::ifstream in(procRoot_ + "/cpuinfo");
    std::string line;
    double sum = 0.0;
    int count = 0;
    while (std::getline(in, line)) {
        if (line.rfind("cpu MHz", 0) == 0) {
            const size_t colon = line.find(':');
            if (colon != std::string::npos) {
                sum += std::strtod(line.c_str() + colon + 1, nullptr);
                ++count;
            }
        }
    }
    return count > 0 ? (sum / static_cast<double>(count)) : 0.0;
}

double SystemMonitors::readCpuTempCelsius() const {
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
        uint64_t milliC = 0;
        if (parseU64(readText((entry.path() / "temp").string()), milliC)) {
            best = std::max(best, static_cast<double>(milliC) / 1000.0);
        }
    }
    return best;
}

std::vector<ProcessSample> SystemMonitors::sampleProcesses(
    uint64_t totalMemKb,
    std::string_view sortBy,
    int limit,
    bool enableCpu,
    std::string_view,
    std::string& cursorOut) {
    const uint64_t totalTicks = readTotalCpuTicks(procRoot_);
    std::lock_guard lock(procMu_);
    const uint64_t totalDelta = (totalTicks > prevTotalCpuTicks_) ? (totalTicks - prevTotalCpuTicks_) : 0;

    std::vector<ProcessSample> out;
    std::unordered_map<int32_t, uint64_t> currTicks;
    std::unordered_map<int32_t, int> childCounts;

    if (DIR* dir = ::opendir(procRoot_.c_str())) {
        while (struct dirent* ent = ::readdir(dir)) {
            if (ent->d_name[0] < '1' || ent->d_name[0] > '9') {
                continue;
            }
            uint64_t pidVal = 0;
            if (!parseU64(ent->d_name, pidVal) || pidVal == 0) {
                continue;
            }
            const int32_t pid = static_cast<int32_t>(pidVal);
            auto ps = parseProcPid(procRoot_, pid, totalMemKb, 0.0);
            if (!ps.has_value()) {
                continue;
            }
            if (enableCpu && totalDelta > 0) {
                auto prevIt = prevProcTicks_.find(pid);
                if (prevIt != prevProcTicks_.end() && ps->pticks >= prevIt->second) {
                    ps->cpu = (static_cast<double>(ps->pticks - prevIt->second) / static_cast<double>(totalDelta)) *
                              100.0;
                }
            }
            currTicks[pid] = ps->pticks;
            ++childCounts[ps->ppid];
            out.push_back(std::move(*ps));
        }
        ::closedir(dir);
    }

    for (auto& ps : out) {
        auto it = childCounts.find(ps.pid);
        if (it != childCounts.end()) {
            ps.childCount = it->second;
        }
    }

    prevProcTicks_ = std::move(currTicks);
    prevTotalCpuTicks_ = totalTicks;
    cursorOut = std::to_string(totalTicks);

    if (sortBy == "memory") {
        std::sort(out.begin(), out.end(), [](const ProcessSample& a, const ProcessSample& b) {
            return a.memoryKb > b.memoryKb;
        });
    } else if (sortBy == "pid") {
        std::sort(out.begin(), out.end(), [](const ProcessSample& a, const ProcessSample& b) { return a.pid < b.pid; });
    } else {
        std::sort(out.begin(), out.end(), [](const ProcessSample& a, const ProcessSample& b) {
            if (a.cpu != b.cpu) {
                return a.cpu > b.cpu;
            }
            return a.memoryKb > b.memoryKb;
        });
    }

    if (limit > 0 && static_cast<int>(out.size()) > limit) {
        out.resize(static_cast<size_t>(limit));
    }
    return out;
}

std::optional<ProcessSample> SystemMonitors::sampleSingleProcess(int32_t pid, uint64_t totalMemKb) const {
    return parseProcPid(procRoot_, pid, totalMemKb, 0.0);
}

void SystemMonitors::serializeHardware(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const HardwareInfoSample& hw) {
    doc.addStr(obj, "hostname", hw.hostname);
    doc.addStr(obj, "kernel", hw.kernel);
    doc.addStr(obj, "distro", hw.distro);
    doc.addStr(obj, "arch", hw.arch);
    doc.addStr(obj, "initSystem", hw.initSystem);
    yyjson_mut_val* bios = doc.newObj();
    doc.addStr(bios, "motherboard", hw.motherboard);
    doc.addStr(bios, "version", hw.biosVersion);
    doc.addVal(obj, "bios", bios);
}

void SystemMonitors::serializeGpus(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const std::vector<GpuSample>& gpus) {
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& g : gpus) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "pciId", g.pciId);
        doc.addStr(item, "vendor", g.vendor);
        doc.addStr(item, "name", g.name);
        doc.addStr(item, "displayName", g.displayName);
        doc.addStr(item, "fullName", g.fullName);
        doc.addStr(item, "driver", g.driver);
        doc.addStr(item, "state", g.state);
        doc.addDouble(item, "usage", g.usage);
        doc.addDouble(item, "temperature", g.temperature);
        doc.addUInt(item, "memoryUsed", g.memoryUsed);
        doc.addUInt(item, "memoryTotal", g.memoryTotal);
        doc.arrAddVal(arr, item);
    }
    doc.addVal(obj, "gpus", arr);
    doc.addStaticStr(obj, "cursor", "");
}

void SystemMonitors::serializeProcess(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ProcessSample& p) {
    doc.addInt(obj, "pid", p.pid);
    doc.addInt(obj, "ppid", p.ppid);
    doc.addDouble(obj, "cpu", p.cpu);
    doc.addDouble(obj, "memoryPercent", p.memoryPercent);
    doc.addUInt(obj, "memoryKB", p.memoryKb);
    doc.addUInt(obj, "rssKB", p.rssKb);
    doc.addStr(obj, "command", p.command);
    doc.addStr(obj, "fullCommand", p.fullCommand);
    doc.addStr(obj, "executablePath", p.executablePath);
    doc.addStr(obj, "username", p.username);
    doc.addInt(obj, "childCount", p.childCount);
    doc.addUInt(obj, "pticks", p.pticks);
    doc.addStr(obj, "status", p.status);
    doc.addInt(obj, "threads", p.threads);
    doc.addInt(obj, "nice", p.nice);
    doc.addUInt(obj, "startTime", p.startTime);
}

}  // namespace dms::dgop
