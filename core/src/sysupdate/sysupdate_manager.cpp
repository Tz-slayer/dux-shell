#include "sysupdate/sysupdate_manager.hpp"

#include <QDateTime>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace dms::sysupdate {

namespace {

constexpr int kDefaultIntervalSec = 24 * 60 * 60;
constexpr int kMinIntervalSec = 5 * 60;
constexpr size_t kRecentLogCap = 200;
constexpr int kOstreeUpdateAvailable = 77;

std::string resolveStateDir() {
    if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg != nullptr && xdg[0] != '\0') {
        return std::string(xdg) + "/dms";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::string(home) + "/.local/state/dms";
    }
    return "/tmp/dms-state";
}

bool commandExists(const char* name) {
    return !QStandardPaths::findExecutable(QString::fromLatin1(name)).isEmpty();
}

bool ostreeBooted() {
    return QFileInfo::exists(QStringLiteral("/run/ostree-booted")) && commandExists("rpm-ostree");
}

void readOsRelease(std::string& idOut, std::string& prettyOut) {
    std::ifstream in("/etc/os-release");
    if (!in.is_open()) {
        return;
    }
    std::string line;
    auto unquote = [](std::string s) {
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
            return s.substr(1, s.size() - 2);
        }
        return s;
    };
    while (std::getline(in, line)) {
        if (line.rfind("ID=", 0) == 0) {
            idOut = unquote(line.substr(3));
        } else if (line.rfind("PRETTY_NAME=", 0) == 0) {
            prettyOut = unquote(line.substr(12));
        }
    }
}

std::string makeOpId(uint64_t seq) {
    return "op-" + std::to_string(QDateTime::currentSecsSinceEpoch()) + "-" + std::to_string(seq);
}

}  // namespace

LinuxSysupdateRunner::LinuxSysupdateRunner(QObject* parent) : QObject(parent) {}

std::vector<BackendInfo> LinuxSysupdateRunner::detectBackends() const {
    std::vector<BackendInfo> out;
    if (ostreeBooted()) {
        out.push_back({"rpm-ostree", "rpm-ostree", "ostree", true, true});
    } else if (commandExists("checkupdates")) {
        out.push_back({"pacman", "Pacman", "system", true, true});
    } else if (commandExists("dnf")) {
        out.push_back({"dnf", "DNF", "system", true, true});
    } else if (commandExists("apt") && commandExists("apt-get")) {
        // Gentoo can carry an unrelated JDK tool named apt next to emerge; only Debian's apt ships apt-get.
        out.push_back({"apt", "APT", "system", true, true});
    } else if (commandExists("zypper")) {
        out.push_back({"zypper", "Zypper", "system", true, true});
    } else if (commandExists("xbps-install")) {
        out.push_back({"xbps", "XBPS", "system", true, true});
    }
    if (commandExists("paru")) {
        out.push_back({"paru", "Paru (AUR)", "aur", true, true});
    } else if (commandExists("yay")) {
        out.push_back({"yay", "Yay (AUR)", "aur", true, true});
    }
    if (commandExists("flatpak")) {
        out.push_back({"flatpak", "Flatpak", "flatpak", false, false});
    }
    // Homebrew: also check the standard Linux prefix when brew is not on PATH.
    for (const char* p : {"brew", "/home/linuxbrew/.linuxbrew/bin/brew"}) {
        if (!QStandardPaths::findExecutable(QString::fromLatin1(p)).isEmpty()) {
            out.push_back({"homebrew", "Homebrew", "homebrew", false, false});
            break;
        }
    }
    return out;
}

std::vector<UpdatePackage> LinuxSysupdateRunner::parseCheckupdatesOutput(std::string_view output) {
    std::vector<UpdatePackage> out;
    std::istringstream iss{std::string(output)};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) {
            continue;
        }
        // checkupdates format: "<name> <from> -> <to>"
        std::istringstream ls(line);
        std::string name, fromVer, arrow, toVer;
        if (ls >> name >> fromVer >> arrow >> toVer && arrow == "->") {
            out.push_back({name, "system", "pacman", fromVer, toVer, 0});
        }
    }
    return out;
}

