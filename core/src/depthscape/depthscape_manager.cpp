#include "depthscape/depthscape_manager.hpp"

#include "ipc/json_codec.hpp"

#include <QStandardPaths>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::depthscape {

namespace {

constexpr size_t kMaxStdoutBytes = 1024ULL * 1024ULL;
constexpr size_t kMaxStderrBytes = 16ULL * 1024ULL;
constexpr int kAnalyzeTimeoutMs = 30 * 60 * 1000;
constexpr int kProbeTimeoutMs = 1500;
constexpr const char* kDefaultSpatialModel = "isnet-anime";

std::string envStr(const char* name) {
    const char* v = std::getenv(name);
    return (v != nullptr) ? std::string(v) : std::string{};
}

std::string envOrFallback(const char* name, std::string fallback) {
    std::string v = envStr(name);
    return v.empty() ? std::move(fallback) : v;
}

bool isExecutableFile(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) {
        return false;
    }
    return S_ISREG(st.st_mode) && ::access(path.c_str(), X_OK) == 0;
}

std::string trimCopy(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

bool isValidModelName(std::string_view model) {
    if (model.empty() || model.size() > 64) {
        return false;
    }
    const auto first = static_cast<unsigned char>(model.front());
    if (!std::isalnum(first)) {
        return false;
    }
    for (size_t i = 1; i < model.size(); ++i) {
        const auto ch = static_cast<unsigned char>(model[i]);
        if (!std::isalnum(ch) && ch != '_' && ch != '-') {
            return false;
        }
    }
    return true;
}

bool isValidSpatialModel(std::string_view model) {
    return model == "isnet" || model == "isnet-anime" || model == "spatial-isnet" || model == "spatial-isnet-anime" ||
           model == "birefnet-lite" || model == "birefnet";
}

std::string formatFloatCompact(double value) {
    std::ostringstream oss;
    oss << value;
    return oss.str();
}

void createCancelPipe(int fds[2]) {
    if (::pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) {
        fds[0] = -1;
        fds[1] = -1;
    }
}

void closePipe(int fds[2]) {
    if (fds[0] >= 0) {
        ::close(fds[0]);
        fds[0] = -1;
    }
    if (fds[1] >= 0) {
        ::close(fds[1]);
        fds[1] = -1;
    }
}

void drainPipe(int fd) {
    if (fd < 0) {
        return;
    }
    std::array<char, 64> buf{};
    while (::read(fd, buf.data(), buf.size()) > 0) {
    }
}

void signalPipe(int writeFd) {
    if (writeFd < 0) {
        return;
    }
    const char byte = 1;
    ssize_t ignored = ::write(writeFd, &byte, 1);
    (void)ignored;
}

bool runSubprocess(
    const std::string& exe,
    const std::vector<std::string>& args,
    int timeoutMs,
    const std::atomic<bool>* canceled,
    int cancelReadFd,
    std::string* stdoutOut,
    std::string* stderrOut,
    std::string* errOut) {
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe2(outPipe, O_CLOEXEC | O_NONBLOCK) != 0) {
        if (errOut != nullptr) {
            *errOut = "failed to allocate stdout pipe";
        }
        return false;
    }
    if (::pipe2(errPipe, O_CLOEXEC | O_NONBLOCK) != 0) {
        closePipe(outPipe);
        if (errOut != nullptr) {
            *errOut = "failed to allocate stderr pipe";
        }
        return false;
    }

    std::vector<std::string> argvStorage;
    argvStorage.reserve(args.size() + 1);
    argvStorage.push_back(exe);
    for (const auto& a : args) {
        argvStorage.push_back(a);
    }
    std::vector<char*> argvPtrs;
    argvPtrs.reserve(argvStorage.size() + 1);
    for (auto& s : argvStorage) {
        argvPtrs.push_back(s.data());
    }
    argvPtrs.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        closePipe(outPipe);
        closePipe(errPipe);
        if (errOut != nullptr) {
            *errOut = "failed to fork depthscape-engine";
        }
        return false;
    }

    if (pid == 0) {
        ::setpgid(0, 0);
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        closePipe(outPipe);
        closePipe(errPipe);
        const int devNull = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (devNull >= 0) {
            ::dup2(devNull, STDIN_FILENO);
            ::close(devNull);
        }
        ::execvp(exe.c_str(), argvPtrs.data());
        ::_exit(127);
    }

    ::setpgid(pid, pid);
    ::close(outPipe[1]);
    outPipe[1] = -1;
    ::close(errPipe[1]);
    errPipe[1] = -1;

    std::string stdoutBuf;
    std::string stderrBuf;
    bool outOpen = true;
    bool errOpen = true;
    bool overflow = false;
    bool timedOut = false;
    bool wasCanceled = false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    while (outOpen || errOpen) {
        if (canceled != nullptr && canceled->load()) {
            wasCanceled = true;
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timedOut = true;
            break;
        }
        const int remainingMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());

        std::array<pollfd, 3> pfds{};
        nfds_t nfds = 0;
        const int outIdx = outOpen ? static_cast<int>(nfds) : -1;
        if (outOpen) {
            pfds[nfds++] = pollfd{.fd = outPipe[0], .events = POLLIN, .revents = 0};
        }
        const int errIdx = errOpen ? static_cast<int>(nfds) : -1;
        if (errOpen) {
            pfds[nfds++] = pollfd{.fd = errPipe[0], .events = POLLIN, .revents = 0};
        }
        const int cancelIdx = (cancelReadFd >= 0) ? static_cast<int>(nfds) : -1;
        if (cancelReadFd >= 0) {
            pfds[nfds++] = pollfd{.fd = cancelReadFd, .events = POLLIN, .revents = 0};
        }

        const int rc = ::poll(pfds.data(), nfds, std::max(1, remainingMs));
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (cancelIdx >= 0 && (pfds[cancelIdx].revents & POLLIN) != 0) {
            drainPipe(cancelReadFd);
            if (canceled != nullptr && canceled->load()) {
                wasCanceled = true;
                break;
            }
        }

        auto drainFd = [](int fd, bool& openFlag, std::string& target, size_t maxBytes, bool& hitLimit) {
            std::array<char, 8192> tmp{};
            for (;;) {
                const ssize_t n = ::read(fd, tmp.data(), tmp.size());
                if (n > 0) {
                    const size_t avail = (target.size() < maxBytes) ? (maxBytes - target.size()) : 0;
                    if (static_cast<size_t>(n) > avail) {
                        hitLimit = true;
                        target.append(tmp.data(), avail);
                        openFlag = false;
                        return;
                    }
                    target.append(tmp.data(), static_cast<size_t>(n));
                    continue;
                }
                if (n == 0) {
                    openFlag = false;
                    return;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    return;
                }
                if (errno == EINTR) {
                    continue;
                }
                openFlag = false;
                return;
            }
        };

        if (outIdx >= 0 && (pfds[outIdx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            drainFd(outPipe[0], outOpen, stdoutBuf, kMaxStdoutBytes, overflow);
            if (overflow) {
                break;
            }
        }
        if (errIdx >= 0 && (pfds[errIdx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            bool ignoredOverflow = false;
            drainFd(errPipe[0], errOpen, stderrBuf, kMaxStderrBytes, ignoredOverflow);
        }
    }

    ::close(outPipe[0]);
    ::close(errPipe[0]);

    if (wasCanceled || timedOut || overflow) {
        ::kill(-pid, SIGKILL);
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }

    if (stdoutOut != nullptr) {
        *stdoutOut = std::move(stdoutBuf);
    }
    if (stderrOut != nullptr) {
        *stderrOut = std::move(stderrBuf);
    }

    if (wasCanceled) {
        if (errOut != nullptr) {
            *errOut = "canceled";
        }
        return false;
    }
    if (timedOut) {
        if (errOut != nullptr) {
            *errOut = "depthscape engine timed out";
        }
        return false;
    }
    if (overflow) {
        if (errOut != nullptr) {
            *errOut = "engine output exceeds limit";
        }
        return false;
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (errOut != nullptr) {
            const std::string msg = trimCopy(stderrOut ? *stderrOut : "");
            if (!msg.empty()) {
                *errOut = "depthscape engine: " + msg;
            } else if (WIFSIGNALED(status)) {
                *errOut = "depthscape engine killed by signal " + std::to_string(WTERMSIG(status));
            } else {
                *errOut = "depthscape engine exited with status " + std::to_string(WEXITSTATUS(status));
            }
        }
        return false;
    }

    return true;
}

bool probeEngineSpatialFlag(const std::string& exe) {
    if (const std::string helperOverride = envStr("DEPTHSCAPE_SPATIAL_HELPER"); !helperOverride.empty()) {
        return isExecutableFile(helperOverride);
    }
    const fs::path siblingHelper = fs::path(exe).parent_path() / "depthscape-spatial-assets";
    if (isExecutableFile(siblingHelper.string())) {
        return true;
    }
    std::string out;
    std::string errOut;
    if (!runSubprocess(exe, {"analyze", "--help"}, kProbeTimeoutMs, nullptr, -1, &out, &errOut, nullptr)) {
        return false;
    }
    return out.find("--spatial") != std::string::npos || errOut.find("--spatial") != std::string::npos;
}

bool defaultRunAnalyze(
    const AnalyzeRequest& req,
    const std::atomic<bool>& canceled,
    int cancelReadFd,
    std::string* resultJsonOut,
    std::string* errOut) {
    std::string resolveErr;
    const auto engine = DepthscapeManager::resolveEngine(&resolveErr);
    if (!engine.has_value()) {
        if (errOut != nullptr) {
            *errOut = "depthscape engine unavailable: " + resolveErr;
        }
        return false;
    }
    if (req.spatial && !engine->spatialSupported) {
        if (errOut != nullptr) {
            *errOut = "selected depthscape-engine does not support --spatial";
        }
        return false;
    }

    std::vector<std::string> args = {
        "analyze",
        "--wallpaper",
        req.wallpaper,
        "--threshold",
        formatFloatCompact(req.threshold),
        "--feather",
        formatFloatCompact(req.feather),
        "--model",
        req.model,
    };
    if (req.spatial) {
        args.emplace_back("--spatial");
        args.emplace_back("--spatial-model");
        args.push_back(req.spatialModel);
    }
    if (req.maxDimension > 0) {
        args.emplace_back("--max-dimension");
        args.push_back(std::to_string(req.maxDimension));
    }

    std::string stdoutRaw;
    std::string stderrRaw;
    if (!runSubprocess(engine->path, args, kAnalyzeTimeoutMs, &canceled, cancelReadFd, &stdoutRaw, &stderrRaw, errOut)) {
        return false;
    }

    const std::string trimmed = trimCopy(stdoutRaw);
    ipc::JsonDoc doc = ipc::JsonDoc::parse(trimmed);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        if (errOut != nullptr) {
            *errOut = "depthscape engine returned invalid JSON";
        }
        return false;
    }
    const auto mask = ipc::json::getStr(doc.root(), "maskPath");
    if (!mask.has_value() || mask->empty()) {
        if (errOut != nullptr) {
            *errOut = "depthscape engine returned no mask";
        }
        return false;
    }

    if (resultJsonOut != nullptr) {
        *resultJsonOut = trimmed;
    }
    return true;
}

bool defaultRunCommand(
    const std::vector<std::string>& args,
    const std::atomic<bool>& canceled,
    int cancelReadFd,
    std::string* resultJsonOut,
    std::string* errOut) {
    std::string resolveErr;
    const auto engine = DepthscapeManager::resolveEngine(&resolveErr);
    if (!engine.has_value()) {
        if (errOut != nullptr) {
            *errOut = "depthscape engine unavailable: " + resolveErr;
        }
        return false;
    }

    std::string stdoutRaw;
    std::string stderrRaw;
    if (!runSubprocess(engine->path, args, kAnalyzeTimeoutMs, &canceled, cancelReadFd, &stdoutRaw, &stderrRaw, errOut)) {
        return false;
    }

    const std::string trimmed = trimCopy(stdoutRaw);
    ipc::JsonDoc doc = ipc::JsonDoc::parse(trimmed);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        if (errOut != nullptr) {
            *errOut = "depthscape engine returned invalid JSON";
        }
        return false;
    }

    if (resultJsonOut != nullptr) {
        *resultJsonOut = trimmed;
    }
    return true;
}

