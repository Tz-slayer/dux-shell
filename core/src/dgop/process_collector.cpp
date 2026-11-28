#include "dgop/process_collector.hpp"

#include "dgop/net_diag.hpp"
#include "dgop/proc_helpers.hpp"

#include <dirent.h>
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

namespace dms::dgop {

namespace {

constexpr size_t kMaxProcRemotes = 32;

uint64_t readTotalCpuTicks(const std::string& procRoot, uint64_t& bootEpochOut) {
    bootEpochOut = 0;
    const std::string text = readFileDynamic(procRoot + "/stat", 32768);
    if (text.empty()) {
        return 0;
    }
    uint64_t sum = 0;
    std::string_view sv(text);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
        if (line.starts_with("cpu ")) {
            line.remove_prefix(4);
            uint64_t val = 0;
            while (parseNextU64(line, val)) {
                sum += val;
            }
        } else if (line.starts_with("btime ")) {
            parseU64(line.substr(6), bootEpochOut);
        }
    }
    return sum;
}

std::string basenameView(std::string_view path) noexcept {
    const size_t slash = path.rfind('/');
    return std::string((slash == std::string_view::npos) ? path : path.substr(slash + 1));
}

struct ParsedStatExtra {
    int32_t pgrp = 0;
    uint64_t session = 0;
    uint64_t ttyNr = 0;
    int32_t tpgid = 0;
    uint64_t minorFaults = 0;
    uint64_t majorFaults = 0;
    uint64_t utime = 0;
    uint64_t stime = 0;
    int64_t priority = 0;
    uint64_t vsizeBytes = 0;
    int lastCpu = 0;
};

bool parseProcStatFile(
    const std::string& statPath,
    int32_t pid,
    uint64_t bootEpochSec,
    long clkTck,
    ProcessSample& psOut,
    ParsedStatExtra& extraOut) {
    std::array<char, 4096> buf{};
    size_t len = 0;
    if (!readSmallFd(statPath.c_str(), buf.data(), buf.size(), len) || len == 0) {
        return false;
    }
    const std::string_view statText(buf.data(), len);
    const size_t lparen = statText.find('(');
    const size_t rparen = statText.rfind(')');
    if (lparen == std::string_view::npos || rparen == std::string_view::npos || rparen <= lparen ||
        rparen + 2 >= statText.size()) {
        return false;
    }

    psOut.pid = pid;
    psOut.command.assign(statText.substr(lparen + 1, rparen - lparen - 1));

    std::string_view rest = statText.substr(rparen + 2);
    const std::string_view stTok = nextWsToken(rest);
    if (stTok.empty()) {
        return false;
    }
    psOut.status.assign(stTok.substr(0, 1));

    int64_t ppid = 0, pgrp = 0, sess = 0, tpgid = 0, niceVal = 0, numThreads = 0;
    uint64_t ttyNr = 0, flags = 0, minflt = 0, cminflt = 0, majflt = 0, cmajflt = 0;
    uint64_t utime = 0, stime = 0, cutime = 0, cstime = 0, prio = 0, itreal = 0, startTicks = 0, vsize = 0;

    if (!parseNextI64(rest, ppid) || !parseNextI64(rest, pgrp) || !parseNextI64(rest, sess) ||
        !parseNextU64(rest, ttyNr) || !parseNextI64(rest, tpgid) || !parseNextU64(rest, flags) ||
        !parseNextU64(rest, minflt) || !parseNextU64(rest, cminflt) || !parseNextU64(rest, majflt) ||
        !parseNextU64(rest, cmajflt) || !parseNextU64(rest, utime) || !parseNextU64(rest, stime) ||
        !parseNextU64(rest, cutime) || !parseNextU64(rest, cstime) || !parseNextU64(rest, prio) ||
        !parseNextI64(rest, niceVal) || !parseNextI64(rest, numThreads) || !parseNextU64(rest, itreal) ||
        !parseNextU64(rest, startTicks) || !parseNextU64(rest, vsize)) {
        return false;
    }

    // Read up to field 39 (processor = 16 more tokens after vsize field 23).
    int64_t lastCpu = 0;
    bool hasLastCpu = true;
    for (int f = 24; f <= 38; ++f) {
        if (nextWsToken(rest).empty()) {
            hasLastCpu = false;
            break;
        }
    }
    if (hasLastCpu && parseNextI64(rest, lastCpu)) {
        extraOut.lastCpu = static_cast<int>(lastCpu);
    }

    psOut.ppid = static_cast<int32_t>(ppid);
    psOut.pticks = utime + stime;
    psOut.nice = static_cast<int>(niceVal);
    psOut.threads = static_cast<int>(numThreads);
    if (bootEpochSec > 0 && clkTck > 0) {
        psOut.startTime = bootEpochSec + (startTicks / static_cast<uint64_t>(clkTck));
    } else {
        psOut.startTime = startTicks;
    }

    extraOut.pgrp = static_cast<int32_t>(pgrp);
    extraOut.session = static_cast<uint64_t>(std::max<int64_t>(0, sess));
    extraOut.ttyNr = ttyNr;
    extraOut.tpgid = static_cast<int32_t>(tpgid);
    extraOut.minorFaults = minflt;
    extraOut.majorFaults = majflt;
    extraOut.utime = utime;
    extraOut.stime = stime;
    extraOut.priority = static_cast<int64_t>(prio);
    extraOut.vsizeBytes = vsize;
    return true;
}

struct ParsedStatusInfo {
    uint32_t ruid = 0;
    uint32_t euid = 0;
    uint32_t suid = 0;
    uint32_t rgid = 0;
    uint32_t egid = 0;
    uint32_t sgid = 0;
    uint64_t vmRssKb = 0;
    uint64_t rssAnonKb = 0;
    uint64_t rssFileKb = 0;
    uint64_t rssShmemKb = 0;
    uint64_t vmHwmKb = 0;
    uint64_t vmSizeKb = 0;
    uint64_t vmSwapKb = 0;
    bool hasVmSwap = false;
    uint64_t capEff = 0;
    uint64_t volSwitches = 0;
    uint64_t involSwitches = 0;
    bool hasSwitches = false;
    int threads = 0;
};

ParsedStatusInfo parseProcStatusFile(const std::string& statusPath, bool fullDetail) {
    ParsedStatusInfo st;
    const std::string text = readFileDynamic(statusPath, fullDetail ? 32768 : 8192);
    if (text.empty()) {
        return st;
    }
    std::string_view sv(text);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);

