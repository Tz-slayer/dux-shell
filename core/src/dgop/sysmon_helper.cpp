#include "dgop/sysmon_helper.hpp"

#include "dgop/proc_helpers.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace dms::dgop {
namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

std::unordered_set<std::string> extractSkipSet(yyjson_val* params) {
    std::unordered_set<std::string> skip;
    if (params == nullptr || !yyjson_is_obj(params)) {
        return skip;
    }
    yyjson_val* arr = yyjson_obj_get(params, "skip");
    if (arr == nullptr || !yyjson_is_arr(arr)) {
        return skip;
    }
    size_t idx = 0;
    size_t max = 0;
    yyjson_val* v = nullptr;
    yyjson_arr_foreach(arr, idx, max, v) {
        if (v != nullptr && yyjson_is_str(v)) {
            skip.insert(toLowerAscii(std::string_view(yyjson_get_str(v), yyjson_get_len(v))));
        }
    }
    return skip;
}

std::vector<int32_t> readTaskTids(std::string_view procRoot, int32_t pid) {
    std::vector<int32_t> tids;
    const std::string taskDir = std::string(procRoot) + "/" + std::to_string(pid) + "/task";
    DIR* dir = ::opendir(taskDir.c_str());
    if (dir == nullptr) {
        return tids;
    }
    while (struct dirent* ent = ::readdir(dir)) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') {
            continue;
        }
        int64_t tid = 0;
        if (parseI64(ent->d_name, tid) && tid > 0) {
            tids.push_back(static_cast<int32_t>(tid));
        }
    }
    ::closedir(dir);
    return tids;
}

bool setPriorityWithThreads(std::string_view procRoot, int32_t pid, int niceVal, int& outErr) {
    errno = 0;
    if (::setpriority(PRIO_PROCESS, static_cast<id_t>(pid), niceVal) != 0) {
        outErr = errno;
        return false;
    }
    for (int32_t tid : readTaskTids(procRoot, pid)) {
        (void)::setpriority(PRIO_PROCESS, static_cast<id_t>(tid), niceVal);
    }
    return true;
}

bool isValidUnitName(std::string_view unit) noexcept {
    if (unit.size() < 9 || !unit.ends_with(".service")) {
        return false;
    }
    for (char ch : unit) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
                        ch == '.' || ch == '@';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool isValidBlockDevicePath(std::string_view dev) noexcept {
    if (!dev.starts_with("/dev/") || dev.size() <= 5 || dev.find("..") != std::string_view::npos) {
        return false;
    }
    for (char ch : dev) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '/' || ch == '-' ||
                        ch == '_' || ch == '.';
        if (!ok) {
            return false;
        }
    }
    return true;
}

struct CmdResult {
    int exitCode = -1;
    std::string stdoutData;
    std::string stderrData;
    std::string spawnError;
};

CmdResult runExternalCommand(const char* const argv[]) {
    CmdResult res;
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe2(outPipe, O_CLOEXEC) != 0) {
        res.spawnError = std::strerror(errno);
        return res;
    }
    if (::pipe2(errPipe, O_CLOEXEC) != 0) {
        res.spawnError = std::strerror(errno);
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        return res;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        res.spawnError = std::strerror(errno);
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        return res;
    }

    if (pid == 0) {
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        const int devNull = ::open("/dev/null", O_RDONLY);
        if (devNull >= 0) {
            ::dup2(devNull, STDIN_FILENO);
            if (devNull > STDERR_FILENO) {
                ::close(devNull);
            }
        }
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        ::execvp(argv[0], const_cast<char* const*>(argv));
        _exit(127);
    }

    ::close(outPipe[1]);
    ::close(errPipe[1]);

    struct pollfd pfds[2]{};
    pfds[0].fd = outPipe[0];
    pfds[0].events = POLLIN;
    pfds[1].fd = errPipe[0];
    pfds[1].events = POLLIN;

    bool outOpen = true;
    bool errOpen = true;
    char buf[4096];
    constexpr size_t kMaxCapture = 4 * 1024 * 1024;

    while (outOpen || errOpen) {
        pfds[0].fd = outOpen ? outPipe[0] : -1;
        pfds[1].fd = errOpen ? errPipe[0] : -1;
        const int prc = ::poll(pfds, 2, -1);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (outOpen && (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            const ssize_t n = ::read(outPipe[0], buf, sizeof(buf));
            if (n > 0) {
                if (res.stdoutData.size() < kMaxCapture) {
                    res.stdoutData.append(buf, static_cast<size_t>(n));
                }
            } else if (n == 0 || errno != EINTR) {
                outOpen = false;
            }
        }
        if (errOpen && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            const ssize_t n = ::read(errPipe[0], buf, sizeof(buf));
            if (n > 0) {
                if (res.stderrData.size() < 65536) {
                    res.stderrData.append(buf, static_cast<size_t>(n));
                }
            } else if (n == 0 || errno != EINTR) {
                errOpen = false;
            }
        }
    }

    ::close(outPipe[0]);
    ::close(errPipe[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) {
        res.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        res.exitCode = 128 + WTERMSIG(status);
    }
    return res;
}

bool sendProcessSignal(int32_t pid, int sig, bool resume, int& outErr) {
    errno = 0;
    if (::kill(pid, sig) != 0) {
        outErr = errno;
        return false;
    }
    if ((sig == SIGTERM || resume) && sig != SIGSTOP && sig != SIGCONT) {
        (void)::kill(pid, SIGCONT);
    }
    return true;
}

}  // namespace

