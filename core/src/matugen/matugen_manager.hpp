#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QThread>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace dms::matugen {

struct Options {
    std::string stateDir;
    std::string shellDir;
    std::string configDir;
    std::string kind;
    std::string value;
    std::string mode;
    std::string iconTheme = "System Default";
    std::string matugenType = "scheme-tonal-spot";
    double contrast = 0.0;
    std::string sourceMode = "dominant";
    std::string seedColor;
    std::string spec = "2021";
    std::string surfaceTint;
    std::string stockColors;
    std::string skipTemplates;
    std::string terminalPalette;
    int terminalOpacity = 0;
    bool runUserTemplates = true;
    bool colorsOnly = false;
    bool colorsJsonOnly = false;
    bool syncModeWithPortal = false;
    bool chromiumPolicy = false;
    bool browserProfiles = false;
    bool terminalsAlwaysDark = false;
    bool iconFolders = false;
    std::string iconAppStyle = "color";
    std::string iconShape;
    bool iconGradient = false;
    std::string iconTileColor = "theme";
    std::string iconColorSource = "score";
    std::string iconTileStyle = "tonal";
    int iconTileTone = -1;
    int iconOwnTone = -1;
    std::string iconFileStyle = "standard";
    bool iconNoHighlight = false;
    std::string iconOwnTile = "theme";
    bool iconNoInitials = false;
    bool iconShadow = false;
    int iconFinishStrength = -1;
};

struct BuildResult {
    bool changed = false;
    std::string colorsJson;
    std::string primaryDark;
    std::string primaryLight;
    std::string secondaryDark;
    std::string secondaryLight;
};

struct Waiter {
    uint64_t connId = 0;
    ipc::RequestId reqId;
};

/// Single-flight / latest-wins async matugen runner with non-blocking IPC queueing.
class MatugenManager : public QObject {
    Q_OBJECT

public:
    using RunFn = std::function<void(const Options& opts, std::function<void(bool ok, std::string err)> done)>;

    explicit MatugenManager(RunFn runner = {}, QObject* parent = nullptr);
    ~MatugenManager() override;

    [[nodiscard]] bool isRunning() const noexcept { return running_; }
    [[nodiscard]] bool hasPending() const noexcept { return pending_.has_value(); }
    [[nodiscard]] bool supportsSmart() const noexcept { return smartSupported_; }

    void submit(const Options& opts, std::optional<Waiter> waiter);
    void registerIpc(ipc::IpcServer& server);

    static bool runBuild(const Options& opts, BuildResult* resultOut = nullptr, std::string* errOut = nullptr);
    static std::string checkTemplatesJson();
    static std::optional<std::string> previewSchemesJson(
        const std::string& sourceColor,
        double contrast,
        const std::string& imagePath,
        const std::string& spec,
        std::string* errOut = nullptr);
    static bool syncQtengineConfig(
        const std::string& configDir,
        const std::string& iconTheme,
        std::string* errOut = nullptr);

private:
    void startNext();
    void finishCurrent(bool ok, const std::string& err);

    RunFn runner_;
    bool smartSupported_ = false;
    bool running_ = false;
    bool lastBuildNoChanges_ = false;
    std::vector<Waiter> activeWaiters_;
    std::optional<Options> pending_;
    std::vector<Waiter> pendingWaiters_;
    QThread* activeThread_ = nullptr;
    std::mutex extractMu_;
    std::vector<QThread*> extractThreads_;
    std::unordered_map<std::string, std::string> extractCache_;
    std::deque<std::string> extractOrder_;
    std::atomic<bool> shuttingDown_{false};
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::matugen