        if (line.starts_with("Uid:")) {
            std::string_view v = line.substr(4);
            uint64_t r = 0, e = 0, s = 0;
            if (parseNextU64(v, r)) st.ruid = static_cast<uint32_t>(r);
            if (parseNextU64(v, e)) st.euid = static_cast<uint32_t>(e);
            if (parseNextU64(v, s)) st.suid = static_cast<uint32_t>(s);
        } else if (line.starts_with("Gid:")) {
            std::string_view v = line.substr(4);
            uint64_t r = 0, e = 0, s = 0;
            if (parseNextU64(v, r)) st.rgid = static_cast<uint32_t>(r);
            if (parseNextU64(v, e)) st.egid = static_cast<uint32_t>(e);
            if (parseNextU64(v, s)) st.sgid = static_cast<uint32_t>(s);
        } else if (line.starts_with("VmRSS:")) {
            std::string_view v = line.substr(6);
            parseNextU64(v, st.vmRssKb);
        } else if (line.starts_with("Threads:")) {
            std::string_view v = line.substr(8);
            uint64_t t = 0;
            if (parseNextU64(v, t)) st.threads = static_cast<int>(t);
        } else if (fullDetail) {
            if (line.starts_with("RssAnon:")) {
                std::string_view v = line.substr(8);
                parseNextU64(v, st.rssAnonKb);
            } else if (line.starts_with("RssFile:")) {
                std::string_view v = line.substr(8);
                parseNextU64(v, st.rssFileKb);
            } else if (line.starts_with("RssShmem:")) {
                std::string_view v = line.substr(9);
                parseNextU64(v, st.rssShmemKb);
            } else if (line.starts_with("VmHWM:")) {
                std::string_view v = line.substr(6);
                parseNextU64(v, st.vmHwmKb);
            } else if (line.starts_with("VmSize:")) {
                std::string_view v = line.substr(7);
                parseNextU64(v, st.vmSizeKb);
            } else if (line.starts_with("VmSwap:")) {
                std::string_view v = line.substr(7);
                if (parseNextU64(v, st.vmSwapKb)) st.hasVmSwap = true;
            } else if (line.starts_with("CapEff:")) {
                const std::string_view hex = trimView(line.substr(7));
                std::from_chars(hex.data(), hex.data() + hex.size(), st.capEff, 16);
            } else if (line.starts_with("voluntary_ctxt_switches:")) {
                std::string_view v = line.substr(24);
                if (parseNextU64(v, st.volSwitches)) st.hasSwitches = true;
            } else if (line.starts_with("nonvoluntary_ctxt_switches:")) {
                std::string_view v = line.substr(27);
                if (parseNextU64(v, st.involSwitches)) st.hasSwitches = true;
            }
        }
    }
    return st;
}

bool readProcIoBytes(const std::string& ioPath, uint64_t& readBytesOut, uint64_t& writeBytesOut) {
    std::array<char, 1024> buf{};
    size_t len = 0;
    if (!readSmallFd(ioPath.c_str(), buf.data(), buf.size(), len) || len == 0) {
        return false;
    }
    bool gotRead = false, gotWrite = false;
    std::string_view sv(buf.data(), len);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
        if (line.starts_with("read_bytes:")) {
            std::string_view v = line.substr(11);
            gotRead = parseNextU64(v, readBytesOut);
        } else if (line.starts_with("write_bytes:")) {
            std::string_view v = line.substr(12);
            gotWrite = parseNextU64(v, writeBytesOut);
        }
    }
    return gotRead && gotWrite;
}