std::vector<UpdatePackage> LinuxSysupdateRunner::parseFlatpakOutput(std::string_view output) {
    std::vector<UpdatePackage> out;
    std::istringstream iss{std::string(output)};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) {
            continue;
        }
        const size_t tab = line.find('\t');
        const std::string name = (tab == std::string::npos) ? line : line.substr(0, tab);
        if (!name.empty()) {
            out.push_back({name, "flatpak", "flatpak", {}, {}, 0});
        }
    }
    return out;
}

std::optional<std::vector<UpdatePackage>> LinuxSysupdateRunner::parseOstreeStatus(std::string_view output) {
    const auto doc = ipc::JsonDoc::parse(output);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) return std::nullopt;
    std::vector<UpdatePackage> result;
    auto* cached = yyjson_obj_get(doc.root(), "cached-update");
    const auto version = ipc::json::getStr(cached, "version").value_or("");
    if (version.empty() || !ipc::json::getStr(cached, "deployment").value_or("").empty()) return result;

    std::string_view booted;
    size_t i, count;
    yyjson_val* deployment;
    yyjson_arr_foreach(yyjson_obj_get(doc.root(), "deployments"), i, count, deployment) {
        const auto installed = ipc::json::getStr(deployment, "version").value_or("");
        if (ipc::json::getBool(deployment, "staged").value_or(false) && installed == version) return result;
        if (ipc::json::getBool(deployment, "booted").value_or(false)) booted = installed;
    }
    if (booted != version) {
        result.push_back({std::string(ipc::json::getStr(cached, "origin").value_or("system")),
                          "ostree", "rpm-ostree", std::string(booted), std::string(version), 0, true});
    }
    return result;
}

void LinuxSysupdateRunner::runCheck(bool, CheckCallback done) {
    canceled_ = false;
    QString program;
    QStringList args;
    enum class Check { Pacman, Flatpak, OstreeRefresh, OstreeStatus };
    Check kind;
    if (ostreeBooted()) {
        program = "rpm-ostree";
        args = {"upgrade", "--check"};
        kind = Check::OstreeRefresh;
    } else if (commandExists("checkupdates")) {
        program = "checkupdates";
        kind = Check::Pacman;
    } else if (commandExists("flatpak")) {
        program = "flatpak";
        args = {"remote-ls", "--updates", "--columns=application,version"};
        kind = Check::Flatpak;
    } else {
        done({}, {"no-backend", "no supported update checker found", {}});
        return;
    }

    auto* proc = new QProcess(this);
    activeProc_ = proc;
    const auto finish = [this, proc, done = std::move(done)](std::vector<UpdatePackage> packages, ErrorInfo error) {
        if (activeProc_ != proc) return;
        activeProc_ = nullptr;
        proc->deleteLater();
        done(std::move(packages), std::move(error));
    };
    connect(proc, &QProcess::errorOccurred, this, [proc, finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish({}, {"backend-failed", proc->errorString().toStdString(), {}});
    });
    connect(proc, &QProcess::finished, this, [this, proc, kind, finish](int exitCode, QProcess::ExitStatus status) mutable {
        if (canceled_) {
            finish({}, {"cancelled", "operation cancelled", {}});
            return;
        }
        const auto stdoutData = proc->readAllStandardOutput();
        const auto stderrData = proc->readAllStandardError();
        if (status == QProcess::NormalExit) {
            if (kind == Check::Pacman && exitCode == 2) {
                finish({}, {});
                return;
            }
            if (kind == Check::OstreeRefresh && (exitCode == 0 || exitCode == kOstreeUpdateAvailable)) {
                kind = Check::OstreeStatus;
                proc->start("rpm-ostree", {"status", "--json"});
                return;
            }
            if (exitCode == 0 && kind == Check::OstreeStatus) {
                if (auto packages = parseOstreeStatus(stdoutData.toStdString())) {
                    finish(std::move(*packages), {});
                } else {
                    finish({}, {"backend-failed", "invalid rpm-ostree status response", {}});
                }
                return;
            }
            if (exitCode == 0 && (kind == Check::Pacman || kind == Check::Flatpak)) {
                finish(kind == Check::Pacman ? parseCheckupdatesOutput(stdoutData.toStdString())
                                             : parseFlatpakOutput(stdoutData.toStdString()), {});
                return;
            }
        }
        finish({}, {"backend-failed", stderrData.toStdString(), {}});
    });
    proc->start(program, args);
}