void serializeRequest(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const AnalyzeRequest& req) {
    doc.addStr(obj, "output", req.output);
    doc.addStr(obj, "wallpaper", req.wallpaper);
    doc.addDouble(obj, "threshold", req.threshold);
    doc.addDouble(obj, "feather", req.feather);
    doc.addStr(obj, "model", req.model);
    doc.addBool(obj, "spatial", req.spatial);
    doc.addStr(obj, "spatialModel", req.spatialModel);
    if (req.maxDimension > 0) {
        doc.addInt(obj, "maxDimension", req.maxDimension);
    }
}

}  // namespace

DepthscapeManager::DepthscapeManager(RunnerFn runner, CommandFn commandRunner, QObject* parent)
    : QObject(parent),
      runner_(runner ? std::move(runner) : defaultRunAnalyze),
      commandRunner_(commandRunner ? std::move(commandRunner) : defaultRunCommand) {
    createCancelPipe(cancelPipe_);
    createCancelPipe(auxCancelPipe_);
    workerThread_ = std::thread(&DepthscapeManager::workerLoop, this);
    auxThread_ = std::thread(&DepthscapeManager::auxLoop, this);
}

DepthscapeManager::~DepthscapeManager() {
    stop();
    closePipe(cancelPipe_);
    closePipe(auxCancelPipe_);
}

