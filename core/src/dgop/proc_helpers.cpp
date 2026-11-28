#include "dgop/proc_helpers.hpp"

#include <cerrno>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <unistd.h>

namespace dms::dgop {

bool readSmallFd(const char* path, char* buf, size_t cap, size_t& outLen) noexcept {
    outLen = 0;
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    while (outLen < cap) {
        const ssize_t n = ::read(fd, buf + outLen, cap - outLen);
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
        outLen += static_cast<size_t>(n);
    }
    ::close(fd);
    return true;
}

std::string readFileDynamic(const std::string& path, size_t maxBytes) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return {};
    }
    std::string out;
    char buf[8192];
    while (out.size() < maxBytes) {
        const size_t want = std::min(sizeof(buf), maxBytes - out.size());
        const ssize_t n = ::read(fd, buf, want);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return {};
        }
        if (n == 0) {
            break;
        }
        out.append(buf, static_cast<size_t>(n));
    }
    ::close(fd);
    return out;
}

std::string_view trimView(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.back() == '\n' || sv.back() == '\r' || sv.back() == ' ' || sv.back() == '\t')) {
        sv.remove_suffix(1);
    }
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1);
    }
    return sv;
}

std::string trimCopy(std::string_view sv) {
    return std::string(trimView(sv));
}

std::string_view nextWsToken(std::string_view& sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) {
        sv.remove_prefix(1);
    }
    if (sv.empty()) {
        return {};
    }
    size_t i = 0;
    while (i < sv.size() && sv[i] != ' ' && sv[i] != '\t' && sv[i] != '\r') {
        ++i;
    }
    const std::string_view tok = sv.substr(0, i);
    sv.remove_prefix(i);
    return tok;
}

bool parseU64(std::string_view sv, uint64_t& out) noexcept {
    sv = trimView(sv);
    if (sv.empty()) {
        return false;
    }
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc{} && ptr == sv.data() + sv.size();
}

bool parseI64(std::string_view sv, int64_t& out) noexcept {
    sv = trimView(sv);
    if (sv.empty()) {
        return false;
    }
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc{} && ptr == sv.data() + sv.size();
}

bool parseNextU64(std::string_view& sv, uint64_t& out) noexcept {
    const std::string_view tok = nextWsToken(sv);
    if (tok.empty()) {
        return false;
    }
    auto [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), out);
    return ec == std::errc{} && ptr == tok.data() + tok.size();
}

bool parseNextI64(std::string_view& sv, int64_t& out) noexcept {
    const std::string_view tok = nextWsToken(sv);
    if (tok.empty()) {
        return false;
    }
    auto [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), out);
    return ec == std::errc{} && ptr == tok.data() + tok.size();
}

std::string formatSizeHuman(uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "K", "M", "G", "T", "P"};
    double val = static_cast<double>(bytes);
    size_t idx = 0;
    while (val >= 1024.0 && idx < 5) {
        val /= 1024.0;
        ++idx;
    }
    char buf[32];
    if (val >= 100.0 || idx == 0) {
        std::snprintf(buf, sizeof(buf), "%llu%s", static_cast<unsigned long long>(std::llround(val)), kUnits[idx]);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f%s", val, kUnits[idx]);
    }
    return buf;
}

std::string readSymlinkTarget(const std::string& path) {
    char buf[PATH_MAX];
    const ssize_t n = ::readlink(path.c_str(), buf, sizeof(buf));
    if (n <= 0 || n >= static_cast<ssize_t>(sizeof(buf))) {
        return {};
    }
    return std::string(buf, static_cast<size_t>(n));
}

const std::string& resolveUsernameCached(uint32_t uid, std::unordered_map<uint32_t, std::string>& cache) {
    if (auto it = cache.find(uid); it != cache.end()) {
        return it->second;
    }
    struct passwd pwd {};
    struct passwd* result = nullptr;
    char buf[1024];
    std::string name;
    if (::getpwuid_r(static_cast<uid_t>(uid), &pwd, buf, sizeof(buf), &result) == 0 && result != nullptr) {
        name = result->pw_name;
    } else {
        name = std::to_string(uid);
    }
    return cache.emplace(uid, std::move(name)).first->second;
}

const std::string& resolveGroupnameCached(uint32_t gid, std::unordered_map<uint32_t, std::string>& cache) {
    if (auto it = cache.find(gid); it != cache.end()) {
        return it->second;
    }
    struct group grp {};
    struct group* result = nullptr;
    char buf[1024];
    std::string name;
    if (::getgrgid_r(static_cast<gid_t>(gid), &grp, buf, sizeof(buf), &result) == 0 && result != nullptr) {
        name = grp.gr_name;
    }
    return cache.emplace(gid, std::move(name)).first->second;
}