void LinuxSysupdateRunner::runUpgrade(const UpgradeOptions& opts, LogCallback onLog, UpgradeCallback done) {
    if (opts.dryRun) {
        if (onLog) {
            onLog("[dry-run] simulated upgrade completed");
        }
        done(true, {});
        return;
    }
    if (opts.customCommand.empty()) {
        done(false, {"invalid-request", "non-interactive upgrade requires customCommand or flatpak", {}});
        return;
    }
    canceled_ = false;
    auto* proc = new QProcess(this);
    activeProc_ = proc;
    QObject::connect(proc, &QProcess::readyReadStandardOutput, this, [proc, onLog]() {
        if (onLog) {
            onLog(proc->readAllStandardOutput().toStdString());
        }
    });
    QObject::connect(proc, &QProcess::finished, this,
                     [this, proc, cb = std::move(done)](int exitCode, QProcess::ExitStatus) mutable {
                         if (activeProc_ == proc) {
                             activeProc_ = nullptr;
                         }
                         const QString err = proc->errorString();
                         proc->deleteLater();
                         if (canceled_) {
                             cb(false, {"cancelled", "upgrade cancelled", {}});
                             return;
                         }
                         if (exitCode != 0) {
                             cb(false, {"backend-failed", err.toStdString(), {}});
                             return;
                         }
                         cb(true, {});
                     });
    proc->start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QString::fromStdString(opts.customCommand)});
}

void LinuxSysupdateRunner::cancel() {
    canceled_ = true;
    if (activeProc_ != nullptr && activeProc_->state() != QProcess::NotRunning) {
        activeProc_->terminate();
    }
}

SysupdateManager::SysupdateManager(
    std::string runningVersion,
    std::string stateDir,
    std::unique_ptr<ISysupdateRunner> runner,
    QObject* parent)
    : QObject(parent),
      stateDir_(stateDir.empty() ? resolveStateDir() : std::move(stateDir)),
      runner_(std::move(runner)) {
    state_.intervalSeconds = kDefaultIntervalSec;
    state_.shellRunningVersion = std::move(runningVersion);
    readOsRelease(state_.distro, state_.distroPretty);
    if (runner_ != nullptr) {
        state_.backends = runner_->detectBackends();
    }
    loadPersisted();

    schedTimer_.setSingleShot(true);
    connect(&schedTimer_, &QTimer::timeout, this, [this]() { refresh(false, true); });
}

void SysupdateManager::loadPersisted() {
    const fs::path p = fs::path(stateDir_) / "sysupdate.json";
    std::ifstream in(p);
    if (!in.is_open()) {
        return;
    }
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return;
    }
    state_.lastCheckUnix = ipc::json::getInt(doc.root(), "lastCheckUnix").value_or(0);
    state_.lastSuccessUnix = ipc::json::getInt(doc.root(), "lastSuccessUnix").value_or(0);
    if (yyjson_val* pkgs = yyjson_obj_get(doc.root(), "packages"); pkgs && yyjson_is_arr(pkgs)) {
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(pkgs, idx, max, item) {
            if (!yyjson_is_obj(item)) {
                continue;
            }
            UpdatePackage up;
            up.name = std::string(ipc::json::getStr(item, "name").value_or(""));
            up.repo = std::string(ipc::json::getStr(item, "repo").value_or("system"));
            up.backend = std::string(ipc::json::getStr(item, "backend").value_or(""));
            up.fromVersion = std::string(ipc::json::getStr(item, "fromVersion").value_or(""));
            up.toVersion = std::string(ipc::json::getStr(item, "toVersion").value_or(""));
            up.sizeBytes = ipc::json::getInt(item, "sizeBytes").value_or(0);
            if (!up.name.empty()) {
                state_.packages.push_back(std::move(up));
            }
        }
    }
    state_.count = static_cast<int>(state_.packages.size());
}