std::vector<std::string> DepthscapeManager::engineCandidates(
    std::string_view dataHome,
    std::string_view configHome,
    std::string_view homeDir,
    const std::function<std::string(std::string_view)>& pathLookup) {
    std::vector<std::string> out;
    auto pushUnique = [&out](std::string path) {
        if (!path.empty() && std::find(out.begin(), out.end(), path) == out.end()) {
            out.push_back(std::move(path));
        }
    };

    if (!dataHome.empty()) {
        pushUnique((fs::path(dataHome) / "dms" / "depthscape" / "bin" / "depthscape-engine").string());
    }
    if (pathLookup) {
        if (std::string found = pathLookup("depthscape-engine"); !found.empty()) {
            pushUnique(std::move(found));
        }
    }
    if (!homeDir.empty()) {
        const fs::path repoDir = fs::path(homeDir) / "Downloads" / "github" / "depthscape";
        pushUnique((repoDir / "bin" / "depthscape-engine").string());
        pushUnique((repoDir / "engine" / "target" / "release" / "depthscape-engine").string());
        pushUnique((repoDir / "engine" / "target" / "debug" / "depthscape-engine").string());
    }
    if (!configHome.empty()) {
        const fs::path pluginDir = fs::path(configHome) / "dms" / "plugins" / "depthscape";
        pushUnique((pluginDir / "bin" / "depthscape-engine").string());
        pushUnique((pluginDir / "engine" / "target" / "release" / "depthscape-engine").string());
        pushUnique((pluginDir / "engine" / "target" / "debug" / "depthscape-engine").string());
    }
    return out;
}

