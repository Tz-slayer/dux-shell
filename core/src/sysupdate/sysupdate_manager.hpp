#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QProcess>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace dms::sysupdate {

struct UpdatePackage {
    std::string name;
    std::string repo;     // "system", "aur", "flatpak", "ostree", "homebrew"
    std::string backend;  // e.g. "pacman", "flatpak", "homebrew"
    std::string fromVersion;
    std::string toVersion;
    int64_t sizeBytes = 0;
    bool needsReboot = false;
};

struct BackendInfo {
    std::string id;
    std::string displayName;
    std::string repo;
    bool needsAuth = false;
    bool runsInTerminal = false;
};

struct ErrorInfo {
    std::string code;
    std::string message;
    std::string hint;
};

struct UpgradeOptions {
    bool includeFlatpak = true;
    bool includeHomebrew = true;
    bool includeAur = true;
    bool dryRun = false;
    bool interactive = false;
    std::string customCommand;
    std::string terminal;
    std::vector<std::string> terminalArgs;
    std::vector<std::string> ignored;
};

struct UpdateState {
    std::string phase = "idle";  // "idle", "refreshing", "upgrading", "error"
    std::string distro;
    std::string distroPretty;
    std::vector<BackendInfo> backends;
    std::vector<UpdatePackage> packages;
    int count = 0;
    int intervalSeconds = 24 * 60 * 60;
    int64_t lastCheckUnix = 0;
    int64_t lastSuccessUnix = 0;
    int64_t nextCheckUnix = 0;
    std::string operationId;
    int64_t operationStartedUnix = 0;
    std::vector<std::string> recentLog;
    bool hasError = false;
    ErrorInfo error;
    std::string shellRunningVersion;
};

class ISysupdateRunner {
public:
    using CheckCallback = std::function<void(std::vector<UpdatePackage>, ErrorInfo err)>;
    using UpgradeCallback = std::function<void(bool ok, ErrorInfo err)>;
    using LogCallback = std::function<void(const std::string& line)>;

    virtual ~ISysupdateRunner() = default;

    [[nodiscard]] virtual std::vector<BackendInfo> detectBackends() const = 0;
    virtual void runCheck(bool force, CheckCallback done) = 0;
    virtual void runUpgrade(const UpgradeOptions& opts, LogCallback onLog, UpgradeCallback done) = 0;
    virtual void cancel() = 0;
};

/// Real Linux package manager runner over QProcess (checkupdates/pacman/dnf/apt/zypper/flatpak).
class LinuxSysupdateRunner final : public QObject, public ISysupdateRunner {
    Q_OBJECT

public:
    explicit LinuxSysupdateRunner(QObject* parent = nullptr);

    [[nodiscard]] std::vector<BackendInfo> detectBackends() const override;
    void runCheck(bool force, CheckCallback done) override;
    void runUpgrade(const UpgradeOptions& opts, LogCallback onLog, UpgradeCallback done) override;
    void cancel() override;

    static std::vector<UpdatePackage> parseCheckupdatesOutput(std::string_view output);
    static std::vector<UpdatePackage> parseFlatpakOutput(std::string_view output);
    static std::optional<std::vector<UpdatePackage>> parseOstreeStatus(std::string_view output);

private:
    QProcess* activeProc_ = nullptr;
    bool canceled_ = false;
};

/// System update state manager, scheduler (active only while held), and IPC publisher.
class SysupdateManager : public QObject {
    Q_OBJECT

public:
    explicit SysupdateManager(
        std::string runningVersion = "0.5.0-cpp",
        std::string stateDir = {},
        std::unique_ptr<ISysupdateRunner> runner = nullptr,
        QObject* parent = nullptr);

    [[nodiscard]] const UpdateState& state() const noexcept { return state_; }

    void acquire(uint64_t connId);
    void release(uint64_t connId);
    void setInterval(int seconds);
    void setExcluded(const std::vector<std::string>& repos);
    void refresh(bool force, bool background = false);
    bool upgrade(const UpgradeOptions& opts, std::string* errOut = nullptr);
    void cancel();

    void registerIpc(ipc::IpcServer& server);

    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const UpdateState& st);

private:
    void loadPersisted();
    void savePersisted() const;
    void rearmScheduler();
    void publishState();
    void appendLog(const std::string& line);

    UpdateState state_;
    std::string stateDir_;
    std::unique_ptr<ISysupdateRunner> runner_;
    std::unordered_set<uint64_t> holders_;
    std::unordered_set<std::string> excluded_;  // repo kinds excluded from refresh
    QTimer schedTimer_;
    ipc::IpcServer* ipcServer_ = nullptr;
    uint64_t opSeq_ = 0;
};

}  // namespace dms::sysupdate