void SysupdateManager::savePersisted() const {
    std::error_code ec;
    fs::create_directories(stateDir_, ec);
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addInt(root, "lastCheckUnix", state_.lastCheckUnix);
    doc.addInt(root, "lastSuccessUnix", state_.lastSuccessUnix);
    yyjson_mut_val* pkgs = doc.newArr();
    for (const auto& p : state_.packages) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "name", p.name);
        doc.addStr(item, "repo", p.repo);
        doc.addStr(item, "backend", p.backend);
        if (!p.fromVersion.empty()) {
            doc.addStr(item, "fromVersion", p.fromVersion);
        }
        if (!p.toVersion.empty()) {
            doc.addStr(item, "toVersion", p.toVersion);
        }
        if (p.sizeBytes > 0) {
            doc.addInt(item, "sizeBytes", p.sizeBytes);
        }
        doc.arrAddVal(pkgs, item);
    }
    doc.addVal(root, "packages", pkgs);

    QSaveFile save(QString::fromStdString((fs::path(stateDir_) / "sysupdate.json").string()));
    if (!save.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    const std::string out = doc.toNdjson();
    save.write(out.data(), static_cast<qint64>(out.size()));
    save.commit();
}

void SysupdateManager::rearmScheduler() {
    schedTimer_.stop();
    if (holders_.empty() || state_.intervalSeconds <= 0) {
        state_.nextCheckUnix = 0;
        return;
    }
    const int64_t now = QDateTime::currentSecsSinceEpoch();
    const int64_t target = std::max(state_.lastCheckUnix + state_.intervalSeconds, now + 120);
    state_.nextCheckUnix = target;
    const int64_t delayMs = std::clamp<int64_t>((target - now) * 1000, 1000, 24LL * 3600 * 1000);
    schedTimer_.start(static_cast<int>(delayMs));
}

void SysupdateManager::acquire(uint64_t connId) {
    holders_.insert(connId);
    rearmScheduler();
}

void SysupdateManager::release(uint64_t connId) {
    holders_.erase(connId);
    rearmScheduler();
}

void SysupdateManager::setInterval(int seconds) {
    if (seconds > 0 && seconds < kMinIntervalSec) {
        seconds = kMinIntervalSec;
    }
    state_.intervalSeconds = std::max(0, seconds);
    rearmScheduler();
    publishState();
}

void SysupdateManager::setExcluded(const std::vector<std::string>& repos) {
    excluded_.clear();
    for (const auto& b : state_.backends) {
        if (b.repo == "system") {
            continue;
        }
        if (std::find(repos.begin(), repos.end(), b.repo) != repos.end()) {
            excluded_.insert(b.repo);
        }
    }
}

void SysupdateManager::appendLog(const std::string& line) {
    if (line.empty()) {
        return;
    }
    state_.recentLog.push_back(line);
    if (state_.recentLog.size() > kRecentLogCap) {
        state_.recentLog.erase(state_.recentLog.begin(),
                               state_.recentLog.begin() + static_cast<ptrdiff_t>(state_.recentLog.size() - kRecentLogCap));
    }
}

void SysupdateManager::refresh(bool force, bool) {
    if (state_.phase == "upgrading" || state_.phase == "refreshing") {
        return;
    }
    if (runner_ == nullptr || state_.backends.empty()) {
        state_.hasError = true;
        state_.error = {"no-backend", "no supported package manager found", {}};
        publishState();
        return;
    }

    state_.phase = "refreshing";
    state_.hasError = false;
    state_.error = {};
    state_.operationId = makeOpId(++opSeq_);
    state_.operationStartedUnix = QDateTime::currentSecsSinceEpoch();
    publishState();

    runner_->runCheck(force, [this](std::vector<UpdatePackage> pkgs, ErrorInfo err) {
        const int64_t now = QDateTime::currentSecsSinceEpoch();
        state_.lastCheckUnix = now;
        if (!err.code.empty()) {
            state_.phase = "error";
            state_.hasError = true;
            state_.error = std::move(err);
        } else {
            state_.phase = "idle";
            state_.packages = std::move(pkgs);
            state_.count = static_cast<int>(state_.packages.size());
            state_.lastSuccessUnix = now;
            savePersisted();
        }
        state_.operationId.clear();
        state_.operationStartedUnix = 0;
        rearmScheduler();
        publishState();
    });
}