std::optional<EngineInfo> DepthscapeManager::resolveEngine(std::string* errOut) {
    if (const std::string overridePath = envStr("DEPTHSCAPE_ENGINE"); !overridePath.empty()) {
        if (!isExecutableFile(overridePath)) {
            if (errOut != nullptr) {
                *errOut = "DEPTHSCAPE_ENGINE is not an executable file: " + overridePath;
            }
            return std::nullopt;
        }
        return EngineInfo{.path = overridePath, .spatialSupported = probeEngineSpatialFlag(overridePath)};
    }

    const std::string homeDir = envStr("HOME");
    const std::string dataHome = envOrFallback(
        "XDG_DATA_HOME", homeDir.empty() ? std::string{} : (fs::path(homeDir) / ".local" / "share").string());
    const std::string configHome = envOrFallback(
        "XDG_CONFIG_HOME", homeDir.empty() ? std::string{} : (fs::path(homeDir) / ".config").string());

    auto pathLookup = [](std::string_view name) -> std::string {
        const QString found = QStandardPaths::findExecutable(QString::fromUtf8(name.data(), static_cast<int>(name.size())));
        return found.toStdString();
    };

    const auto candidates = engineCandidates(dataHome, configHome, homeDir, pathLookup);
    std::optional<EngineInfo> fallback;
    for (const auto& candidate : candidates) {
        if (!isExecutableFile(candidate)) {
            continue;
        }
        const bool spatial = probeEngineSpatialFlag(candidate);
        if (spatial) {
            return EngineInfo{.path = candidate, .spatialSupported = true};
        }
        if (!fallback.has_value()) {
            fallback = EngineInfo{.path = candidate, .spatialSupported = false};
        }
    }

    if (fallback.has_value()) {
        return fallback;
    }

    if (errOut != nullptr) {
        *errOut = "depthscape-engine not found on PATH or in the DMS data directory";
    }
    return std::nullopt;
}