void readProcNetAndFds(
    const std::string& pidBase,
    const SocketMap* sockets,
    bool countFds,
    int& openFilesOut,
    ProcessSample& psOut,
    std::vector<ProcessListenEntry>* listeningOut) {
    const std::string fdDir = pidBase + "/fd";
    DIR* dir = ::opendir(fdDir.c_str());
    if (!dir) {
        return;
    }

    int fdCount = 0;
    std::set<uint64_t> seenInodes;
    int pubConns = 0;
    int locConns = 0;
    bool hasUdp = false;
    uint64_t sumRx = 0;
    uint64_t sumTx = 0;
    bool anyTcpBytes = false;

    while (struct dirent* ent = ::readdir(dir)) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        ++fdCount;
        if (sockets == nullptr) {
            continue;
        }
        const std::string target = readSymlinkTarget(fdDir + "/" + ent->d_name);
        if (!target.starts_with("socket:[") || !target.ends_with("]")) {
            continue;
        }
        uint64_t inode = 0;
        if (!parseU64(std::string_view(target).substr(8, target.size() - 9), inode)) {
            continue;
        }
        if (!seenInodes.insert(inode).second) {
            continue;
        }
        auto it = sockets->find(inode);
        if (it == sockets->end()) {
            continue;
        }
        const SocketEntry& sock = it->second;
        if (sock.listening) {
            if (listeningOut != nullptr) {
                listeningOut->push_back({sock.protocol, sock.localAddr, sock.localPort});
            }
            continue;
        }
        if (sock.remotePort > 0) {
            if (sock.localRemote) {
                ++locConns;
            } else {
                ++pubConns;
            }
            psOut.remotes.push_back({sock.remoteEndpoint, sock.protocol, sock.localRemote});
        }
        if (sock.protocol == "udp") {
            hasUdp = true;
        }
        if (sock.hasByteCounters) {
            anyTcpBytes = true;
            sumRx += sock.rxBytes;
            sumTx += sock.txBytes;
        }
    }
    ::closedir(dir);

    if (countFds) {
        openFilesOut = fdCount;
    }
    if (sockets != nullptr) {
        psOut.connections = pubConns;
        psOut.localConnections = locConns;
        psOut.netPartial = hasUdp;
        if (anyTcpBytes) {
            psOut.hasRawNet = true;
            psOut.rawNetRx = sumRx;
            psOut.rawNetTx = sumTx;
        }
    }
}

void readProcDrmFdinfo(const std::string& pidBase, const std::vector<std::string>& gpuPciIds, ProcessSample& psOut) {
    if (gpuPciIds.empty()) {
        psOut.gpuUnmonitored = true;
        return;
    }
    const std::string fdinfoDir = pidBase + "/fdinfo";
    DIR* dir = ::opendir(fdinfoDir.c_str());
    if (!dir) {
        return;
    }

    uint64_t gpuNs = 0;
    uint64_t videoNs = 0;
    uint64_t vramKb = 0;
    uint64_t gttKb = 0;
    bool foundDrm = false;
    std::set<std::string> seenClients;

    while (struct dirent* ent = ::readdir(dir)) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        const std::string text = readFileDynamic(fdinfoDir + "/" + ent->d_name, 8192);
        if (text.find("drm-driver:") == std::string::npos) {
            continue;
        }
        std::string pdev, clientId;
        uint64_t curGpuNs = 0, curVidNs = 0, curVram = 0, curGtt = 0;

        std::string_view sv(text);
        while (!sv.empty()) {
            const size_t nl = sv.find('\n');
            const std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
            sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);
            const size_t colon = line.find(':');
            if (colon == std::string_view::npos) continue;
            const std::string_view key = line.substr(0, colon);
            std::string_view val = trimView(line.substr(colon + 1));

            if (key == "drm-pdev") {
                pdev = std::string(val);
            } else if (key == "drm-client-id") {
                clientId = std::string(val);
            } else if (key == "drm-engine-gfx" || key == "drm-engine-render" || key == "drm-engine-compute") {
                uint64_t ns = 0;
                if (parseNextU64(val, ns)) curGpuNs += ns;
            } else if (key == "drm-engine-dec" || key == "drm-engine-enc" || key == "drm-engine-video" ||
                       key == "drm-engine-vcn_enc") {
                uint64_t ns = 0;
                if (parseNextU64(val, ns)) curVidNs += ns;
            } else if (key == "drm-memory-vram") {
                uint64_t num = 0;
                if (parseNextU64(val, num)) {
                    const std::string_view unit = nextWsToken(val);
                    if (unit == "MiB") curVram += num * 1024ULL;
                    else if (unit == "GiB") curVram += num * 1024ULL * 1024ULL;
                    else if (unit == "B") curVram += num / 1024ULL;
                    else curVram += num;
                }
            } else if (key == "drm-memory-gtt") {
                uint64_t num = 0;
                if (parseNextU64(val, num)) {
                    const std::string_view unit = nextWsToken(val);
                    if (unit == "MiB") curGtt += num * 1024ULL;
                    else if (unit == "GiB") curGtt += num * 1024ULL * 1024ULL;
                    else if (unit == "B") curGtt += num / 1024ULL;
                    else curGtt += num;
                }
            }
        }

        if (!clientId.empty() && !seenClients.insert(pdev + "#" + clientId).second) {
            continue;
        }
        foundDrm = true;
        gpuNs += curGpuNs;
        videoNs += curVidNs;
        vramKb += curVram;
        gttKb += curGtt;
    }
    ::closedir(dir);

    psOut.gpuUnmonitored = false;
    if (foundDrm) {
        psOut.hasRawGpu = true;
        psOut.rawGpuNs = gpuNs;
        psOut.rawGpuVideoNs = videoNs;
        psOut.vramKb = vramKb;
        psOut.gpuGttKb = gttKb;
    }
}