std::vector<std::string> decodeCapabilities(uint64_t capEff) {
    static constexpr const char* kCaps[] = {
        "CAP_CHOWN",              "CAP_DAC_OVERRIDE",     "CAP_DAC_READ_SEARCH",    "CAP_FOWNER",
        "CAP_FSETID",             "CAP_KILL",             "CAP_SETGID",             "CAP_SETUID",
        "CAP_SETPCAP",            "CAP_LINUX_IMMUTABLE",  "CAP_NET_BIND_SERVICE",   "CAP_NET_BROADCAST",
        "CAP_NET_ADMIN",          "CAP_NET_RAW",          "CAP_IPC_LOCK",           "CAP_IPC_OWNER",
        "CAP_SYS_MODULE",         "CAP_SYS_RAWIO",        "CAP_SYS_CHROOT",         "CAP_SYS_PTRACE",
        "CAP_SYS_PACCT",          "CAP_SYS_ADMIN",        "CAP_SYS_BOOT",           "CAP_SYS_NICE",
        "CAP_SYS_RESOURCE",       "CAP_SYS_TIME",         "CAP_SYS_TTY_CONFIG",     "CAP_MKNOD",
        "CAP_LEASE",              "CAP_AUDIT_WRITE",      "CAP_AUDIT_CONTROL",      "CAP_SETFCAP",
        "CAP_MAC_OVERRIDE",       "CAP_MAC_ADMIN",        "CAP_SYSLOG",             "CAP_WAKE_ALARM",
        "CAP_BLOCK_SUSPEND",      "CAP_AUDIT_READ",       "CAP_PERFMON",            "CAP_BPF",
        "CAP_CHECKPOINT_RESTORE",
    };
    std::vector<std::string> out;
    if (capEff == 0) {
        return out;
    }
    constexpr size_t count = sizeof(kCaps) / sizeof(kCaps[0]);
    for (size_t i = 0; i < count; ++i) {
        if ((capEff & (uint64_t{1} << i)) != 0) {
            out.emplace_back(kCaps[i]);
        }
    }
    return out;
}

std::string decodeTtyNr(uint64_t ttyNr) {
    if (ttyNr == 0) {
        return {};
    }
    const unsigned int major = static_cast<unsigned int>(((ttyNr >> 8) & 0xfff) | ((ttyNr >> 32) & ~0xfffULL));
    const unsigned int minor = static_cast<unsigned int>((ttyNr & 0xff) | ((ttyNr >> 12) & ~0xffULL));
    if (major == 4 && minor < 64) {
        return "tty" + std::to_string(minor);
    }
    if (major == 4 && minor >= 64) {
        return "ttyS" + std::to_string(minor - 64);
    }
    if (major >= 136 && major <= 143) {
        return "pts/" + std::to_string(minor + (major - 136) * 256);
    }
    return {};
}

std::string formatCpuList(const std::vector<int>& cpus) {
    if (cpus.empty()) {
        return {};
    }
    std::string out;
    size_t i = 0;
    while (i < cpus.size()) {
        const int start = cpus[i];
        int end = start;
        while (i + 1 < cpus.size() && cpus[i + 1] == end + 1) {
            end = cpus[++i];
        }
        if (!out.empty()) {
            out += ", ";
        }
        if (start == end) {
            out += std::to_string(start);
        } else {
            out += std::to_string(start) + "-" + std::to_string(end);
        }
        ++i;
    }
    return out;
}

std::string extractSystemdUnit(std::string_view cgroupText) {
    while (!cgroupText.empty()) {
        const size_t nl = cgroupText.find('\n');
        const std::string_view line = (nl == std::string_view::npos) ? cgroupText : cgroupText.substr(0, nl);
        cgroupText = (nl == std::string_view::npos) ? std::string_view{} : cgroupText.substr(nl + 1);

        const size_t firstColon = line.find(':');
        if (firstColon == std::string_view::npos) {
            continue;
        }
        const size_t secondColon = line.find(':', firstColon + 1);
        if (secondColon == std::string_view::npos) {
            continue;
        }
        std::string_view path = trimView(line.substr(secondColon + 1));
        while (!path.empty()) {
            const size_t slash = path.rfind('/');
            const std::string_view seg = (slash == std::string_view::npos) ? path : path.substr(slash + 1);
            if (seg.ends_with(".service") || seg.ends_with(".scope")) {
                return std::string(seg);
            }
            if (slash == std::string_view::npos) {
                break;
            }
            path = path.substr(0, slash);
        }
    }
    return {};
}

uint64_t monotonicNowMs() noexcept {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

}  // namespace dms::dgop