bool DepthscapeManager::engineAvailable() {
    return resolveEngine(nullptr).has_value();
}

bool DepthscapeManager::spatialAvailable() {
    const auto engine = resolveEngine(nullptr);
    return engine.has_value() && engine->spatialSupported;
}

bool DepthscapeManager::validateRequest(const AnalyzeRequest& req, std::string* errOut) {
    auto fail = [errOut](const char* msg) {
        if (errOut != nullptr) {
            *errOut = msg;
        }
        return false;
    };

    if (req.output.empty() || req.output.size() > 256) {
        return fail("invalid output");
    }
    if (req.wallpaper.empty() || req.wallpaper.front() != '/') {
        return fail("wallpaper must be an absolute path");
    }
    std::error_code ec;
    if (!fs::is_regular_file(fs::path(req.wallpaper), ec)) {
        return fail("wallpaper is not a readable file");
    }
    if (!isValidModelName(req.model)) {
        return fail("invalid model");
    }
    if (req.spatial && !isValidSpatialModel(req.spatialModel)) {
        return fail("invalid spatial model");
    }
    if (!std::isfinite(req.threshold) || req.threshold < 0.0 || req.threshold > 1.0) {
        return fail("threshold must be between 0 and 1");
    }
    if (!std::isfinite(req.feather) || req.feather < 0.0 || req.feather > 0.5) {
        return fail("feather must be between 0 and 0.5");
    }
    if (req.maxDimension < 0) {
        return fail("maxDimension must be non-negative");
    }
    return true;
}

bool DepthscapeManager::submit(AnalyzeRequest req, std::string* errOut) {
    if (req.model.empty()) {
        req.model = "small";
    }
    if (req.spatialModel.empty()) {
        req.spatialModel = kDefaultSpatialModel;
    }
    if (!validateRequest(req, errOut)) {
        return false;
    }

    bool needCancel = false;
    {
        std::lock_guard lock(mu_);
        if (closed_) {
            if (errOut != nullptr) {
                *errOut = "depthscape manager stopped";
            }
            return false;
        }
        if (pending_.find(req.output) == pending_.end()) {
            order_.push_back(req.output);
        }
        pending_[req.output] = req;
        ++generation_;
        state_.outputs[req.output] = OutputState{
            .request = req,
            .status = "pending",
            .resultJson = {},
            .error = {},
            .generation = generation_,
        };
        if (activeOutput_ == req.output) {
            activeCancel_.store(true);
            needCancel = true;
        }
    }
    if (needCancel) {
        notifyCancelPipe();
    }
    cv_.notify_one();
    publishState();
    return true;
}

void DepthscapeManager::cancel(std::string_view output) {
    bool changed = false;
    bool needCancel = false;
    {
        std::lock_guard lock(mu_);
        const std::string key(output);
        changed = pending_.erase(key) > 0;
        for (auto it = order_.begin(); it != order_.end(); ++it) {
            if (*it == key) {
                order_.erase(it);
                break;
            }
        }
        if (activeOutput_ == key) {
            activeCancel_.store(true);
            needCancel = true;
        }
        if (state_.outputs.erase(key) > 0) {
            changed = true;
        }
    }
    if (needCancel) {
        notifyCancelPipe();
    }
    if (changed || needCancel) {
        publishState();
    }
}

