#pragma once

#include "ipc/ipc_server.hpp"
#include "wayland/wl_shared_context.hpp"

#include <QObject>
#include <QSocketNotifier>

#include <cstdint>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>

struct sqlite3;
struct wl_seat;
struct ext_data_control_manager_v1;
struct ext_data_control_device_v1;
struct ext_data_control_source_v1;

namespace dms::clipboard {

struct Config {
    int maxHistory = 100;
    int64_t maxEntrySize = 5LL * 1024LL * 1024LL;
    int autoClearDays = 0;
    bool clearAtStartup = false;
    bool disabled = false;
    int maxPinned = 25;
};

struct Entry {
    uint64_t id = 0;
    std::string data;  // Raw bytes (base64 on JSON wire).
    std::string mimeType;
    std::string preview;
    int size = 0;
    int64_t timestampMs = 0;
    bool isImage = false;
    uint64_t hash = 0;
    bool pinned = false;
    std::string altData;
    std::string altMimeType;
};

struct SearchParams {
    std::string query;
    std::string mimeType;
    std::string type;
    std::optional<bool> isImage;
    int limit = 50;
    int offset = 0;
    std::optional<bool> pinned;
};

struct SearchResult {
    std::vector<Entry> entries;
    int total = 0;
    bool hasMore = false;
};

struct SelectionOffer {
    std::string mimeType;
    std::string data;
};

struct State {
    bool enabled = false;
    uint64_t revision = 0;
    int historyCount = 0;
    int pinnedCount = 0;
    std::optional<Entry> current;
};

struct ExportEntryResult {
    std::string filePath;
    std::string fileUrl;
    std::string uriList;
    std::string mimeType;
    bool isTemp = false;
    std::string portalKey;
};

/// SQLite-WAL backed clipboard history store + ext_data_control_v1 Wayland integration.
class ClipboardManager : public QObject {
    Q_OBJECT

public:
    ClipboardManager(
        wayland::WlSharedContext* wlCtx = nullptr,
        std::string configPath = {},
        std::string dbPath = {},
        QObject* parent = nullptr);
    ~ClipboardManager() override;

    ClipboardManager(const ClipboardManager&) = delete;
    ClipboardManager& operator=(const ClipboardManager&) = delete;

    [[nodiscard]] Config getConfig() const;
    bool setConfig(const Config& cfg, std::string* errOut = nullptr);

    [[nodiscard]] State getState() const;
    std::optional<Entry> storeEntry(
        std::string data,
        std::string mimeType,
        bool pinned = false,
        std::string altData = {},
        std::string altMimeType = {},
        std::string* errOut = nullptr);
    bool copyTextOrBytes(std::string data, std::string mimeType, std::string* errOut = nullptr);
    bool copyFile(const std::string& filePath, std::string* errOut = nullptr);
    bool copyFiles(const std::vector<std::string>& filePaths, bool cut, std::string* errOut = nullptr);
    bool copyFileContents(const std::string& filePath, const std::string& mimeType, std::string* errOut = nullptr);
    bool copyEntryById(uint64_t id, bool textOnly = false, std::string* errOut = nullptr);
    [[nodiscard]] std::optional<ExportEntryResult> exportEntryFile(uint64_t id, std::string* errOut = nullptr);

    [[nodiscard]] std::optional<Entry> getEntry(uint64_t id) const;
    [[nodiscard]] std::vector<Entry> getHistory(int limit = 100, int offset = 0, bool includeData = false) const;
    [[nodiscard]] SearchResult search(const SearchParams& params) const;
    [[nodiscard]] std::vector<Entry> getPinnedEntries() const;
    [[nodiscard]] int getPinnedCount() const;

    bool deleteEntry(uint64_t id);
    int deleteEntries(const std::vector<uint64_t>& ids);
    int deleteMatching(const std::string& query, const std::string& type = {});
    void clearHistory(bool keepPinned = true);
    bool pinEntry(uint64_t id, std::string* errOut = nullptr);
    bool unpinEntry(uint64_t id);
    bool editEntry(uint64_t id, std::string newData, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);

    static uint64_t fnv1a64(std::string_view data) noexcept;
    static std::string makePreview(std::string_view data, std::string_view mimeType);
    static bool isImageMime(std::string_view mimeType) noexcept;
    static void serializeEntry(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Entry& e, bool includeData);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);
    static void serializeConfig(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Config& cfg);

private:
    bool openDatabase();
    void repairInvalidPreviewsLocked();
    void loadConfig();
    bool saveConfig(const Config& cfg, std::string* errOut) const;
    void pruneLocked();
    void refreshState();

    void setupWayland();
    void tryBindDevice();
    void setWaylandSelection(std::string data, std::string mimeType);
    void setWaylandSelection(std::vector<SelectionOffer> offers);
    void receiveOffer(void* offerPtr, std::string mimeType);
    std::string exportPortalFiles(const std::vector<std::string>& paths);

    std::mutex portalMu_;
    std::string portalKey_;

    wayland::WlSharedContext* wlCtx_ = nullptr;
    std::string configPath_;
    std::string dbPath_;
    sqlite3* db_ = nullptr;

    mutable std::shared_mutex mu_;
    Config config_;
    State state_;
    uint64_t revision_ = 0;

    wl_seat* seat_ = nullptr;
    ext_data_control_manager_v1* dataControlMgr_ = nullptr;
    ext_data_control_device_v1* dataDevice_ = nullptr;
    ext_data_control_source_v1* activeSource_ = nullptr;
    std::vector<SelectionOffer> activeSelectionOffers_;
    std::unordered_map<void*, std::vector<std::string>> offerMimes_;
    std::vector<std::unique_ptr<QSocketNotifier>> activePipeReaders_;

    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::clipboard