std::optional<int> parseHelperSignal(std::string_view name) noexcept {
    if (name.empty()) {
        return SIGTERM;
    }
    std::string upper(name);
    for (char& c : upper) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    if (upper.starts_with("SIG")) {
        upper.erase(0, 3);
    }
    if (upper == "TERM") return SIGTERM;
    if (upper == "KILL") return SIGKILL;
    if (upper == "STOP") return SIGSTOP;
    if (upper == "CONT") return SIGCONT;
    if (upper == "INT") return SIGINT;
    if (upper == "HUP") return SIGHUP;
    if (upper == "QUIT") return SIGQUIT;
    if (upper == "USR1") return SIGUSR1;
    if (upper == "USR2") return SIGUSR2;
    return std::nullopt;
}

std::optional<int> parseHelperNice(yyjson_val* params) noexcept {
    const auto val = ipc::json::getInt(params, "nice");
    if (!val.has_value() || *val < -20 || *val > 19) {
        return std::nullopt;
    }
    return static_cast<int>(*val);
}

std::unordered_map<int32_t, HelperProcEntry> readHelperProcTable(std::string_view procRoot) {
    std::unordered_map<int32_t, HelperProcEntry> table;
    std::string rootStr(procRoot);
    DIR* dir = ::opendir(rootStr.c_str());
    if (dir == nullptr) {
        return table;
    }

    while (struct dirent* ent = ::readdir(dir)) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') {
            continue;
        }
        int64_t pid64 = 0;
        if (!parseI64(ent->d_name, pid64) || pid64 <= 0) {
            continue;
        }
        const auto pid = static_cast<int32_t>(pid64);
        const std::string pdir = rootStr + "/" + std::to_string(pid);
        const std::string statText = readFileDynamic(pdir + "/stat", 8192);
        if (statText.empty()) {
            continue;
        }
        const size_t openParen = statText.find('(');
        const size_t closeParen = statText.rfind(')');
        if (openParen == std::string::npos || closeParen == std::string::npos || closeParen <= openParen) {
            continue;
        }

        HelperProcEntry entry;
        entry.pid = pid;
        entry.comm = toLowerAscii(std::string_view(statText).substr(openParen + 1, closeParen - openParen - 1));
        if (const std::string commText = readFileDynamic(pdir + "/comm", 256); !commText.empty()) {
            entry.comm = toLowerAscii(trimView(commText));
        }

        std::string_view after = std::string_view(statText).substr(closeParen + 1);
        (void)nextWsToken(after);  // state
        int64_t ppid64 = 0;
        if (parseNextI64(after, ppid64)) {
            entry.ppid = static_cast<int32_t>(ppid64);
        }
        entry.exe = readSymlinkTarget(pdir + "/exe");
        table.emplace(pid, std::move(entry));
    }

    ::closedir(dir);
    return table;
}