std::optional<ProcessSandbox> detectSandbox(const std::string& pidBase, std::string_view cgroupText) {
    const std::string envRaw = readFileDynamic(pidBase + "/environ", 65536);
    if (!envRaw.empty()) {
        size_t pos = 0;
        while (pos < envRaw.size()) {
            const size_t nul = envRaw.find('\0', pos);
            const std::string_view kv =
                (nul == std::string::npos) ? std::string_view(envRaw).substr(pos) : std::string_view(envRaw).substr(pos, nul - pos);
            if (kv.starts_with("FLATPAK_ID=")) {
                return ProcessSandbox{"flatpak", std::string(kv.substr(11))};
            }
            if (kv.starts_with("SNAP_NAME=")) {
                return ProcessSandbox{"snap", std::string(kv.substr(10))};
            }
            if (nul == std::string::npos) break;
            pos = nul + 1;
        }
    }
    if (cgroupText.find("app-flatpak-") != std::string_view::npos) {
        return ProcessSandbox{"flatpak", {}};
    }
    if (cgroupText.find("snap.") != std::string_view::npos) {
        return ProcessSandbox{"snap", {}};
    }
    if (cgroupText.find("docker") != std::string_view::npos || cgroupText.find("libpod-") != std::string_view::npos ||
        cgroupText.find("lxc") != std::string_view::npos) {
        return ProcessSandbox{"container", {}};
    }
    return std::nullopt;
}

const char* schedPolicyName(int policy) noexcept {
    switch (policy & 0xFF) {
    case SCHED_OTHER: return "SCHED_OTHER";
    case SCHED_FIFO: return "SCHED_FIFO";
    case SCHED_RR: return "SCHED_RR";
    case SCHED_BATCH: return "SCHED_BATCH";
    case SCHED_IDLE: return "SCHED_IDLE";
#ifdef SCHED_DEADLINE
    case SCHED_DEADLINE: return "SCHED_DEADLINE";
#endif
    default: return "";
    }
}

void decodeIoPriority(int32_t pid, std::string& classOut, std::optional<int>& levelOut) {
#ifdef SYS_ioprio_get
    constexpr int IOPRIO_WHO_PROCESS = 1;
    const long raw = ::syscall(SYS_ioprio_get, IOPRIO_WHO_PROCESS, pid);
    if (raw < 0) {
        return;
    }
    const int cls = static_cast<int>((raw >> 13) & 0x7);
    const int data = static_cast<int>(raw & 0x1FFF);
    switch (cls) {
    case 0:
        classOut = "none";
        break;
    case 1:
        classOut = "realtime";
        levelOut = data;
        break;
    case 2:
        classOut = "best-effort";
        levelOut = data;
        break;
    case 3:
        classOut = "idle";
        break;
    default:
        break;
    }
#else
    (void)pid;
    (void)classOut;
    (void)levelOut;
#endif
}

// Matches Go dux-gop's addKnown: unknown if either value is absent.
template <typename T>
void addKnown(std::optional<T>& dst, const std::optional<T>& src) {
    if (!dst.has_value() || !src.has_value()) {
        dst.reset();
        return;
    }
    dst = *dst + *src;
}

