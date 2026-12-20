#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace dms::wallpaper {

struct ScheduleConfig {
    bool enabled = false;
    std::string mode = "interval";
    int intervalSec = 300;
    std::string time;
};

struct Config {
    bool perMonitor = false;
    ScheduleConfig global;
    std::map<std::string, ScheduleConfig> monitors;
};

struct State {
    Config config;
    int64_t nextRotationMs = 0;
    uint64_t cycleSeq = 0;
    std::string target;
};

struct Folder {
    std::string path;
    bool recursive = false;
};

struct Item {
    std::string path;
    std::string folder;
    int64_t size = 0;
    int64_t mtime = 0;
    int width = 0;
    int height = 0;
};

struct Library {
    std::vector<Item> items;
    std::vector<std::string> missing;
    bool truncated = false;
};

/// Manages wallpaper rotation timers and fast filesystem wallpaper scanning.
class WallpaperManager : public QObject {
    Q_OBJECT

public:
    explicit WallpaperManager(QObject* parent = nullptr);
    ~WallpaperManager() override;

    [[nodiscard]] State getState() const;
    void setConfig(const Config& cfg);
    void resetSchedule(const std::string& target = {});

    [[nodiscard]] static Library listWallpapers(
        const std::vector<Folder>& folders, const std::vector<std::string>& extensions, size_t maxItems = 50000);
    static void populateDimensions(std::vector<Item>& items);
    [[nodiscard]] static std::vector<std::string> suggestFolders(const std::vector<std::string>& existing);
    [[nodiscard]] static bool folderListed(const std::string& path, const std::vector<std::string>& folders);
    [[nodiscard]] static std::string folderOf(const std::string& path, const std::vector<Folder>& folders);

    void registerIpc(ipc::IpcServer& server);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);

private:
    void armTimerAndNotify(bool incrementSeq, const std::string& target);

    mutable std::shared_mutex mu_;
    State state_;
    QTimer rotationTimer_;
    ipc::IpcServer* ipcServer_ = nullptr;
    std::mutex glowMu_;
    std::vector<QThread*> glowThreads_;
    std::atomic<bool> shuttingDown_{false};
};

}  // namespace dms::wallpaper