std::vector<int32_t> collectTreeDescendants(
    int32_t rootPid,
    const std::unordered_map<int32_t, HelperProcEntry>& table,
    const std::unordered_set<std::string>& skipNames,
    bool parentFirst) {
    std::unordered_map<int32_t, std::vector<int32_t>> childrenMap;
    for (const auto& [pid, entry] : table) {
        if (entry.ppid > 0 && entry.ppid != pid) {
            childrenMap[entry.ppid].push_back(pid);
        }
    }
    for (auto& [_, kids] : childrenMap) {
        std::sort(kids.begin(), kids.end());
    }

    std::vector<int32_t> out;
    std::unordered_set<int32_t> visited;
    visited.insert(rootPid);

    auto dfs = [&](auto& self, int32_t cur) -> void {
        auto it = childrenMap.find(cur);
        if (it == childrenMap.end()) {
            return;
        }
        for (int32_t child : it->second) {
            if (!visited.insert(child).second) {
                continue;
            }
            const auto entryIt = table.find(child);
            if (entryIt != table.end() && skipNames.contains(entryIt->second.comm)) {
                // Skip this child and its entire subtree.
                continue;
            }
            if (parentFirst) {
                out.push_back(child);
            }
            self(self, child);
            if (!parentFirst) {
                out.push_back(child);
            }
        }
    };

    dfs(dfs, rootPid);
    return out;
}

std::vector<int32_t> computeSignalOrder(
    int32_t rootPid,
    int sig,
    const std::unordered_map<int32_t, HelperProcEntry>& table,
    const std::unordered_set<std::string>& skipNames) {
    const bool parentFirst = (sig == SIGSTOP);
    auto desc = collectTreeDescendants(rootPid, table, skipNames, parentFirst);
    std::vector<int32_t> order;
    order.reserve(desc.size() + 1);
    if (parentFirst) {
        order.push_back(rootPid);
        order.insert(order.end(), desc.begin(), desc.end());
    } else {
        order.insert(order.end(), desc.begin(), desc.end());
        order.push_back(rootPid);
    }
    return order;
}

std::vector<int32_t> collectMergedExeChildren(
    int32_t rootPid,
    const std::unordered_map<int32_t, HelperProcEntry>& table,
    const std::unordered_set<std::string>& skipNames) {
    std::vector<int32_t> out;
    const auto rootIt = table.find(rootPid);
    if (rootIt == table.end() || rootIt->second.exe.empty()) {
        return out;
    }
    const std::string& rootExe = rootIt->second.exe;

    std::unordered_map<int32_t, std::vector<int32_t>> childrenMap;
    for (const auto& [pid, entry] : table) {
        if (entry.ppid > 0 && entry.ppid != pid) {
            childrenMap[entry.ppid].push_back(pid);
        }
    }

    std::unordered_set<int32_t> visited;
    visited.insert(rootPid);

    auto dfs = [&](auto& self, int32_t cur) -> void {
        auto it = childrenMap.find(cur);
        if (it == childrenMap.end()) {
            return;
        }
        for (int32_t child : it->second) {
            if (!visited.insert(child).second) {
                continue;
            }
            const auto entryIt = table.find(child);
            if (entryIt == table.end() || entryIt->second.exe != rootExe) {
                continue;
            }
            if (skipNames.contains(entryIt->second.comm)) {
                continue;
            }
            out.push_back(child);
            self(self, child);
        }
    };

    dfs(dfs, rootPid);
    return out;
}