bool SysupdateManager::upgrade(const UpgradeOptions& opts, std::string* errOut) {
    if (state_.backends.empty() || runner_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "no backend available";
        }
        return false;
    }
    if (state_.phase == "upgrading" || state_.phase == "refreshing") {
        if (errOut != nullptr) {
            *errOut = "operation already running";
        }
        return false;
    }
    state_.phase = "upgrading";
    state_.hasError = false;
    state_.error = {};
    state_.operationId = makeOpId(++opSeq_);
    state_.operationStartedUnix = QDateTime::currentSecsSinceEpoch();
    publishState();

    runner_->runUpgrade(
        opts,
        [this](const std::string& line) {
            appendLog(line);
            publishState();
        },
        [this](bool ok, ErrorInfo err) {
            if (!ok) {
                state_.phase = "error";
                state_.hasError = true;
                state_.error = std::move(err);
            } else {
                state_.phase = "idle";
                state_.packages.clear();
                state_.count = 0;
                savePersisted();
            }
            state_.operationId.clear();
            state_.operationStartedUnix = 0;
            publishState();
        });
    return true;
}

void SysupdateManager::cancel() {
    if (runner_ != nullptr) {
        runner_->cancel();
    }
}

void SysupdateManager::publishState() {
    if (ipcServer_ == nullptr) {
        return;
    }
    ipcServer_->publishEvent("sysupdate", [this](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, state_);
        return obj;
    });
}

void SysupdateManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const UpdateState& st) {
    doc.addStr(obj, "phase", st.phase);
    if (!st.distro.empty()) {
        doc.addStr(obj, "distro", st.distro);
    }
    if (!st.distroPretty.empty()) {
        doc.addStr(obj, "distroPretty", st.distroPretty);
    }

    yyjson_mut_val* backends = doc.newArr();
    for (const auto& b : st.backends) {
        yyjson_mut_val* bo = doc.newObj();
        doc.addStr(bo, "id", b.id);
        doc.addStr(bo, "displayName", b.displayName);
        doc.addStr(bo, "repo", b.repo);
        doc.addBool(bo, "needsAuth", b.needsAuth);
        doc.addBool(bo, "runsInTerminal", b.runsInTerminal);
        doc.arrAddVal(backends, bo);
    }
    doc.addVal(obj, "backends", backends);

    yyjson_mut_val* pkgs = doc.newArr();
    for (const auto& p : st.packages) {
        yyjson_mut_val* po = doc.newObj();
        doc.addStr(po, "name", p.name);
        doc.addStr(po, "repo", p.repo);
        doc.addStr(po, "backend", p.backend);
        if (!p.fromVersion.empty()) {
            doc.addStr(po, "fromVersion", p.fromVersion);
        }
        if (!p.toVersion.empty()) {
            doc.addStr(po, "toVersion", p.toVersion);
        }
        if (p.sizeBytes > 0) {
            doc.addInt(po, "sizeBytes", p.sizeBytes);
        }
        if (p.needsReboot) {
            doc.addBool(po, "needsReboot", true);
        }
        doc.arrAddVal(pkgs, po);
    }
    doc.addVal(obj, "packages", pkgs);

    doc.addInt(obj, "count", st.count);
    doc.addInt(obj, "intervalSeconds", st.intervalSeconds);
    if (st.lastCheckUnix > 0) {
        doc.addInt(obj, "lastCheckUnix", st.lastCheckUnix);
    }
    if (st.lastSuccessUnix > 0) {
        doc.addInt(obj, "lastSuccessUnix", st.lastSuccessUnix);
    }
    if (st.nextCheckUnix > 0) {
        doc.addInt(obj, "nextCheckUnix", st.nextCheckUnix);
    }
    if (!st.operationId.empty()) {
        doc.addStr(obj, "operationId", st.operationId);
    }
    if (st.operationStartedUnix > 0) {
        doc.addInt(obj, "operationStartedUnix", st.operationStartedUnix);
    }
    if (!st.recentLog.empty()) {
        yyjson_mut_val* logs = doc.newArr();
        for (const auto& l : st.recentLog) {
            doc.arrAddStr(logs, l);
        }
        doc.addVal(obj, "recentLog", logs);
    }
    if (st.hasError) {
        yyjson_mut_val* eo = doc.newObj();
        doc.addStr(eo, "code", st.error.code);
        doc.addStr(eo, "message", st.error.message);
        if (!st.error.hint.empty()) {
            doc.addStr(eo, "hint", st.error.hint);
        }
        doc.addVal(obj, "error", eo);
    }

    yyjson_mut_val* shell = doc.newObj();
    doc.addStaticStr(shell, "installMethod", "unknown");
    doc.addStaticStr(shell, "channel", "unknown");
    if (!st.shellRunningVersion.empty()) {
        doc.addStr(shell, "running", st.shellRunningVersion);
    }
    doc.addBool(shell, "restartPending", false);
    doc.addVal(obj, "shell", shell);

    yyjson_mut_val* reboot = doc.newObj();
    doc.addBool(reboot, "recommended", false);
    doc.addVal(reboot, "packages", doc.newArr());
    doc.addVal(obj, "reboot", reboot);
}

void SysupdateManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("sysupdate");
    server.registerSubscriptionService("sysupdate", [this](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, state_);
        return obj;
    });

    server.router().handlePrefix("sysupdate.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "sysupdate.getState") {
            conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, state_);
                return obj;
            });
            return;
        }
        if (req.method == "sysupdate.refresh") {
            const bool force = ipc::json::getBool(req.params, "force").value_or(false);
            const bool bg = ipc::json::getBool(req.params, "background").value_or(false);
            if (yyjson_val* excl = yyjson_obj_get(req.params, "excluded"); excl != nullptr && yyjson_is_arr(excl)) {
                std::vector<std::string> repos;
                size_t idx = 0;
                size_t max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(excl, idx, max, item) {
                    if (yyjson_is_str(item)) {
                        repos.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                    }
                }
                setExcluded(repos);
            }
            refresh(force, bg);
            conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, state_);
                return obj;
            });
            return;
        }
        if (req.method == "sysupdate.setExcluded") {
            std::vector<std::string> repos;
            if (yyjson_val* excl = yyjson_obj_get(req.params, "excluded"); excl != nullptr && yyjson_is_arr(excl)) {
                size_t idx = 0;
                size_t max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(excl, idx, max, item) {
                    if (yyjson_is_str(item)) {
                        repos.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                    }
                }
            }
            setExcluded(repos);
            conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, state_);
                return obj;
            });
            return;
        }
        if (req.method == "sysupdate.upgrade") {
            UpgradeOptions opts;
            opts.includeFlatpak = ipc::json::getBool(req.params, "includeFlatpak").value_or(true);
            opts.includeHomebrew = ipc::json::getBool(req.params, "includeHomebrew").value_or(true);
            opts.includeAur = ipc::json::getBool(req.params, "includeAUR").value_or(true);
            opts.dryRun = ipc::json::getBool(req.params, "dry").value_or(false);
            opts.interactive = ipc::json::getBool(req.params, "interactive").value_or(false);
            opts.customCommand = std::string(ipc::json::getStr(req.params, "customCommand").value_or(""));
            opts.terminal = std::string(ipc::json::getStr(req.params, "terminal").value_or(""));
            std::string err;
            if (!upgrade(opts, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, state_);
                return obj;
            });
            return;
        }
        if (req.method == "sysupdate.cancel") {
            cancel();
            conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, state_);
                return obj;
            });
            return;
        }
        if (req.method == "sysupdate.acquire") {
            acquire(conn.connectionId());
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "sysupdate.release") {
            release(conn.connectionId());
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "sysupdate.setInterval") {
            const auto secs = ipc::json::getInt(req.params, "seconds");
            if (!secs.has_value()) {
                conn.respondError(req.id, "seconds is required");
                return;
            }
            setInterval(static_cast<int>(*secs));
            conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, state_);
                return obj;
            });
            return;
        }
        if (req.method == "sysupdate.repoStatus") {
            conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addVal(obj, "legacy", doc.newArr());
                doc.addStaticStr(obj, "command", "dms migrate dux");
                return obj;
            });
            return;
        }
        if (req.method == "sysupdate.releases") {
            conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addInt(obj, "fetchedAt", QDateTime::currentSecsSinceEpoch());
                doc.addVal(obj, "releases", doc.newArr());
                return obj;
            });
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::sysupdate