std::vector<ProcessSample> mergeProcessGroups(std::vector<ProcessSample>& flat, bool wantMembers) {
    std::unordered_map<int32_t, size_t> byPid;
    byPid.reserve(flat.size());
    for (size_t i = 0; i < flat.size(); ++i) {
        byPid[flat[i].pid] = i;
    }

    std::vector<std::vector<size_t>> tree(flat.size());
    for (size_t i = 0; i < flat.size(); ++i) {
        if (auto it = byPid.find(flat[i].ppid); it != byPid.end() && it->second != i) {
            tree[it->second].push_back(i);
        }
    }

    auto sameGroup = [&](size_t parentIdx, size_t childIdx) {
        const auto& p = flat[parentIdx];
        const auto& c = flat[childIdx];
        return !p.executablePath.empty() && p.executablePath == c.executablePath;
    };

    std::vector<bool> folded(flat.size(), false);
    for (size_t i = 0; i < flat.size(); ++i) {
        if (flat[i].executablePath.empty()) {
            continue;
        }
        auto pit = byPid.find(flat[i].ppid);
        if (pit != byPid.end() && pit->second != i && sameGroup(pit->second, i)) {
            folded[i] = true;
        }
    }

    std::vector<ProcessSample> result;
    result.reserve(flat.size());

    for (size_t i = 0; i < flat.size(); ++i) {
        if (folded[i]) {
            continue;
        }
        std::vector<size_t> descendants;
        std::vector<size_t> stack;
        std::set<size_t> visited{i};
        for (size_t c : tree[i]) {
            if (sameGroup(i, c)) {
                stack.push_back(c);
            }
        }
        while (!stack.empty()) {
            const size_t cur = stack.back();
            stack.pop_back();
            if (!visited.insert(cur).second) {
                continue;
            }
            descendants.push_back(cur);
            for (size_t nxt : tree[cur]) {
                if (sameGroup(cur, nxt)) {
                    stack.push_back(nxt);
                }
            }
        }

        // Move flat[i] only after sameGroup() checks have finished reading flat[i].executablePath.
        ProcessSample root = std::move(flat[i]);
        root.childCount = 0;
        root.children.clear();

        if (!descendants.empty()) {
            if (wantMembers) {
                // ProcessesView.qml keeps root's own metrics first at children[0].
                ProcessSample rootOwn = root;
                rootOwn.children.clear();
                rootOwn.childCount = 0;
                root.children.reserve(descendants.size() + 1);
                root.children.push_back(std::move(rootOwn));
            }

            for (size_t idx : descendants) {
                ProcessSample child = flat[idx];
                child.children.clear();
                child.childCount = 0;

                root.cpu += child.cpu;
                root.memoryPercent += child.memoryPercent;
                root.memoryKb += child.memoryKb;
                root.rssKb += child.rssKb;
                root.threads += child.threads;
                root.pticks += child.pticks;
                addKnown(root.gpu, child.gpu);
                if (root.gpu.has_value() && *root.gpu > 100.0) root.gpu = 100.0;
                addKnown(root.gpuVideo, child.gpuVideo);
                if (root.gpuVideo.has_value() && *root.gpuVideo > 100.0) root.gpuVideo = 100.0;
                root.gpuUnmonitored = root.gpuUnmonitored || child.gpuUnmonitored;
                addKnown(root.vramKb, child.vramKb);
                addKnown(root.gpuGttKb, child.gpuGttKb);
                addKnown(root.diskRead, child.diskRead);
                addKnown(root.diskWrite, child.diskWrite);
                addKnown(root.connections, child.connections);
                addKnown(root.localConnections, child.localConnections);
                root.netPartial = root.netPartial || child.netPartial;
                addKnown(root.netRx, child.netRx);
                addKnown(root.netTx, child.netTx);
                if (!child.remotes.empty() && root.remotes.size() < kMaxProcRemotes) {
                    const size_t avail = kMaxProcRemotes - root.remotes.size();
                    const size_t take = std::min(avail, child.remotes.size());
                    root.remotes.insert(
                        root.remotes.end(),
                        child.remotes.begin(),
                        child.remotes.begin() + static_cast<std::ptrdiff_t>(take));
                }

                ++root.childCount;
                if (wantMembers) {
                    root.children.push_back(std::move(child));
                }
            }
        }

        result.push_back(std::move(root));
    }

    return result;
}

}  // namespace

ProcessCollector::ProcessCollector(std::string procRoot) : procRoot_(std::move(procRoot)) {}

bool ProcessCollector::parseProcCursor(std::string_view cursor, CursorState& out) {
    out = {};
    if (cursor.empty()) {
        return false;
    }
    const size_t bar1 = cursor.find('|');
    const size_t bar2 = (bar1 == std::string_view::npos) ? std::string_view::npos : cursor.find('|', bar1 + 1);
    if (bar2 == std::string_view::npos) {
        return false;
    }
    if (!parseU64(cursor.substr(0, bar1), out.tsMs) ||
        !parseU64(cursor.substr(bar1 + 1, bar2 - bar1 - 1), out.totalTicks)) {
        return false;
    }

    std::string_view rest = cursor.substr(bar2 + 1);
    while (!rest.empty()) {
        const size_t comma = rest.find(',');
        std::string_view entry = (comma == std::string_view::npos) ? rest : rest.substr(0, comma);
        rest = (comma == std::string_view::npos) ? std::string_view{} : rest.substr(comma + 1);

        std::array<uint64_t, 8> nums{};
        size_t idx = 0;
        while (idx < 8 && !entry.empty()) {
            const size_t colon = entry.find(':');
            const std::string_view tok = (colon == std::string_view::npos) ? entry : entry.substr(0, colon);
            if (!parseU64(tok, nums[idx++])) {
                break;
            }
            if (colon == std::string_view::npos) break;
            entry.remove_prefix(colon + 1);
        }
        if (idx >= 2 && nums[0] > 0) {
            out.perPid.emplace(
                static_cast<int32_t>(nums[0]),
                PrevPidSample{nums[1], nums[2], nums[3], nums[4], nums[5], nums[6], nums[7]});
        }
    }
    return true;
}

std::string ProcessCollector::formatProcCursor(
    uint64_t tsMs, uint64_t totalTicks, const std::vector<ProcessSample>& rawProcs) {
    std::string out;
    out.reserve(rawProcs.size() * 28 + 32);
    out += std::to_string(tsMs);
    out.push_back('|');
    out += std::to_string(totalTicks);
    out.push_back('|');
    for (size_t i = 0; i < rawProcs.size(); ++i) {
        const auto& p = rawProcs[i];
        if (i > 0) out.push_back(',');
        out += std::to_string(p.pid) + ":" + std::to_string(p.pticks) + ":" + std::to_string(p.rawIoRead) + ":" +
               std::to_string(p.rawIoWrite) + ":" + std::to_string(p.rawNetRx) + ":" + std::to_string(p.rawNetTx) +
               ":" + std::to_string(p.rawGpuNs) + ":" + std::to_string(p.rawGpuVideoNs);
    }
    return out;
}