bool handleSysmonHelperCall(
    ProcSampler& sampler,
    std::string_view method,
    yyjson_val* params,
    ipc::JsonMutDoc& doc,
    yyjson_mut_val*& resultOut,
    std::string& errorOut,
    int32_t selfPid) {
    if (method.starts_with("dgop.")) {
        return sampler.dispatchMethod(method, params, nullptr, doc, resultOut, errorOut);
    }

    const int32_t myPid = (selfPid > 0) ? selfPid : static_cast<int32_t>(::getpid());

    if (method == "process.signal" || method == "process.tree") {
        const auto pidOpt = ipc::json::getInt(params, "pid");
        if (!pidOpt.has_value() || *pidOpt <= 1 || *pidOpt > 4194304) {
            errorOut = "invalid pid";
            return false;
        }
        const auto pid = static_cast<int32_t>(*pidOpt);
        const auto sigName = ipc::json::getStr(params, "signal").value_or("TERM");
        const auto sigOpt = parseHelperSignal(sigName);
        if (!sigOpt.has_value()) {
            errorOut = "unsupported signal";
            return false;
        }
        const int sig = *sigOpt;
        const bool resume = ipc::json::getBool(params, "resume").value_or(false);

        if (method == "process.signal") {
            if (sig == SIGSTOP && pid == myPid) {
                errorOut = "cannot stop helper";
                return false;
            }
            int err = 0;
            if (!sendProcessSignal(pid, sig, resume, err)) {
                errorOut = std::string("signal failed: ") + std::strerror(err);
                return false;
            }
            resultOut = doc.newObj();
            doc.addBool(resultOut, "ok", true);
            return true;
        }

        const auto skipNames = extractSkipSet(params);
        const auto table = readHelperProcTable("/proc");
        const auto order = computeSignalOrder(pid, sig, table, skipNames);

        if (sig == SIGSTOP && std::find(order.begin(), order.end(), myPid) != order.end()) {
            errorOut = "cannot stop helper";
            return false;
        }

        for (int32_t target : order) {
            int err = 0;
            if (!sendProcessSignal(target, sig, resume, err)) {
                if (target == pid) {
                    errorOut = std::string("signal failed: ") + std::strerror(err);
                    return false;
                }
            }
        }

        resultOut = doc.newObj();
        doc.addBool(resultOut, "ok", true);
        return true;
    }

    if (method == "process.nice") {
        const auto pidOpt = ipc::json::getInt(params, "pid");
        if (!pidOpt.has_value() || *pidOpt <= 1 || *pidOpt > 4194304) {
            errorOut = "invalid pid";
            return false;
        }
        const auto niceOpt = parseHelperNice(params);
        if (!niceOpt.has_value()) {
            errorOut = "nice must be between -20 and 19";
            return false;
        }
        const auto pid = static_cast<int32_t>(*pidOpt);
        const int niceVal = *niceOpt;

        int err = 0;
        if (!setPriorityWithThreads("/proc", pid, niceVal, err)) {
            errorOut = std::string("renice failed: ") + std::strerror(err);
            return false;
        }

        if (ipc::json::getBool(params, "merged").value_or(false)) {
            const auto skipNames = extractSkipSet(params);
            const auto table = readHelperProcTable("/proc");
            for (int32_t child : collectMergedExeChildren(pid, table, skipNames)) {
                int ignoredErr = 0;
                (void)setPriorityWithThreads("/proc", child, niceVal, ignoredErr);
            }
        }

        resultOut = doc.newObj();
        doc.addBool(resultOut, "ok", true);
        return true;
    }

    if (method == "process.restartService") {
        const auto pidOpt = ipc::json::getInt(params, "pid");
        if (!pidOpt.has_value() || *pidOpt <= 1 || *pidOpt > 4194304) {
            errorOut = "invalid pid";
            return false;
        }
        const auto unitOpt = ipc::json::getStr(params, "unit");
        if (!unitOpt.has_value() || !isValidUnitName(*unitOpt)) {
            errorOut = "invalid systemd unit";
            return false;
        }
        const std::string unit(*unitOpt);
        const char* showArgv[] = {"systemctl", "show", "-p", "MainPID", "--value", unit.c_str(), nullptr};
        const CmdResult showRes = runExternalCommand(showArgv);
        if (!showRes.spawnError.empty() || showRes.exitCode != 0) {
            errorOut = !showRes.stderrData.empty() ? trimCopy(showRes.stderrData) : "systemctl show failed";
            return false;
        }
        int64_t mainPid = 0;
        const std::string mainPidStr = trimCopy(showRes.stdoutData);
        if (!parseI64(mainPidStr, mainPid) || mainPid != *pidOpt) {
            errorOut = "pid is not MainPID of service";
            return false;
        }

        const char* restartArgv[] = {"systemctl", "restart", unit.c_str(), nullptr};
        const CmdResult restartRes = runExternalCommand(restartArgv);
        if (!restartRes.spawnError.empty() || restartRes.exitCode != 0) {
            errorOut = !restartRes.stderrData.empty() ? trimCopy(restartRes.stderrData) : "systemctl restart failed";
            return false;
        }

        resultOut = doc.newObj();
        doc.addBool(resultOut, "ok", true);
        return true;
    }

    if (method == "drives.smart") {
        const auto devOpt = ipc::json::getStr(params, "device");
        if (!devOpt.has_value() || !isValidBlockDevicePath(*devOpt)) {
            errorOut = "invalid block device path";
            return false;
        }
        const std::string dev(*devOpt);
        const char* argv[] = {"smartctl", "-x", "--json", "--", dev.c_str(), nullptr};
        const CmdResult cmd = runExternalCommand(argv);
        if (!cmd.spawnError.empty()) {
            errorOut = "smartctl failed: " + cmd.spawnError;
            return false;
        }

        // smartctl uses non-zero bitmask exit codes for health warnings while still emitting valid JSON.
        yyjson_doc* parsed = yyjson_read(cmd.stdoutData.data(), cmd.stdoutData.size(), 0);
        const bool validJson = (parsed != nullptr);
        if (parsed != nullptr) {
            yyjson_doc_free(parsed);
        }
        if (!validJson && cmd.exitCode != 0) {
            errorOut = !cmd.stderrData.empty()
                           ? trimCopy(cmd.stderrData)
                           : ("smartctl exited with code " + std::to_string(cmd.exitCode));
            return false;
        }

        resultOut = doc.newObj();
        doc.addStr(resultOut, "output", cmd.stdoutData);
        return true;
    }

    errorOut = "unknown helper method";
    return false;
}