void DepthscapeManager::stop() {
    {
        std::lock_guard lock(mu_);
        if (!closed_) {
            closed_ = true;
            activeCancel_.store(true);
        }
    }
    notifyCancelPipe();
    cv_.notify_all();
    if (workerThread_.joinable()) {
        workerThread_.join();
    }

    {
        std::lock_guard lock(auxMu_);
        auxClosed_ = true;
        auxCancel_.store(true);
    }
    signalPipe(auxCancelPipe_[1]);
    auxCv_.notify_all();
    if (auxThread_.joinable()) {
        auxThread_.join();
    }
}

State DepthscapeManager::getState() const {
    std::lock_guard lock(mu_);
    return state_;
}

void DepthscapeManager::notifyCancelPipe() {
    signalPipe(cancelPipe_[1]);
}

void DepthscapeManager::publishState() {
    if (ipcServer_ == nullptr) {
        return;
    }
    const State snapshot = getState();
    ipcServer_->postEvent("depthscape", [snapshot](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, snapshot);
        return obj;
    });
}

void DepthscapeManager::workerLoop() {
    for (;;) {
        std::string output;
        AnalyzeRequest req;
        uint64_t gen = 0;

        {
            std::unique_lock lock(mu_);
            cv_.wait(lock, [this]() { return closed_ || !order_.empty(); });
            if (closed_) {
                return;
            }
            output = std::move(order_.front());
            order_.pop_front();
            auto pendingIt = pending_.find(output);
            if (pendingIt == pending_.end()) {
                continue;
            }
            req = std::move(pendingIt->second);
            pending_.erase(pendingIt);

            auto outIt = state_.outputs.find(output);
            if (outIt == state_.outputs.end()) {
                continue;
            }
            gen = outIt->second.generation;
            outIt->second.status = "processing";
            activeOutput_ = output;
            activeCancel_.store(false);
            drainPipe(cancelPipe_[0]);
        }

        publishState();

        std::string resultJson;
        std::string errMsg;
        const bool ok = runner_(req, activeCancel_, cancelPipe_[0], &resultJson, &errMsg);

        {
            std::lock_guard lock(mu_);
            activeOutput_.clear();
            activeCancel_.store(false);
            drainPipe(cancelPipe_[0]);

            auto outIt = state_.outputs.find(output);
            if (outIt != state_.outputs.end() && outIt->second.generation == gen) {
                if (ok) {
                    outIt->second.status = "ready";
                    outIt->second.resultJson = std::move(resultJson);
                    outIt->second.error.clear();
                } else {
                    outIt->second.status = "error";
                    outIt->second.resultJson.clear();
                    outIt->second.error = errMsg.empty() ? "depthscape analysis failed" : std::move(errMsg);
                }
            }
        }

        publishState();
    }
}

void DepthscapeManager::auxLoop() {
    for (;;) {
        AuxJob job;
        {
            std::unique_lock lock(auxMu_);
            auxCv_.wait(lock, [this]() { return auxClosed_ || !auxQueue_.empty(); });
            if (auxClosed_) {
                return;
            }
            job = std::move(auxQueue_.front());
            auxQueue_.pop_front();
            drainPipe(auxCancelPipe_[0]);
        }

        std::string jsonOut;
        std::string errOut;
        const bool ok = commandRunner_(job.args, auxCancel_, auxCancelPipe_[0], &jsonOut, &errOut);
        if (ipcServer_ == nullptr) {
            continue;
        }
        if (ok) {
            ipcServer_->postRespondAsync(
                job.connId,
                job.reqId,
                [jsonOut = std::move(jsonOut)](ipc::JsonMutDoc& doc) -> yyjson_mut_val* {
                    ipc::JsonDoc parsed = ipc::JsonDoc::parse(jsonOut);
                    if (!parsed.valid()) {
                        return nullptr;
                    }
                    return yyjson_val_mut_copy(doc.raw(), parsed.root());
                });
        } else {
            const std::string msg = errOut.empty() ? "depthscape command failed" : std::move(errOut);
            ipc::IpcServer* srv = ipcServer_;
            const uint64_t cid = job.connId;
            const ipc::RequestId rid = job.reqId;
            QMetaObject::invokeMethod(
                srv,
                [srv, cid, rid, msg]() { srv->respondAsyncError(cid, rid, msg); },
                Qt::QueuedConnection);
        }
    }
}

void DepthscapeManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    yyjson_mut_val* outputsObj = doc.newObj();
    for (const auto& [outputName, row] : st.outputs) {
        yyjson_mut_val* rowObj = doc.newObj();
        yyjson_mut_val* reqObj = doc.newObj();
        serializeRequest(doc, reqObj, row.request);
        doc.addVal(rowObj, "request", reqObj);
        doc.addStr(rowObj, "status", row.status);
        if (!row.resultJson.empty()) {
            ipc::JsonDoc parsed = ipc::JsonDoc::parse(row.resultJson);
            if (parsed.valid() && parsed.root() != nullptr) {
                if (yyjson_mut_val* copied = yyjson_val_mut_copy(doc.raw(), parsed.root()); copied != nullptr) {
                    doc.addVal(rowObj, "result", copied);
                }
            }
        }
        if (!row.error.empty()) {
            doc.addStr(rowObj, "error", row.error);
        }
        yyjson_mut_val* keyVal = yyjson_mut_strncpy(doc.raw(), outputName.data(), outputName.size());
        yyjson_mut_obj_add(outputsObj, keyVal, rowObj);
    }
    doc.addVal(obj, "outputs", outputsObj);
}

void DepthscapeManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (engineAvailable()) {
        server.addCapability("depthscape");
        if (spatialAvailable()) {
            server.addCapability("depthscape.spatial");
        }
    }

    server.registerSubscriptionService("depthscape", [this](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, getState());
        return obj;
    });

    server.router().handlePrefix("depthscape.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "depthscape.getState") {
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }

        if (req.method == "depthscape.cancel") {
            const auto output = ipc::json::getStr(req.params, "output").value_or("");
            cancel(output);
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }

        if (req.method == "depthscape.analyze") {
            AnalyzeRequest analyzeReq;
            analyzeReq.output = std::string(ipc::json::getStr(req.params, "output").value_or(""));
            analyzeReq.wallpaper = std::string(ipc::json::getStr(req.params, "wallpaper").value_or(""));
            analyzeReq.threshold = ipc::json::getDouble(req.params, "threshold").value_or(0.3);
            analyzeReq.feather = ipc::json::getDouble(req.params, "feather").value_or(0.08);
            analyzeReq.model = std::string(ipc::json::getStr(req.params, "model").value_or("small"));
            analyzeReq.spatial = ipc::json::getBool(req.params, "spatial").value_or(false);
            analyzeReq.spatialModel =
                std::string(ipc::json::getStr(req.params, "spatialModel").value_or(kDefaultSpatialModel));
            analyzeReq.maxDimension =
                static_cast<int>(ipc::json::getInt(req.params, "maxDimension").value_or(0));

            std::string errMsg;
            if (!submit(std::move(analyzeReq), &errMsg)) {
                conn.respondError(req.id, errMsg);
                return;
            }
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }

        if (req.method == "depthscape.status") {
            const std::string model = std::string(ipc::json::getStr(req.params, "model").value_or("small"));
            if (!isValidModelName(model)) {
                conn.respondError(req.id, "invalid model");
                return;
            }
            {
                std::lock_guard lock(auxMu_);
                if (auxClosed_) {
                    conn.respondError(req.id, "depthscape manager stopped");
                    return;
                }
                auxQueue_.push_back(AuxJob{
                    .connId = conn.connectionId(),
                    .reqId = req.id,
                    .args = {"status", "--model", model},
                });
            }
            auxCv_.notify_one();
            return;
        }

        if (req.method == "depthscape.setup") {
            const std::string model = std::string(ipc::json::getStr(req.params, "model").value_or("small"));
            if (!isValidModelName(model)) {
                conn.respondError(req.id, "invalid model");
                return;
            }
            const bool force = ipc::json::getBool(req.params, "force").value_or(false);
            std::vector<std::string> args = {"setup", "--model", model};
            if (force) {
                args.emplace_back("--force");
            }
            {
                std::lock_guard lock(auxMu_);
                if (auxClosed_) {
                    conn.respondError(req.id, "depthscape manager stopped");
                    return;
                }
                auxQueue_.push_back(AuxJob{
                    .connId = conn.connectionId(),
                    .reqId = req.id,
                    .args = std::move(args),
                });
            }
            auxCv_.notify_one();
            return;
        }

        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::depthscape