std::vector<ProcessSample> ProcessCollector::sampleProcesses(
    const ProcessSampleOptions& opts, std::string_view cursorIn, std::string& cursorOut) {
    uint64_t bootEpoch = 0;
    const uint64_t totalTicks = readTotalCpuTicks(procRoot_, bootEpoch);
    const uint64_t nowMs = monotonicNowMs();
    const long clkTck = ::sysconf(_SC_CLK_TCK);

    CursorState parsedCursor;
    const bool usingExternalCursor = parseProcCursor(cursorIn, parsedCursor);

    CursorState prevSnapshot;
    if (usingExternalCursor) {
        prevSnapshot = std::move(parsedCursor);
    } else if (opts.enableCpu || opts.wantIo || opts.wantNet || opts.wantGpu) {
        std::lock_guard lock(mu_);
        prevSnapshot = lastState_;
    }

    const uint64_t totalDelta = (totalTicks > prevSnapshot.totalTicks) ? (totalTicks - prevSnapshot.totalTicks) : 0;
    const double dtSec =
        (prevSnapshot.tsMs > 0 && nowMs > prevSnapshot.tsMs) ? static_cast<double>(nowMs - prevSnapshot.tsMs) / 1000.0 : 0.0;

    std::optional<SocketMap> sockets;
    if (opts.wantNet) {
        sockets = readSocketTable(procRoot_, true);
    }

    std::vector<ProcessSample> rawProcs;
    rawProcs.reserve(256);
    std::unordered_map<uint32_t, std::string> uidCache;
    uidCache.reserve(16);

    if (DIR* dir = ::opendir(procRoot_.c_str())) {
        while (struct dirent* ent = ::readdir(dir)) {
            if (ent->d_name[0] < '1' || ent->d_name[0] > '9') {
                continue;
            }
            uint64_t pidVal = 0;
            if (!parseU64(ent->d_name, pidVal) || pidVal == 0 || pidVal > INT32_MAX) {
                continue;
            }
            const int32_t pid = static_cast<int32_t>(pidVal);
            const std::string pidBase = procRoot_ + "/" + std::to_string(pid);

            ProcessSample ps;
            ParsedStatExtra extra;
            if (!parseProcStatFile(pidBase + "/stat", pid, bootEpoch, clkTck, ps, extra)) {
                continue;
            }

            const ParsedStatusInfo st = parseProcStatusFile(pidBase + "/status", false);
            ps.rssKb = st.vmRssKb;
            ps.memoryKb = ps.rssKb;
            if (ps.threads == 0) {
                ps.threads = st.threads;
            }
            if (opts.totalMemKb > 0) {
                ps.memoryPercent = (static_cast<double>(ps.memoryKb) / static_cast<double>(opts.totalMemKb)) * 100.0;
            }
            ps.username = resolveUsernameCached(st.ruid, uidCache);

            std::string cmdline = readFileDynamic(pidBase + "/cmdline", 65536);
            if (!cmdline.empty()) {
                const size_t firstNul = cmdline.find('\0');
                const std::string_view argv0 =
                    (firstNul == std::string::npos) ? std::string_view(cmdline) : std::string_view(cmdline).substr(0, firstNul);
                const std::string base = basenameView(argv0);
                if (ps.command.size() == 15 && base.starts_with(ps.command) && base.size() <= 64) {
                    ps.command = base;
                }
                for (char& ch : cmdline) {
                    if (ch == '\0') ch = ' ';
                }
                ps.fullCommand = trimCopy(cmdline);
            } else {
                ps.fullCommand = ps.command;
            }
            ps.executablePath = readSymlinkTarget(pidBase + "/exe");

            if (opts.wantIo) {
                uint64_t ioR = 0, ioW = 0;
                if (readProcIoBytes(pidBase + "/io", ioR, ioW)) {
                    ps.hasRawIo = true;
                    ps.rawIoRead = ioR;
                    ps.rawIoWrite = ioW;
                }
            }

            if (opts.wantNet) {
                int dummyFds = 0;
                readProcNetAndFds(pidBase, &(*sockets), false, dummyFds, ps, nullptr);
            }

            if (opts.wantGpu) {
                readProcDrmFdinfo(pidBase, opts.gpuPciIds, ps);
            }

            if (auto pit = prevSnapshot.perPid.find(pid); pit != prevSnapshot.perPid.end()) {
                if (opts.enableCpu && totalDelta > 0 && ps.pticks >= pit->second.pticks) {
                    ps.cpu = (static_cast<double>(ps.pticks - pit->second.pticks) / static_cast<double>(totalDelta)) * 100.0;
                }
                if (dtSec > 0.0) {
                    if (ps.hasRawIo) {
                        ps.diskRead = (ps.rawIoRead >= pit->second.ioRead)
                                          ? static_cast<double>(ps.rawIoRead - pit->second.ioRead) / dtSec
                                          : 0.0;
                        ps.diskWrite = (ps.rawIoWrite >= pit->second.ioWrite)
                                           ? static_cast<double>(ps.rawIoWrite - pit->second.ioWrite) / dtSec
                                           : 0.0;
                    }
                    if (ps.hasRawNet) {
                        ps.netRx = (ps.rawNetRx >= pit->second.netRx)
                                       ? static_cast<double>(ps.rawNetRx - pit->second.netRx) / dtSec
                                       : 0.0;
                        ps.netTx = (ps.rawNetTx >= pit->second.netTx)
                                       ? static_cast<double>(ps.rawNetTx - pit->second.netTx) / dtSec
                                       : 0.0;
                    }
                    if (ps.hasRawGpu) {
                        const double nsDenom = dtSec * 1e9;
                        if (ps.rawGpuNs >= pit->second.gpuNs) {
                            ps.gpu = std::clamp((static_cast<double>(ps.rawGpuNs - pit->second.gpuNs) / nsDenom) * 100.0,
                                                0.0, 100.0);
                        }
                        if (ps.rawGpuVideoNs >= pit->second.gpuVideoNs) {
                            ps.gpuVideo = std::clamp(
                                (static_cast<double>(ps.rawGpuVideoNs - pit->second.gpuVideoNs) / nsDenom) * 100.0, 0.0,
                                100.0);
                        }
                    }
                }
            }

            rawProcs.push_back(std::move(ps));
        }
        ::closedir(dir);
    }

    cursorOut = formatProcCursor(nowMs, totalTicks, rawProcs);

    if (!usingExternalCursor && opts.enableCpu) {
        CursorState nextState;
        nextState.tsMs = nowMs;
        nextState.totalTicks = totalTicks;
        nextState.perPid.reserve(rawProcs.size());
        for (const auto& p : rawProcs) {
            nextState.perPid.emplace(
                p.pid,
                PrevPidSample{p.pticks, p.rawIoRead, p.rawIoWrite, p.rawNetRx, p.rawNetTx, p.rawGpuNs, p.rawGpuVideoNs});
        }
        std::lock_guard lock(mu_);
        lastState_ = std::move(nextState);
    }

    std::vector<ProcessSample> out;
    if (opts.mergeChildren) {
        out = mergeProcessGroups(rawProcs, opts.wantMembers);
    } else {
        out = std::move(rawProcs);
    }

    auto sortTop = [&](auto&& cmp) {
        if (opts.limit > 0 && static_cast<size_t>(opts.limit) < out.size()) {
            std::partial_sort(out.begin(), out.begin() + opts.limit, out.end(), cmp);
            out.resize(static_cast<size_t>(opts.limit));
        } else {
            std::sort(out.begin(), out.end(), cmp);
        }
    };

    if (opts.sortBy == "memory") {
        sortTop([](const ProcessSample& a, const ProcessSample& b) { return a.memoryKb > b.memoryKb; });
    } else if (opts.sortBy == "pid") {
        sortTop([](const ProcessSample& a, const ProcessSample& b) { return a.pid < b.pid; });
    } else if (opts.sortBy == "gpu") {
        sortTop([](const ProcessSample& a, const ProcessSample& b) {
            return a.gpu.value_or(-1.0) > b.gpu.value_or(-1.0);
        });
    } else if (opts.sortBy == "vram") {
        sortTop([](const ProcessSample& a, const ProcessSample& b) {
            return a.vramKb.value_or(0) > b.vramKb.value_or(0);
        });
    } else {
        sortTop([](const ProcessSample& a, const ProcessSample& b) {
            if (a.cpu != b.cpu) return a.cpu > b.cpu;
            return a.memoryKb > b.memoryKb;
        });
    }

    return out;
}