int runSysmonHelper() {
    std::signal(SIGPIPE, SIG_IGN);
    const pid_t parentPid = ::getppid();
    (void)::prctl(PR_SET_PDEATHSIG, SIGTERM);
    // Close the race where the parent already died before prctl ran.
    if (::getppid() != parentPid && parentPid != 1) {
        return 0;
    }

    ProcSampler sampler;
    std::string lineBuf;
    lineBuf.reserve(4096);
    char chunk[4096];

    while (true) {
        struct pollfd pfd{};
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        const int prc = ::poll(&pfd, 1, 2000);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (prc == 0) {
            if (::getppid() != parentPid) {
                break;
            }
            continue;
        }

        const ssize_t n = ::read(STDIN_FILENO, chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }

        lineBuf.append(chunk, static_cast<size_t>(n));
        if (lineBuf.size() > 16 * 1024 * 1024) {
            lineBuf.clear();
            continue;
        }

        size_t pos = 0;
        while (true) {
            const size_t nl = lineBuf.find('\n', pos);
            if (nl == std::string::npos) {
                break;
            }
            std::string_view line(lineBuf.data() + pos, nl - pos);
            pos = nl + 1;
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            if (line.empty()) {
                continue;
            }

            ipc::JsonDoc reqDoc = ipc::JsonDoc::parse(line);
            if (!reqDoc.valid()) {
                continue;
            }
            yyjson_val* root = reqDoc.root();
            const int64_t id = ipc::json::getInt(root, "id").value_or(0);
            const auto methodOpt = ipc::json::getStr(root, "method");
            yyjson_val* params = yyjson_obj_get(root, "params");

            ipc::JsonMutDoc respDoc;
            yyjson_mut_val* respRoot = respDoc.setRootObj();
            respDoc.addInt(respRoot, "id", id);

            if (!methodOpt.has_value()) {
                respDoc.addStaticStr(respRoot, "error", "missing method");
            } else {
                yyjson_mut_val* resultVal = nullptr;
                std::string errMsg;
                if (handleSysmonHelperCall(sampler, *methodOpt, params, respDoc, resultVal, errMsg)) {
                    if (resultVal == nullptr) {
                        resultVal = respDoc.newObj();
                    }
                    respDoc.addVal(respRoot, "result", resultVal);
                } else {
                    respDoc.addStr(respRoot, "error", errMsg.empty() ? "helper call failed" : errMsg);
                }
            }

            std::string ndjson = respDoc.toNdjson();
            if (!ndjson.empty()) {
                const char* ptr = ndjson.data();
                size_t rem = ndjson.size();
                while (rem > 0) {
                    const ssize_t wn = ::write(STDOUT_FILENO, ptr, rem);
                    if (wn <= 0) {
                        if (wn < 0 && errno == EINTR) {
                            continue;
                        }
                        return 0;
                    }
                    ptr += wn;
                    rem -= static_cast<size_t>(wn);
                }
            }
        }
        if (pos > 0) {
            lineBuf.erase(0, pos);
        }
    }

    return 0;
}

}  // namespace dms::dgop