std::optional<std::pair<ProcessSample, ProcessDetailSample>> ProcessCollector::sampleSingleProcess(
    int32_t pid, uint64_t totalMemKb) {
    if (pid <= 0) {
        return std::nullopt;
    }
    const std::string pidBase = procRoot_ + "/" + std::to_string(pid);
    uint64_t bootEpoch = 0;
    const uint64_t totalTicks = readTotalCpuTicks(procRoot_, bootEpoch);
    const long clkTck = ::sysconf(_SC_CLK_TCK);

    ProcessSample ps;
    ParsedStatExtra extra;
    if (!parseProcStatFile(pidBase + "/stat", pid, bootEpoch, clkTck, ps, extra)) {
        return std::nullopt;
    }

    const ParsedStatusInfo st = parseProcStatusFile(pidBase + "/status", true);
    ps.rssKb = st.vmRssKb;
    ps.memoryKb = ps.rssKb;
    if (ps.threads == 0) ps.threads = st.threads;
    if (totalMemKb > 0) {
        ps.memoryPercent = (static_cast<double>(ps.memoryKb) / static_cast<double>(totalMemKb)) * 100.0;
    }

    std::unordered_map<uint32_t, std::string> uidCache, gidCache;
    ps.username = resolveUsernameCached(st.ruid, uidCache);

    std::string cmdline = readFileDynamic(pidBase + "/cmdline", 65536);
    if (!cmdline.empty()) {
        const size_t firstNul = cmdline.find('\0');
        const std::string_view argv0 =
            (firstNul == std::string::npos) ? std::string_view(cmdline) : std::string_view(cmdline).substr(0, firstNul);
        const std::string base = basenameView(argv0);
        if (ps.command.size() == 15 && base.starts_with(ps.command) && base.size() <= 64) {
            ps.command = base;
        }
        for (char& ch : cmdline) {
            if (ch == '\0') ch = ' ';
        }
        ps.fullCommand = trimCopy(cmdline);
    } else {
        ps.fullCommand = ps.command;
    }
    ps.executablePath = readSymlinkTarget(pidBase + "/exe");

    ProcessDetailSample detail;
    detail.uid = st.ruid;
    detail.gid = st.rgid;
    detail.group = resolveGroupnameCached(st.rgid, gidCache);
    detail.rssKb = st.vmRssKb;
    detail.rssAnonKb = st.rssAnonKb;
    detail.rssFileKb = st.rssFileKb;
    detail.rssShmemKb = st.rssShmemKb;
    detail.peakKb = st.vmHwmKb;
    detail.virtualKb = st.vmSizeKb > 0 ? st.vmSizeKb : (extra.vsizeBytes / 1024ULL);
    if (st.hasVmSwap) detail.swapKb = st.vmSwapKb;
    detail.minorFaults = extra.minorFaults;
    detail.majorFaults = extra.majorFaults;
    detail.lastCpu = extra.lastCpu;
    detail.priority = static_cast<int>(extra.priority);
    detail.tty = decodeTtyNr(extra.ttyNr);
    detail.terminal = (extra.ttyNr != 0 && extra.tpgid == extra.pgrp);
    if (clkTck > 0) {
        detail.userTime = static_cast<double>(extra.utime) / static_cast<double>(clkTck);
        detail.systemTime = static_cast<double>(extra.stime) / static_cast<double>(clkTck);
    }
    if (st.hasSwitches) {
        detail.voluntarySwitches = st.volSwitches;
        detail.involuntarySwitches = st.involSwitches;
    }

    uint64_t ioR = 0, ioW = 0;
    if (readProcIoBytes(pidBase + "/io", ioR, ioW)) {
        detail.readTotal = ioR;
        detail.writeTotal = ioW;
    }

    int openFds = -1;
    const SocketMap sockets = readSocketTable(procRoot_, false);
    readProcNetAndFds(pidBase, &sockets, true, openFds, ps, &detail.listening);
    if (openFds >= 0) {
        detail.openFiles = openFds;
    }

    uint64_t sessionId = 0;
    if (parseU64(readFileDynamic(pidBase + "/sessionid", 64), sessionId) && sessionId != 0xFFFFFFFFULL) {
        detail.session = sessionId;
    } else if (extra.session > 0) {
        detail.session = extra.session;
    }

    int64_t oomScore = 0, oomAdj = 0;
    if (parseI64(readFileDynamic(pidBase + "/oom_score", 32), oomScore)) {
        detail.oomScore = static_cast<int>(oomScore);
    }
    if (parseI64(readFileDynamic(pidBase + "/oom_score_adj", 32), oomAdj)) {
        detail.oomScoreAdj = static_cast<int>(oomAdj);
    }

    detail.cwd = readSymlinkTarget(pidBase + "/cwd");
    const std::string cgroupText = readFileDynamic(pidBase + "/cgroup", 8192);
    if (!cgroupText.empty()) {
        detail.cgroup = trimCopy(cgroupText);
        detail.unit = extractSystemdUnit(cgroupText);
    }
    detail.sandbox = detectSandbox(pidBase, cgroupText);

    ProcessPrivileges priv;
    priv.setuid = (st.ruid != st.euid || st.ruid != st.suid || st.rgid != st.egid || st.rgid != st.sgid);
    priv.capabilities = decodeCapabilities(st.capEff);
    detail.privileges = std::move(priv);

    if (procRoot_ == "/proc") {
        const int pol = ::sched_getscheduler(pid);
        if (pol >= 0) {
            detail.policy = schedPolicyName(pol);
        }
        cpu_set_t set{};
        CPU_ZERO(&set);
        if (::sched_getaffinity(pid, sizeof(set), &set) == 0) {
            std::vector<int> cpus;
            for (int c = 0; c < CPU_SETSIZE; ++c) {
                if (CPU_ISSET(c, &set)) {
                    cpus.push_back(c);
                }
            }
            detail.affinity = formatCpuList(cpus);
        }
        decodeIoPriority(pid, detail.ioClass, detail.ioLevel);
    }

    // Best-effort CPU estimate against last sampled process snapshot if present.
    {
        std::lock_guard lock(mu_);
        const uint64_t totalDelta = (totalTicks > lastState_.totalTicks) ? (totalTicks - lastState_.totalTicks) : 0;
        if (totalDelta > 0) {
            if (auto it = lastState_.perPid.find(pid); it != lastState_.perPid.end() && ps.pticks >= it->second.pticks) {
                ps.cpu = (static_cast<double>(ps.pticks - it->second.pticks) / static_cast<double>(totalDelta)) * 100.0;
            }
        }
    }

    return std::make_pair(std::move(ps), std::move(detail));
}

}  // namespace dms::dgop
