#include "clipboard/clipboard_manager.hpp"
#include "clipboard/clipboard_writer.hpp"

#include "ext-data-control-v1-client-protocol.h"

#include <QByteArray>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDateTime>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QTimeZone>
#include <QUrl>
#include <sqlite3.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::clipboard {

namespace {

std::string dragTempDir() {
    const char* cache = std::getenv("XDG_CACHE_HOME");
    std::string base = (cache != nullptr && cache[0] != '\0') ? cache : "";
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        base = (home != nullptr && home[0] != '\0') ? (std::string(home) + "/.cache") : "/tmp";
    }
    return base + "/dms/dms-clipboard-drag";
}

std::string extensionForMime(std::string_view mimeType) {
    const size_t semi = mimeType.find(';');
    std::string base(mimeType.substr(0, semi));
    for (char& c : base) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    while (!base.empty() && std::isspace(static_cast<unsigned char>(base.back()))) base.pop_back();
    while (!base.empty() && std::isspace(static_cast<unsigned char>(base.front()))) base.erase(base.begin());
    if (base == "image/png") return ".png";
    if (base == "image/jpeg" || base == "image/jpg") return ".jpg";
    if (base == "image/webp") return ".webp";
    if (base == "image/gif") return ".gif";
    if (base == "image/svg+xml") return ".svg";
    if (base == "image/bmp") return ".bmp";
    if (base == "text/plain") return ".txt";
    return ".bin";
}

void removeDragFilesForEntry(const std::string& dir, uint64_t id) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
    const std::string prefix = "dms-clip-" + std::to_string(id) + "-";
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ent.is_regular_file(ec) && ent.path().filename().string().starts_with(prefix)) {
            fs::remove(ent.path(), ec);
        }
    }
}

void clearDragTempDir(const std::string& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ent.is_regular_file(ec)) {
            fs::remove(ent.path(), ec);
        }
    }
}

void cleanupExpiredDragFiles(const std::string& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::minutes(10);
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (ent.is_regular_file(ec) && ent.last_write_time(ec) < cutoff) {
            fs::remove(ent.path(), ec);
        }
    }
}

std::string pathFromFileUri(std::string_view uriLine) {
    const QUrl url = QUrl::fromEncoded(QByteArray::fromRawData(uriLine.data(), static_cast<qsizetype>(uriLine.size())));
    if (!url.isValid() || !url.isLocalFile()) {
        return {};
    }
    return url.toLocalFile().toStdString();
}

void parseUriListFiles(std::string_view data, std::vector<std::string>& urisOut, std::vector<std::string>& pathsOut) {
    std::error_code ec;
    size_t pos = 0;
    while (pos < data.size()) {
        const size_t nl = data.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos) ? data.substr(pos) : data.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? data.size() : nl + 1;
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.remove_suffix(1);
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) line.remove_prefix(1);
        if (line.empty() || line.front() == '#' || !line.starts_with("file://")) {
            continue;
        }
        const std::string path = pathFromFileUri(line);
        if (path.empty() || !fs::exists(path, ec)) {
            continue;
        }
        urisOut.push_back(QUrl::fromLocalFile(QString::fromStdString(path)).toString(QUrl::FullyEncoded).toStdString());
        pathsOut.push_back(path);
    }
}

std::pair<std::string, std::string> textOnlyPayload(const Entry& e) {
    if (!e.altMimeType.empty()) {
        return {e.altData, e.altMimeType};
    }
    if (e.mimeType != "text/uri-list") {
        return {e.data, e.mimeType};
    }
    std::string out;
    size_t pos = 0;
    while (pos < e.data.size()) {
        const size_t nl = e.data.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
            ? std::string_view(e.data).substr(pos)
            : std::string_view(e.data).substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? e.data.size() : nl + 1;
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.remove_suffix(1);
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) line.remove_prefix(1);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const std::string p = pathFromFileUri(line);
        if (!out.empty()) out.push_back('\n');
        out += p.empty() ? std::string(line) : p;
    }
    return {out, "text/plain;charset=utf-8"};
}

std::string defaultConfigPath() {
    const char* cfg = std::getenv("XDG_CONFIG_HOME");
    std::string base = (cfg != nullptr && cfg[0] != '\0') ? cfg : "";
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        base = (home != nullptr && home[0] != '\0') ? (std::string(home) + "/.config") : "/tmp";
    }
    return base + "/dms/clsettings.json";
}

std::string defaultDbPath() {
    const char* data = std::getenv("XDG_DATA_HOME");
    std::string base = (data != nullptr && data[0] != '\0') ? data : "";
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        base = (home != nullptr && home[0] != '\0') ? (std::string(home) + "/.local/share") : "/tmp";
    }
    return base + "/dms/clipboard.db";
}

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string formatIso8601Utc(int64_t ms) {
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(Qt::ISODateWithMs).toStdString();
}

Entry entryFromStatement(sqlite3_stmt* stmt, bool includeData) {
    Entry e;
    e.id = static_cast<uint64_t>(sqlite3_column_int64(stmt, 0));
    if (includeData) {
        const void* blob = sqlite3_column_blob(stmt, 1);
        const int bytes = sqlite3_column_bytes(stmt, 1);
        if (blob != nullptr && bytes > 0) {
            e.data.assign(static_cast<const char*>(blob), static_cast<size_t>(bytes));
        }
    }
    if (const unsigned char* m = sqlite3_column_text(stmt, 2)) {
        e.mimeType.assign(reinterpret_cast<const char*>(m));
    }
    if (const unsigned char* p = sqlite3_column_text(stmt, 3)) {
        e.preview.assign(reinterpret_cast<const char*>(p));
    }
    e.size = sqlite3_column_int(stmt, 4);
    e.timestampMs = sqlite3_column_int64(stmt, 5);
    e.isImage = sqlite3_column_int(stmt, 6) != 0;
    e.hash = static_cast<uint64_t>(sqlite3_column_int64(stmt, 7));
    e.pinned = sqlite3_column_int(stmt, 8) != 0;
    if (includeData) {
        const void* ablob = sqlite3_column_blob(stmt, 9);
        const int abytes = sqlite3_column_bytes(stmt, 9);
        if (ablob != nullptr && abytes > 0) {
            e.altData.assign(static_cast<const char*>(ablob), static_cast<size_t>(abytes));
        }
    }
    if (const unsigned char* am = sqlite3_column_text(stmt, 10)) {
        e.altMimeType.assign(reinterpret_cast<const char*>(am));
    }
    return e;
}

std::string detectImageMime(std::string_view data) {
    if (data.size() >= 8 &&
        static_cast<unsigned char>(data[0]) == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G' &&
        static_cast<unsigned char>(data[4]) == 0x0D && static_cast<unsigned char>(data[5]) == 0x0A &&
        static_cast<unsigned char>(data[6]) == 0x1A && static_cast<unsigned char>(data[7]) == 0x0A) {
        return "image/png";
    }
    if (data.size() >= 3 &&
        static_cast<unsigned char>(data[0]) == 0xFF &&
        static_cast<unsigned char>(data[1]) == 0xD8 &&
        static_cast<unsigned char>(data[2]) == 0xFF) {
        return "image/jpeg";
    }
    if (data.size() >= 6 && (data.substr(0, 6) == "GIF87a" || data.substr(0, 6) == "GIF89a")) {
        return "image/gif";
    }
    if (data.size() >= 12 && data.substr(0, 4) == "RIFF" && data.substr(8, 4) == "WEBP") {
        return "image/webp";
    }
    if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') {
        return "image/bmp";
    }
    if (data.size() >= 4 &&
        ((data[0] == 'I' && data[1] == 'I' && static_cast<unsigned char>(data[2]) == 0x2A && data[3] == 0x00) ||
         (data[0] == 'M' && data[1] == 'M' && data[2] == 0x00 && static_cast<unsigned char>(data[3]) == 0x2A))) {
        return "image/tiff";
    }
    return {};
}

constexpr int kLongTextThresholdBytes = 200;

size_t utf8SeqLen(std::string_view s, size_t i) noexcept {
    const auto b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80) {
        return 1;
    }
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        if (i + 1 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[i + 1]);
            if ((b1 & 0xC0) == 0x80) {
                return 2;
            }
        }
        return 0;
    }
    if (b0 >= 0xE0 && b0 <= 0xEF) {
        if (i + 2 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[i + 1]);
            const auto b2 = static_cast<unsigned char>(s[i + 2]);
            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 &&
                !(b0 == 0xE0 && b1 < 0xA0) && !(b0 == 0xED && b1 >= 0xA0)) {
                return 3;
            }
        }
        return 0;
    }
    if (b0 >= 0xF0 && b0 <= 0xF4) {
        if (i + 3 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[i + 1]);
            const auto b2 = static_cast<unsigned char>(s[i + 2]);
            const auto b3 = static_cast<unsigned char>(s[i + 3]);
            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80 &&
                !(b0 == 0xF0 && b1 < 0x90) && !(b0 == 0xF4 && b1 >= 0x90)) {
                return 4;
            }
        }
        return 0;
    }
    return 0;
}

bool isValidUtf8(std::string_view s) noexcept {
    size_t i = 0;
    while (i < s.size()) {
        const size_t len = utf8SeqLen(s, i);
        if (len == 0) {
            return false;
        }
        i += len;
    }
    return true;
}

std::string sanitizeUtf8(std::string_view s) {
    if (isValidUtf8(s)) {
        return std::string(s);
    }
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        const size_t len = utf8SeqLen(s, i);
        if (len == 0) {
            out.append("\xEF\xBF\xBD");
            ++i;
        } else {
            out.append(s.substr(i, len));
            i += len;
        }
    }
    return out;
}

std::string buildEscapeLike(std::string_view query) {
    std::string like = "%";
    like.reserve(query.size() + 2);
    for (char c : query) {
        if (c == '%' || c == '_' || c == '\\') {
            like.push_back('\\');
        }
        like.push_back(c);
    }
    like.push_back('%');
    return like;
}

struct EntryFilter {
    std::string_view query;
    std::string_view mimeType;
    std::string_view type;
    std::optional<bool> isImage;
    std::optional<bool> pinned;
};

void appendEntryFilterWhere(std::string& where, const EntryFilter& f) {
    if (!f.query.empty()) {
        where += " AND preview LIKE ? ESCAPE '\\'";
    }
    if (!f.mimeType.empty()) {
        where += " AND mime_type = ?";
    }
    if (f.isImage.has_value()) {
        where += *f.isImage ? " AND is_image = 1" : " AND is_image = 0";
    }
    if (f.type == "image") {
        where += " AND is_image = 1";
    } else if (f.type == "long_text") {
        where += " AND is_image = 0 AND size > " + std::to_string(kLongTextThresholdBytes);
    } else if (f.type == "text") {
        where += " AND is_image = 0 AND size <= " + std::to_string(kLongTextThresholdBytes);
    }
    if (f.pinned.has_value()) {
        where += *f.pinned ? " AND pinned = 1" : " AND pinned = 0";
    }
}

int bindEntryFilters(sqlite3_stmt* stmt, const EntryFilter& f) {
    int col = 1;
    if (!f.query.empty()) {
        const std::string like = buildEscapeLike(f.query);
        sqlite3_bind_text(stmt, col++, like.c_str(), static_cast<int>(like.size()), SQLITE_TRANSIENT);
    }
    if (!f.mimeType.empty()) {
        sqlite3_bind_text(stmt, col++, f.mimeType.data(), static_cast<int>(f.mimeType.size()), SQLITE_TRANSIENT);
    }
    return col;
}

}  // namespace

ClipboardManager::ClipboardManager(
    wayland::WlSharedContext* wlCtx, std::string configPath, std::string dbPath, QObject* parent)
    : QObject(parent),
      wlCtx_(wlCtx),
      configPath_(configPath.empty() ? defaultConfigPath() : std::move(configPath)),
      dbPath_(dbPath.empty() ? defaultDbPath() : std::move(dbPath)) {
    loadConfig();
    if (openDatabase()) {
        std::unique_lock lock(mu_);
        repairInvalidPreviewsLocked();
        if (config_.clearAtStartup) {
            sqlite3_exec(db_, "DELETE FROM entries WHERE pinned = 0;", nullptr, nullptr, nullptr);
        }
        pruneLocked();
    }
    refreshState();
    setupWayland();
}

ClipboardManager::~ClipboardManager() {
    activePipeReaders_.clear();
    if (wlCtx_ != nullptr && wlCtx_->isConnected()) {
        if (activeSource_ != nullptr) {
            ext_data_control_source_v1_destroy(activeSource_);
        }
        if (dataDevice_ != nullptr) {
            ext_data_control_device_v1_destroy(dataDevice_);
        }
        if (dataControlMgr_ != nullptr) {
            ext_data_control_manager_v1_destroy(dataControlMgr_);
        }
        if (seat_ != nullptr) {
            wl_seat_destroy(seat_);
        }
    }
    activeSource_ = nullptr;
    dataDevice_ = nullptr;
    dataControlMgr_ = nullptr;
    seat_ = nullptr;
    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

uint64_t ClipboardManager::fnv1a64(std::string_view data) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : data) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

bool ClipboardManager::isImageMime(std::string_view mimeType) noexcept {
    return mimeType.starts_with("image/");
}

std::string ClipboardManager::makePreview(std::string_view data, std::string_view mimeType) {
    if (isImageMime(mimeType)) {
        return "[image " + std::to_string(data.size()) + " bytes]";
    }
    constexpr size_t kMaxPreview = 160;
    std::string out;
    out.reserve(std::min(data.size(), kMaxPreview));
    size_t i = 0;
    while (i < data.size()) {
        const char c = data[i];
        if (c == '\n' || c == '\r' || c == '\t') {
            if (!out.empty() && out.back() != ' ') {
                if (out.size() + 1 > kMaxPreview) {
                    break;
                }
                out.push_back(' ');
            }
            ++i;
            continue;
        }
        const size_t seqLen = utf8SeqLen(data, i);
        if (seqLen == 0) {
            constexpr std::string_view kReplacement = "\xEF\xBF\xBD";
            if (out.size() + kReplacement.size() > kMaxPreview) {
                break;
            }
            out.append(kReplacement);
            ++i;
            continue;
        }
        if (out.size() + seqLen > kMaxPreview) {
            break;
        }
        out.append(data.substr(i, seqLen));
        i += seqLen;
    }
    return out;
}

void ClipboardManager::loadConfig() {
    std::ifstream in(configPath_);
    if (!in.is_open()) {
        return;
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto doc = ipc::JsonDoc::parse(content);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return;
    }
    Config cfg;
    if (auto v = ipc::json::getInt(doc.root(), "maxHistory")) {
        cfg.maxHistory = static_cast<int>(*v);
    }
    if (auto v = ipc::json::getInt(doc.root(), "maxEntrySize")) {
        cfg.maxEntrySize = *v;
    }
    if (auto v = ipc::json::getInt(doc.root(), "autoClearDays")) {
        cfg.autoClearDays = static_cast<int>(*v);
    }
    if (auto v = ipc::json::getBool(doc.root(), "clearAtStartup")) {
        cfg.clearAtStartup = *v;
    }
    if (auto v = ipc::json::getBool(doc.root(), "disabled")) {
        cfg.disabled = *v;
    }
    if (auto v = ipc::json::getInt(doc.root(), "maxPinned")) {
        cfg.maxPinned = static_cast<int>(*v);
    }
    config_ = cfg;
}

bool ClipboardManager::saveConfig(const Config& cfg, std::string* errOut) const {
    std::error_code ec;
    fs::create_directories(fs::path(configPath_).parent_path(), ec);
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    serializeConfig(doc, root, cfg);
    size_t len = 0;
    char* raw = yyjson_mut_write(doc.raw(), YYJSON_WRITE_PRETTY, &len);
    if (raw == nullptr) {
        if (errOut != nullptr) {
            *errOut = "failed to serialize config";
        }
        return false;
    }

    QSaveFile save(QString::fromStdString(configPath_));
    if (!save.open(QIODevice::WriteOnly | QIODevice::Text)) {
        std::free(raw);
        if (errOut != nullptr) {
            *errOut = "failed to open config file";
        }
        return false;
    }
    save.write(raw, static_cast<qint64>(len));
    std::free(raw);
    if (!save.commit()) {
        if (errOut != nullptr) {
            *errOut = "failed to commit config file";
        }
        return false;
    }
    return true;
}

bool ClipboardManager::openDatabase() {
    std::error_code ec;
    fs::create_directories(fs::path(dbPath_).parent_path(), ec);
    if (sqlite3_open_v2(dbPath_.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
        db_ = nullptr;
        return false;
    }
    const char* kSchema =
        "PRAGMA journal_mode=WAL;"
        "PRAGMA synchronous=NORMAL;"
        "CREATE TABLE IF NOT EXISTS entries ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  data BLOB NOT NULL,"
        "  mime_type TEXT NOT NULL,"
        "  preview TEXT NOT NULL,"
        "  size INTEGER NOT NULL,"
        "  timestamp_ms INTEGER NOT NULL,"
        "  is_image INTEGER NOT NULL,"
        "  hash INTEGER NOT NULL,"
        "  pinned INTEGER NOT NULL DEFAULT 0,"
        "  alt_data BLOB,"
        "  alt_mime_type TEXT"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_entries_hash ON entries(hash);"
        "CREATE INDEX IF NOT EXISTS idx_entries_ts ON entries(pinned DESC, timestamp_ms DESC, id DESC);";
    return sqlite3_exec(db_, kSchema, nullptr, nullptr, nullptr) == SQLITE_OK;
}

void ClipboardManager::repairInvalidPreviewsLocked() {
    if (db_ == nullptr) {
        return;
    }
    std::vector<uint64_t> badIds;
    {
        sqlite3_stmt* scan = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT id, preview FROM entries;", -1, &scan, nullptr) != SQLITE_OK) {
            return;
        }
        while (sqlite3_step(scan) == SQLITE_ROW) {
            const auto id = static_cast<uint64_t>(sqlite3_column_int64(scan, 0));
            const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(scan, 1));
            const int len = sqlite3_column_bytes(scan, 1);
            if (txt != nullptr && len > 0 && !isValidUtf8(std::string_view(txt, static_cast<size_t>(len)))) {
                badIds.push_back(id);
            }
        }
        sqlite3_finalize(scan);
    }
    if (badIds.empty()) {
        return;
    }

    sqlite3_exec(db_, "BEGIN IMMEDIATE;", nullptr, nullptr, nullptr);
    sqlite3_stmt* fetch = nullptr;
    sqlite3_stmt* upd = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT data, mime_type FROM entries WHERE id = ?;", -1, &fetch, nullptr) ==
            SQLITE_OK &&
        sqlite3_prepare_v2(db_, "UPDATE entries SET preview = ? WHERE id = ?;", -1, &upd, nullptr) == SQLITE_OK) {
        for (uint64_t id : badIds) {
            sqlite3_reset(fetch);
            sqlite3_bind_int64(fetch, 1, static_cast<sqlite3_int64>(id));
            if (sqlite3_step(fetch) != SQLITE_ROW) {
                continue;
            }
            const void* blob = sqlite3_column_blob(fetch, 0);
            const int bytes = sqlite3_column_bytes(fetch, 0);
            const auto* m = reinterpret_cast<const char*>(sqlite3_column_text(fetch, 1));
            const int mlen = sqlite3_column_bytes(fetch, 1);
            const std::string_view dataView =
                (blob != nullptr && bytes > 0) ? std::string_view(static_cast<const char*>(blob), bytes)
                                               : std::string_view{};
            const std::string_view mimeView =
                (m != nullptr && mlen > 0) ? std::string_view(m, static_cast<size_t>(mlen)) : std::string_view{};
            const std::string fixed = makePreview(dataView, mimeView);

            sqlite3_reset(upd);
            sqlite3_bind_text(upd, 1, fixed.c_str(), static_cast<int>(fixed.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int64(upd, 2, static_cast<sqlite3_int64>(id));
            sqlite3_step(upd);
        }
    }
    if (fetch != nullptr) {
        sqlite3_finalize(fetch);
    }
    if (upd != nullptr) {
        sqlite3_finalize(upd);
    }
    sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr);
}

void ClipboardManager::pruneLocked() {
    if (db_ == nullptr) {
        return;
    }
    if (config_.autoClearDays > 0) {
        const int64_t cutoff = nowMs() - static_cast<int64_t>(config_.autoClearDays) * 86400LL * 1000LL;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM entries WHERE pinned = 0 AND timestamp_ms < ?;", -1, &stmt, nullptr) ==
            SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, cutoff);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }
    if (config_.maxHistory > 0) {
        sqlite3_stmt* stmt = nullptr;
        const char* sql =
            "DELETE FROM entries WHERE pinned = 0 AND id NOT IN ("
            "  SELECT id FROM entries WHERE pinned = 0 ORDER BY timestamp_ms DESC, id DESC LIMIT ?"
            ");";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, config_.maxHistory);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }
}

void ClipboardManager::refreshState() {
    State next;
    {
        std::unique_lock lock(mu_);
        next.enabled = !config_.disabled;
        next.revision = ++revision_;

        if (db_ != nullptr) {
            sqlite3_stmt* cnt = nullptr;
            if (sqlite3_prepare_v2(
                    db_,
                    "SELECT COUNT(*), COALESCE(SUM(CASE WHEN pinned = 1 THEN 1 ELSE 0 END), 0) FROM entries;",
                    -1,
                    &cnt,
                    nullptr) == SQLITE_OK) {
                if (sqlite3_step(cnt) == SQLITE_ROW) {
                    next.historyCount = sqlite3_column_int(cnt, 0);
                    next.pinnedCount = sqlite3_column_int(cnt, 1);
                }
                sqlite3_finalize(cnt);
            }

            sqlite3_stmt* cur = nullptr;
            if (sqlite3_prepare_v2(
                    db_,
                    "SELECT id, data, mime_type, preview, size, timestamp_ms, is_image, hash, pinned, alt_data, "
                    "alt_mime_type FROM entries ORDER BY timestamp_ms DESC, id DESC LIMIT 1;",
                    -1,
                    &cur,
                    nullptr) == SQLITE_OK) {
                if (sqlite3_step(cur) == SQLITE_ROW) {
                    next.current = entryFromStatement(cur, false);
                }
                sqlite3_finalize(cur);
            }
        }
        state_ = next;
    }

    if (ipcServer_ != nullptr) {
        ipcServer_->publishEvent("clipboard", [&next](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, next);
            return obj;
        });
    }
}

Config ClipboardManager::getConfig() const {
    std::shared_lock lock(mu_);
    return config_;
}

bool ClipboardManager::setConfig(const Config& cfg, std::string* errOut) {
    if (!saveConfig(cfg, errOut)) {
        return false;
    }
    {
        std::unique_lock lock(mu_);
        config_ = cfg;
        pruneLocked();
    }
    refreshState();
    return true;
}

State ClipboardManager::getState() const {
    std::shared_lock lock(mu_);
    return state_;
}

std::optional<Entry> ClipboardManager::storeEntry(
    std::string data,
    std::string mimeType,
    bool pinned,
    std::string altData,
    std::string altMimeType,
    std::string* errOut) {
    if (data.empty()) {
        if (errOut != nullptr) {
            *errOut = "empty clipboard data";
        }
        return std::nullopt;
    }
    if (mimeType.empty()) {
        mimeType = "text/plain;charset=utf-8";
    }

    std::unique_lock lock(mu_);
    if (config_.disabled || db_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "clipboard disabled or database unavailable";
        }
        return std::nullopt;
    }
    if (config_.maxEntrySize > 0 && static_cast<int64_t>(data.size()) > config_.maxEntrySize) {
        if (errOut != nullptr) {
            *errOut = "entry exceeds maxEntrySize";
        }
        return std::nullopt;
    }

    const uint64_t hash = fnv1a64(data);
    const int64_t ts = nowMs();
    const std::string preview = makePreview(data, mimeType);
    const bool img = isImageMime(mimeType);

    // Deduplicate identical payload by bumping timestamp to top while preserving pinned status.
    uint64_t existingId = 0;
    {
        sqlite3_stmt* findStmt = nullptr;
        if (sqlite3_prepare_v2(
                db_,
                "SELECT id FROM entries WHERE hash = ? AND size = ? AND mime_type = ? LIMIT 1;",
                -1,
                &findStmt,
                nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(findStmt, 1, static_cast<sqlite3_int64>(hash));
            sqlite3_bind_int(findStmt, 2, static_cast<int>(data.size()));
            sqlite3_bind_text(findStmt, 3, mimeType.c_str(), static_cast<int>(mimeType.size()), SQLITE_TRANSIENT);
            if (sqlite3_step(findStmt) == SQLITE_ROW) {
                existingId = static_cast<uint64_t>(sqlite3_column_int64(findStmt, 0));
            }
            sqlite3_finalize(findStmt);
        }
    }

    if (existingId != 0) {
        sqlite3_stmt* upd = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE entries SET timestamp_ms = ? WHERE id = ?;", -1, &upd, nullptr) ==
            SQLITE_OK) {
            sqlite3_bind_int64(upd, 1, ts);
            sqlite3_bind_int64(upd, 2, static_cast<sqlite3_int64>(existingId));
            sqlite3_step(upd);
            sqlite3_finalize(upd);
        }
    } else {
        sqlite3_stmt* ins = nullptr;
        const char* sql =
            "INSERT INTO entries(data, mime_type, preview, size, timestamp_ms, is_image, hash, pinned, alt_data, "
            "alt_mime_type) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, sql, -1, &ins, nullptr) != SQLITE_OK) {
            if (errOut != nullptr) {
                *errOut = sqlite3_errmsg(db_);
            }
            return std::nullopt;
        }
        sqlite3_bind_blob(ins, 1, data.data(), static_cast<int>(data.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 2, mimeType.c_str(), static_cast<int>(mimeType.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 3, preview.c_str(), static_cast<int>(preview.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int(ins, 4, static_cast<int>(data.size()));
        sqlite3_bind_int64(ins, 5, ts);
        sqlite3_bind_int(ins, 6, img ? 1 : 0);
        sqlite3_bind_int64(ins, 7, static_cast<sqlite3_int64>(hash));
        sqlite3_bind_int(ins, 8, pinned ? 1 : 0);
        if (!altData.empty()) {
            sqlite3_bind_blob(ins, 9, altData.data(), static_cast<int>(altData.size()), SQLITE_TRANSIENT);
        } else {
            sqlite3_bind_null(ins, 9);
        }
        if (!altMimeType.empty()) {
            sqlite3_bind_text(ins, 10, altMimeType.c_str(), static_cast<int>(altMimeType.size()), SQLITE_TRANSIENT);
        } else {
            sqlite3_bind_null(ins, 10);
        }
        if (sqlite3_step(ins) != SQLITE_DONE) {
            if (errOut != nullptr) {
                *errOut = sqlite3_errmsg(db_);
            }
            sqlite3_finalize(ins);
            return std::nullopt;
        }
        existingId = static_cast<uint64_t>(sqlite3_last_insert_rowid(db_));
        sqlite3_finalize(ins);
        pruneLocked();
    }

    lock.unlock();
    refreshState();
    return getEntry(existingId);
}

std::optional<Entry> ClipboardManager::getEntry(uint64_t id) const {
    std::shared_lock lock(mu_);
    if (db_ == nullptr) {
        return std::nullopt;
    }
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT id, data, mime_type, preview, size, timestamp_ms, is_image, hash, pinned, alt_data, alt_mime_type "
        "FROM entries WHERE id = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(id));
    std::optional<Entry> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out = entryFromStatement(stmt, true);
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<Entry> ClipboardManager::getHistory(int limit, int offset, bool includeData) const {
    std::shared_lock lock(mu_);
    std::vector<Entry> out;
    if (db_ == nullptr) {
        return out;
    }
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT id, data, mime_type, preview, size, timestamp_ms, is_image, hash, pinned, alt_data, alt_mime_type "
        "FROM entries ORDER BY pinned DESC, timestamp_ms DESC, id DESC LIMIT ? OFFSET ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    sqlite3_bind_int(stmt, 1, std::max(limit, 1));
    sqlite3_bind_int(stmt, 2, std::max(offset, 0));
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(entryFromStatement(stmt, includeData));
    }
    sqlite3_finalize(stmt);
    return out;
}

SearchResult ClipboardManager::search(const SearchParams& params) const {
    std::shared_lock lock(mu_);
    SearchResult res;
    if (db_ == nullptr) {
        return res;
    }

    const EntryFilter filter{
        .query = params.query,
        .mimeType = params.mimeType,
        .type = params.type,
        .isImage = params.isImage,
        .pinned = params.pinned,
    };
    std::string where = "WHERE 1=1";
    appendEntryFilterWhere(where, filter);

    {
        const std::string countSql = "SELECT COUNT(*) FROM entries " + where + ";";
        sqlite3_stmt* cnt = nullptr;
        if (sqlite3_prepare_v2(db_, countSql.c_str(), -1, &cnt, nullptr) == SQLITE_OK) {
            bindEntryFilters(cnt, filter);
            if (sqlite3_step(cnt) == SQLITE_ROW) {
                res.total = sqlite3_column_int(cnt, 0);
            }
            sqlite3_finalize(cnt);
        }
    }

    const int limit = (params.limit > 0) ? params.limit : 50;
    const int offset = std::max(params.offset, 0);
    const std::string sql =
        "SELECT id, data, mime_type, preview, size, timestamp_ms, is_image, hash, pinned, alt_data, alt_mime_type "
        "FROM entries " +
        where + " ORDER BY pinned DESC, timestamp_ms DESC, id DESC LIMIT ? OFFSET ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        int nextCol = bindEntryFilters(stmt, filter);
        sqlite3_bind_int(stmt, nextCol++, limit);
        sqlite3_bind_int(stmt, nextCol, offset);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            res.entries.push_back(entryFromStatement(stmt, false));
        }
        sqlite3_finalize(stmt);
    }
    res.hasMore = (offset + static_cast<int>(res.entries.size())) < res.total;
    return res;
}

std::vector<Entry> ClipboardManager::getPinnedEntries() const {
    SearchParams p;
    p.pinned = true;
    p.limit = 1000;
    return search(p).entries;
}

int ClipboardManager::getPinnedCount() const {
    return getState().pinnedCount;
}

bool ClipboardManager::deleteEntry(uint64_t id) {
    bool deleted = false;
    {
        std::unique_lock lock(mu_);
        if (db_ == nullptr) {
            return false;
        }
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM entries WHERE id = ?;", -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(id));
            if (sqlite3_step(stmt) == SQLITE_DONE) {
                deleted = sqlite3_changes(db_) > 0;
            }
            sqlite3_finalize(stmt);
        }
    }
    if (deleted) {
        removeDragFilesForEntry(dragTempDir(), id);
        refreshState();
    }
    return deleted;
}

int ClipboardManager::deleteEntries(const std::vector<uint64_t>& ids) {
    int count = 0;
    {
        std::unique_lock lock(mu_);
        if (db_ == nullptr) {
            return 0;
        }
        sqlite3_exec(db_, "BEGIN IMMEDIATE;", nullptr, nullptr, nullptr);
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM entries WHERE id = ?;", -1, &stmt, nullptr) == SQLITE_OK) {
            for (uint64_t id : ids) {
                sqlite3_reset(stmt);
                sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(id));
                if (sqlite3_step(stmt) == SQLITE_DONE) {
                    count += sqlite3_changes(db_);
                }
            }
            sqlite3_finalize(stmt);
        }
        sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr);
    }
    if (count > 0) {
        refreshState();
    }
    return count;
}

int ClipboardManager::deleteMatching(const std::string& query, const std::string& type) {
    if (query.empty() && type.empty()) {
        return 0;
    }
    int count = 0;
    {
        std::unique_lock lock(mu_);
        if (db_ == nullptr) {
            return 0;
        }
        const EntryFilter filter{
            .query = query,
            .mimeType = {},
            .type = type,
            .isImage = std::nullopt,
            .pinned = false,
        };
        std::string where = "WHERE 1=1";
        appendEntryFilterWhere(where, filter);
        const std::string sql = "DELETE FROM entries " + where + ";";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            bindEntryFilters(stmt, filter);
            if (sqlite3_step(stmt) == SQLITE_DONE) {
                count = sqlite3_changes(db_);
            }
            sqlite3_finalize(stmt);
        }
    }
    if (count > 0) {
        clearDragTempDir(dragTempDir());
        refreshState();
    }
    return count;
}

void ClipboardManager::clearHistory(bool keepPinned) {
    {
        std::unique_lock lock(mu_);
        if (db_ == nullptr) {
            return;
        }
        const char* sql = keepPinned ? "DELETE FROM entries WHERE pinned = 0;" : "DELETE FROM entries;";
        sqlite3_exec(db_, sql, nullptr, nullptr, nullptr);
    }
    clearDragTempDir(dragTempDir());
    refreshState();
}

bool ClipboardManager::pinEntry(uint64_t id, std::string* errOut) {
    bool changed = false;
    {
        std::unique_lock lock(mu_);
        if (db_ == nullptr) {
            return false;
        }
        if (config_.maxPinned > 0 && state_.pinnedCount >= config_.maxPinned) {
            if (errOut != nullptr) {
                *errOut = "max pinned entries reached";
            }
            return false;
        }
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE entries SET pinned = 1 WHERE id = ?;", -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(id));
            if (sqlite3_step(stmt) == SQLITE_DONE) {
                changed = sqlite3_changes(db_) > 0;
            }
            sqlite3_finalize(stmt);
        }
    }
    if (changed) {
        removeDragFilesForEntry(dragTempDir(), id);
        refreshState();
    }
    return changed;
}

bool ClipboardManager::unpinEntry(uint64_t id) {
    bool changed = false;
    {
        std::unique_lock lock(mu_);
        if (db_ == nullptr) {
            return false;
        }
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE entries SET pinned = 0 WHERE id = ?;", -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(id));
            if (sqlite3_step(stmt) == SQLITE_DONE) {
                changed = sqlite3_changes(db_) > 0;
            }
            sqlite3_finalize(stmt);
        }
    }
    if (changed) {
        removeDragFilesForEntry(dragTempDir(), id);
        refreshState();
    }
    return changed;
}

bool ClipboardManager::editEntry(uint64_t id, std::string newData, std::string* errOut) {
    if (newData.empty()) {
        if (errOut != nullptr) {
            *errOut = "data cannot be empty";
        }
        return false;
    }
    bool updated = false;
    {
        std::unique_lock lock(mu_);
        if (db_ == nullptr) {
            return false;
        }
        const std::string preview = makePreview(newData, "text/plain");
        const uint64_t hash = fnv1a64(newData);
        sqlite3_stmt* stmt = nullptr;
        const char* sql = "UPDATE entries SET data = ?, preview = ?, size = ?, hash = ? WHERE id = ?;";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_blob(stmt, 1, newData.data(), static_cast<int>(newData.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, preview.c_str(), static_cast<int>(preview.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 3, static_cast<int>(newData.size()));
            sqlite3_bind_int64(stmt, 4, static_cast<sqlite3_int64>(hash));
            sqlite3_bind_int64(stmt, 5, static_cast<sqlite3_int64>(id));
            if (sqlite3_step(stmt) == SQLITE_DONE) {
                updated = sqlite3_changes(db_) > 0;
            }
            sqlite3_finalize(stmt);
        }
    }
    if (updated) {
        refreshState();
    } else if (errOut != nullptr) {
        *errOut = "entry not found";
    }
    return updated;
}

bool ClipboardManager::copyTextOrBytes(std::string data, std::string mimeType, std::string* errOut) {
    if (mimeType.empty()) {
        mimeType = "text/plain;charset=utf-8";
    }
    const Config cfg = getConfig();
    if (!cfg.disabled && db_ != nullptr) {
        std::string storeErr;
        (void)storeEntry(data, mimeType, false, {}, {}, &storeErr);
    }
    (void)errOut;
    setWaylandSelection(std::move(data), std::move(mimeType));
    return true;
}

bool ClipboardManager::copyFile(const std::string& filePath, std::string* errOut) {
    return copyFiles({filePath}, false, errOut);
}

bool ClipboardManager::copyFiles(const std::vector<std::string>& filePaths, bool cut, std::string* errOut) {
    if (filePaths.empty()) {
        if (errOut) *errOut = "filePaths must be a non-empty list of strings";
        return false;
    }
    std::vector<std::string> paths;
    std::string uris;
    std::string plain;
    for (const auto& path : filePaths) {
        std::error_code ec;
        if (path.empty() || !fs::exists(path, ec) || ec) {
            if (errOut) *errOut = "file not found: " + path;
            return false;
        }
        auto absolute = fs::absolute(path, ec);
        if (ec) {
            if (errOut) *errOut = "failed to resolve file: " + path;
            return false;
        }
        paths.push_back(absolute.string());
        const auto uri = QUrl::fromLocalFile(QString::fromStdString(paths.back()))
                             .toString(QUrl::FullyEncoded).toStdString();
        uris += uri + "\r\n";
        if (!plain.empty()) plain += '\n';
        plain += paths.back();
    }
    const Config cfg = getConfig();
    std::string fileData;
    if (paths.size() == 1) {
        std::error_code ec;
        const auto size = fs::file_size(paths[0], ec);
        if (!ec && (cfg.maxEntrySize <= 0 || size <= static_cast<uintmax_t>(cfg.maxEntrySize))) {
            std::ifstream in(paths[0], std::ios::binary);
            if (!in) {
                if (errOut) *errOut = "failed to read file: " + paths[0];
                return false;
            }
            fileData.assign(std::istreambuf_iterator<char>(in), {});
        }
    }
    const auto imgMime = detectImageMime(fileData);
    std::string gnomeUris;
    for (const auto& path : paths) {
        if (!gnomeUris.empty()) gnomeUris += '\n';
        gnomeUris += QUrl::fromLocalFile(QString::fromStdString(path)).toString(QUrl::FullyEncoded).toStdString();
    }
    std::vector<SelectionOffer> offers;
    if (!imgMime.empty()) offers.push_back({imgMime, fileData});
    offers.push_back({"x-special/gnome-copied-files", std::string(cut ? "cut\n" : "copy\n") + gnomeUris});
    offers.push_back({"text/uri-list", uris});
    if (cut) offers.push_back({"application/x-kde-cutselection", "1"});
    for (const auto* mime : {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT"})
        offers.push_back({mime, plain});
    if (!cfg.disabled && db_) {
        if (!imgMime.empty())
            (void)storeEntry(fileData, imgMime, false, plain, "text/plain;charset=utf-8");
        else
            (void)storeEntry(uris, "text/uri-list", false, plain, "text/plain;charset=utf-8");
    }
    setWaylandSelection(std::move(offers));
    return true;
}

bool ClipboardManager::copyFileContents(
    const std::string& filePath, const std::string& mimeType, std::string* errOut) {
    if (filePath.empty()) {
        if (errOut != nullptr) *errOut = "filePath is required";
        return false;
    }
    if (mimeType.empty()) {
        if (errOut != nullptr) *errOut = "mimeType is required";
        return false;
    }
    std::error_code ec;
    const fs::path p(filePath);
    const fs::file_status st = fs::status(p, ec);
    if (ec || !fs::exists(st)) {
        if (errOut != nullptr) *errOut = "file not found: " + filePath;
        return false;
    }
    if (!fs::is_regular_file(st)) {
        if (errOut != nullptr) *errOut = "not a regular file";
        return false;
    }
    const Config cfg = getConfig();
    const auto sz = fs::file_size(p, ec);
    if (!ec && cfg.maxEntrySize > 0 && sz > static_cast<uintmax_t>(cfg.maxEntrySize)) {
        if (errOut != nullptr) *errOut = "data too large";
        return false;
    }
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        if (errOut != nullptr) *errOut = "failed to read file";
        return false;
    }
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return copyTextOrBytes(std::move(data), mimeType, errOut);
}

bool ClipboardManager::copyEntryById(uint64_t id, bool textOnly, std::string* errOut) {
    auto e = getEntry(id);
    if (!e.has_value()) {
        if (errOut != nullptr) {
            *errOut = "entry not found";
        }
        return false;
    }
    if (textOnly && (!e->altMimeType.empty() || e->mimeType == "text/uri-list")) {
        auto [data, mime] = textOnlyPayload(*e);
        setWaylandSelection(std::move(data), std::move(mime));
        return true;
    }
    if (e->mimeType == "text/uri-list" && e->altMimeType.empty()) {
        std::vector<std::string> uris, paths;
        parseUriListFiles(e->data, uris, paths);
        if (!paths.empty()) return copyFiles(paths, false, errOut);
    }
    setWaylandSelection(e->data, e->mimeType);
    return true;
}

std::string ClipboardManager::exportPortalFiles(const std::vector<std::string>& paths) {
    if (paths.empty()) {
        return {};
    }
    auto session = QDBusConnection::sessionBus();
    if (!session.isConnected()) {
        return {};
    }

    constexpr const char* kPortalBus = "org.freedesktop.portal.Documents";
    constexpr const char* kPortalPath = "/org/freedesktop/portal/documents";
    constexpr const char* kTransferIface = "org.freedesktop.portal.FileTransfer";

    std::string prevKey;
    {
        std::lock_guard lock(portalMu_);
        prevKey.swap(portalKey_);
    }
    auto stopTransfer = [&](const std::string& k) {
        if (k.empty()) return;
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QString::fromLatin1(kPortalBus),
            QString::fromLatin1(kPortalPath),
            QString::fromLatin1(kTransferIface),
            QStringLiteral("StopTransfer"));
        msg << QString::fromStdString(k);
        session.call(msg, QDBus::NoBlock);
    };
    stopTransfer(prevKey);

    QVariantMap startOpts;
    startOpts.insert(QStringLiteral("writable"), false);
    startOpts.insert(QStringLiteral("autostop"), true);
    QDBusMessage startMsg = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalBus),
        QString::fromLatin1(kPortalPath),
        QString::fromLatin1(kTransferIface),
        QStringLiteral("StartTransfer"));
    startMsg << startOpts;
    QDBusReply<QString> startReply = session.call(startMsg, QDBus::Block, 2000);
    if (!startReply.isValid() || startReply.value().isEmpty()) {
        return {};
    }
    const std::string key = startReply.value().toStdString();

    static constexpr size_t kBatchSize = 16;
    for (size_t i = 0; i < paths.size(); i += kBatchSize) {
        const size_t end = std::min(i + kBatchSize, paths.size());
        QList<QDBusUnixFileDescriptor> fds;
        for (size_t j = i; j < end; ++j) {
            const int fd = ::open(paths[j].c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) {
                stopTransfer(key);
                return {};
            }
            QDBusUnixFileDescriptor dbusFd(fd);
            ::close(fd);
            if (!dbusFd.isValid()) {
                stopTransfer(key);
                return {};
            }
            fds.append(dbusFd);
        }
        QDBusMessage addMsg = QDBusMessage::createMethodCall(
            QString::fromLatin1(kPortalBus),
            QString::fromLatin1(kPortalPath),
            QString::fromLatin1(kTransferIface),
            QStringLiteral("AddFiles"));
        addMsg << QString::fromStdString(key) << QVariant::fromValue(fds) << QVariantMap{};
        QDBusReply<void> addReply = session.call(addMsg, QDBus::Block, 2000);
        if (!addReply.isValid()) {
            stopTransfer(key);
            return {};
        }
    }

    std::string stale;
    {
        std::lock_guard lock(portalMu_);
        stale.swap(portalKey_);
        portalKey_ = key;
    }
    stopTransfer(stale);
    return key;
}

std::optional<ExportEntryResult> ClipboardManager::exportEntryFile(uint64_t id, std::string* errOut) {
    auto e = getEntry(id);
    if (!e.has_value()) {
        if (errOut != nullptr) {
            *errOut = "entry not found";
        }
        return std::nullopt;
    }

    const size_t semi = e->mimeType.find(';');
    std::string baseMime = e->mimeType.substr(0, semi);
    for (char& c : baseMime) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (baseMime == "text/uri-list") {
        std::vector<std::string> uris;
        std::vector<std::string> paths;
        parseUriListFiles(e->data, uris, paths);
        if (!paths.empty()) {
            std::string joined;
            for (const auto& u : uris) {
                joined += u;
                joined += "\r\n";
            }
            return ExportEntryResult{
                .filePath = paths[0],
                .fileUrl = uris[0],
                .uriList = std::move(joined),
                .mimeType = e->mimeType,
                .isTemp = false,
                .portalKey = exportPortalFiles(paths),
            };
        }
    }

    const std::string dir = dragTempDir();
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        if (errOut != nullptr) {
            *errOut = "create drag temp dir: " + ec.message();
        }
        return std::nullopt;
    }
    cleanupExpiredDragFiles(dir);

    const std::string ext = extensionForMime(e->mimeType);
    QTemporaryFile tmp(QString::fromStdString(dir + "/dms-clip-" + std::to_string(e->id) + "-XXXXXX" + ext));
    tmp.setAutoRemove(false);
    if (!tmp.open()) {
        if (errOut != nullptr) {
            *errOut = "create drag temp file failed";
        }
        return std::nullopt;
    }
    const std::string tmpPath = tmp.fileName().toStdString();
    if (!e->data.empty() && tmp.write(e->data.data(), static_cast<qint64>(e->data.size())) != static_cast<qint64>(e->data.size())) {
        tmp.close();
        fs::remove(tmpPath, ec);
        if (errOut != nullptr) {
            *errOut = "write drag temp file failed";
        }
        return std::nullopt;
    }
    tmp.close();

    const std::string fileUrl =
        QUrl::fromLocalFile(QString::fromStdString(tmpPath)).toString(QUrl::FullyEncoded).toStdString();
    return ExportEntryResult{
        .filePath = tmpPath,
        .fileUrl = fileUrl,
        .uriList = fileUrl + "\r\n",
        .mimeType = e->mimeType,
        .isTemp = true,
        .portalKey = exportPortalFiles({tmpPath}),
    };
}

void ClipboardManager::setupWayland() {
    if (wlCtx_ == nullptr || !wlCtx_->isConnected()) {
        return;
    }
    wlCtx_->addGlobalListener([this](wl_registry* reg, uint32_t name, const char* iface, uint32_t version) {
        if (iface == nullptr) {
            return;
        }
        if (std::strcmp(iface, wl_seat_interface.name) == 0 && seat_ == nullptr) {
            seat_ = static_cast<wl_seat*>(wl_registry_bind(reg, name, &wl_seat_interface, std::min<uint32_t>(version, 5U)));
            tryBindDevice();
        } else if (std::strcmp(iface, ext_data_control_manager_v1_interface.name) == 0 && dataControlMgr_ == nullptr) {
            dataControlMgr_ = static_cast<ext_data_control_manager_v1*>(
                wl_registry_bind(reg, name, &ext_data_control_manager_v1_interface, 1));
            tryBindDevice();
        }
    });
    wlCtx_->roundtrip();
}

void ClipboardManager::tryBindDevice() {
    if (seat_ == nullptr || dataControlMgr_ == nullptr || dataDevice_ != nullptr) {
        return;
    }
    dataDevice_ = ext_data_control_manager_v1_get_data_device(dataControlMgr_, seat_);
    if (dataDevice_ == nullptr) {
        return;
    }

    static const ext_data_control_device_v1_listener kDevListener = {
        .data_offer = [](void* d, ext_data_control_device_v1*, ext_data_control_offer_v1* offer) {
            auto* self = static_cast<ClipboardManager*>(d);
            self->offerMimes_.emplace(offer, std::vector<std::string>{});
            static const ext_data_control_offer_v1_listener kOfferListener = {
                .offer = [](void* od, ext_data_control_offer_v1* o, const char* mime) {
                    auto* mgr = static_cast<ClipboardManager*>(od);
                    if (mime != nullptr) {
                        mgr->offerMimes_[o].emplace_back(mime);
                    }
                },
            };
            ext_data_control_offer_v1_add_listener(offer, &kOfferListener, self);
        },
        .selection = [](void* d, ext_data_control_device_v1*, ext_data_control_offer_v1* offer) {
            auto* self = static_cast<ClipboardManager*>(d);
            if (offer == nullptr) {
                return;
            }
            const auto mimes = self->offerMimes_[offer];
            self->offerMimes_.erase(offer);
            if (mimes.empty()) {
                ext_data_control_offer_v1_destroy(offer);
                return;
            }
            std::string chosen = mimes.front();
            auto hasMime = [&mimes](std::string_view target) {
                return std::find(mimes.begin(), mimes.end(), target) != mimes.end();
            };
            bool picked = false;
            for (const auto& m : mimes) {
                if (m == "image/png" || m == "image/jpeg" || m == "image/webp" || m == "image/gif" ||
                    m == "image/bmp") {
                    chosen = m;
                    picked = true;
                    break;
                }
            }
            if (!picked && hasMime("text/uri-list") && hasMime("x-special/gnome-copied-files")) {
                chosen = "text/uri-list";
                picked = true;
            }
            if (!picked) {
                for (const auto& m : mimes) {
                    if (m == "text/plain;charset=utf-8" || m == "text/plain") {
                        chosen = m;
                        break;
                    }
                }
            }
            self->receiveOffer(offer, std::move(chosen));
        },
        .finished = [](void* d, ext_data_control_device_v1* dev) {
            auto* self = static_cast<ClipboardManager*>(d);
            if (self->dataDevice_ == dev) {
                ext_data_control_device_v1_destroy(dev);
                self->dataDevice_ = nullptr;
            }
        },
        .primary_selection = [](void* d, ext_data_control_device_v1*, ext_data_control_offer_v1* offer) {
            auto* self = static_cast<ClipboardManager*>(d);
            if (offer != nullptr) {
                self->offerMimes_.erase(offer);
                ext_data_control_offer_v1_destroy(offer);
            }
        },
    };
    ext_data_control_device_v1_add_listener(dataDevice_, &kDevListener, this);
}

void ClipboardManager::receiveOffer(void* offerPtr, std::string mimeType) {
    auto* offer = static_cast<ext_data_control_offer_v1*>(offerPtr);
    int fds[2]{-1, -1};
    if (::pipe2(fds, O_CLOEXEC) != 0) {
        ext_data_control_offer_v1_destroy(offer);
        return;
    }

    // Other clipboard sources may use blocking writes; only our read end is nonblocking.
    if (::fcntl(fds[0], F_SETFL, O_NONBLOCK) < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        ext_data_control_offer_v1_destroy(offer);
        return;
    }

    ext_data_control_offer_v1_receive(offer, mimeType.c_str(), fds[1]);
    ::close(fds[1]);
    ext_data_control_offer_v1_destroy(offer);
    if (wlCtx_ != nullptr) {
        wlCtx_->flush();
    }

    auto buf = std::make_shared<std::string>();
    auto notifier = std::make_unique<QSocketNotifier>(fds[0], QSocketNotifier::Read, this);
    QSocketNotifier* rawNotifier = notifier.get();
    const int64_t maxSize = getConfig().maxEntrySize;
    connect(rawNotifier, &QObject::destroyed, [fd = fds[0]] { ::close(fd); });

    connect(rawNotifier, &QSocketNotifier::activated, this, [this, fd = fds[0], buf, mimeType, maxSize, rawNotifier]() {
        char chunk[8192];
        while (true) {
            const ssize_t n = ::read(fd, chunk, sizeof(chunk));
            if (n > 0) {
                if (maxSize > 0 && static_cast<int64_t>(buf->size() + static_cast<size_t>(n)) > maxSize) {
                    buf->clear();
                    break;
                }
                buf->append(chunk, static_cast<size_t>(n));
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                return;
            }
            if (n < 0) {
                qWarning() << "Clipboard read failed:" << std::strerror(errno);
                buf->clear();
            }
            break;
        }
        rawNotifier->setEnabled(false);
        if (!buf->empty()) {
            storeEntry(std::move(*buf), mimeType);
        }
        activePipeReaders_.erase(
            std::remove_if(activePipeReaders_.begin(), activePipeReaders_.end(),
                           [rawNotifier](const auto& p) { return p.get() == rawNotifier; }),
            activePipeReaders_.end());
    });
    activePipeReaders_.push_back(std::move(notifier));
}

void ClipboardManager::setWaylandSelection(std::string data, std::string mimeType) {
    if (mimeType.empty()) {
        mimeType = "text/plain;charset=utf-8";
    }
    std::vector<SelectionOffer> offers;
    offers.push_back(SelectionOffer{std::move(mimeType), std::move(data)});
    setWaylandSelection(std::move(offers));
}

void ClipboardManager::setWaylandSelection(std::vector<SelectionOffer> offers) {
    if (dataControlMgr_ == nullptr || dataDevice_ == nullptr || offers.empty()) {
        return;
    }
    if (activeSource_ != nullptr) {
        ext_data_control_source_v1_destroy(activeSource_);
        activeSource_ = nullptr;
    }

    activeSelectionOffers_ = std::move(offers);
    activeSource_ = ext_data_control_manager_v1_create_data_source(dataControlMgr_);
    if (activeSource_ == nullptr) {
        return;
    }

    static const ext_data_control_source_v1_listener kSrcListener = {
        .send = [](void* d, ext_data_control_source_v1*, const char* mimeType, int32_t fd) {
            auto* self = static_cast<ClipboardManager*>(d);
            if (!self->activeSelectionOffers_.empty()) {
                const std::string* payload = &self->activeSelectionOffers_.front().data;
                if (mimeType != nullptr) {
                    for (const auto& o : self->activeSelectionOffers_) {
                        if (o.mimeType == mimeType) {
                            payload = &o.data;
                            break;
                        }
                    }
                }
                sendClipboardData(fd, *payload, self);
                return;
            }
            ::close(fd);
        },
        .cancelled = [](void* d, ext_data_control_source_v1* src) {
            auto* self = static_cast<ClipboardManager*>(d);
            if (self->activeSource_ == src) {
                ext_data_control_source_v1_destroy(src);
                self->activeSource_ = nullptr;
            }
        },
    };
    ext_data_control_source_v1_add_listener(activeSource_, &kSrcListener, this);
    for (const auto& o : activeSelectionOffers_) {
        if (!o.mimeType.empty()) {
            ext_data_control_source_v1_offer(activeSource_, o.mimeType.c_str());
        }
    }
    ext_data_control_device_v1_set_selection(dataDevice_, activeSource_);
    if (wlCtx_ != nullptr) {
        wlCtx_->flush();
    }
}

void ClipboardManager::serializeConfig(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Config& cfg) {
    doc.addInt(obj, "maxHistory", cfg.maxHistory);
    doc.addInt(obj, "maxEntrySize", cfg.maxEntrySize);
    doc.addInt(obj, "autoClearDays", cfg.autoClearDays);
    doc.addBool(obj, "clearAtStartup", cfg.clearAtStartup);
    doc.addBool(obj, "disabled", cfg.disabled);
    doc.addInt(obj, "maxPinned", cfg.maxPinned);
}

void ClipboardManager::serializeEntry(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Entry& e, bool includeData) {
    doc.addUInt(obj, "id", e.id);
    if (includeData && !e.data.empty()) {
        const QByteArray b64 = QByteArray::fromRawData(e.data.data(), static_cast<qsizetype>(e.data.size())).toBase64();
        doc.addStr(obj, "data", std::string_view(b64.constData(), static_cast<size_t>(b64.size())));
    }
    doc.addStr(obj, "mimeType", sanitizeUtf8(e.mimeType));
    doc.addStr(obj, "preview", sanitizeUtf8(e.preview));
    doc.addInt(obj, "size", e.size);
    doc.addStr(obj, "timestamp", formatIso8601Utc(e.timestampMs));
    doc.addBool(obj, "isImage", e.isImage);
    if (e.hash != 0) {
        doc.addUInt(obj, "hash", e.hash);
    }
    doc.addBool(obj, "pinned", e.pinned);
}

void ClipboardManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    doc.addBool(obj, "enabled", st.enabled);
    doc.addUInt(obj, "revision", st.revision);
    doc.addInt(obj, "historyCount", st.historyCount);
    doc.addInt(obj, "pinnedCount", st.pinnedCount);
    if (st.current.has_value()) {
        yyjson_mut_val* cur = doc.newObj();
        serializeEntry(doc, cur, *st.current, false);
        doc.addVal(obj, "current", cur);
    }
}

void ClipboardManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("clipboard");
    server.registerSubscriptionService("clipboard", [this](ipc::JsonMutDoc& doc) {
        const State st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handle("clipboard.getConfig", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        const Config cfg = getConfig();
        conn.respondWith(req.id, [&cfg](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeConfig(doc, obj, cfg);
            return obj;
        });
    });

    server.router().handle("clipboard.setConfig", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        Config cfg = getConfig();
        if (auto v = ipc::json::getInt(req.params, "maxHistory")) {
            cfg.maxHistory = static_cast<int>(*v);
        }
        if (auto v = ipc::json::getInt(req.params, "maxEntrySize")) {
            cfg.maxEntrySize = *v;
        }
        if (auto v = ipc::json::getInt(req.params, "autoClearDays")) {
            cfg.autoClearDays = static_cast<int>(*v);
        }
        if (auto v = ipc::json::getBool(req.params, "clearAtStartup")) {
            cfg.clearAtStartup = *v;
        }
        if (auto v = ipc::json::getBool(req.params, "disabled")) {
            cfg.disabled = *v;
        }
        if (auto v = ipc::json::getInt(req.params, "maxPinned")) {
            cfg.maxPinned = static_cast<int>(*v);
        }
        std::string err;
        if (!setConfig(cfg, &err)) {
            conn.respondError(req.id, err);
            return;
        }
        conn.respondSuccess(req.id, "config updated");
    });

    server.router().handlePrefix("clipboard.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "clipboard.getState") {
            const State st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "clipboard.getHistory") {
            const int limit = static_cast<int>(ipc::json::getInt(req.params, "limit").value_or(100));
            const int offset = static_cast<int>(ipc::json::getInt(req.params, "offset").value_or(0));
            const auto entries = getHistory(limit, offset, false);
            conn.respondWith(req.id, [&entries](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& e : entries) {
                    yyjson_mut_val* item = doc.newObj();
                    serializeEntry(doc, item, e, false);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "clipboard.exportEntryFile") {
            const auto id = ipc::json::getInt(req.params, "id");
            if (!id.has_value() || *id <= 0) {
                conn.respondError(req.id, "invalid entry id");
                return;
            }
            std::string err;
            auto res = exportEntryFile(static_cast<uint64_t>(*id), &err);
            if (!res.has_value()) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&res](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "filePath", res->filePath);
                doc.addStr(obj, "fileUrl", res->fileUrl);
                doc.addStr(obj, "uriList", res->uriList);
                doc.addStr(obj, "mimeType", res->mimeType);
                doc.addBool(obj, "isTemp", res->isTemp);
                doc.addStr(obj, "portalKey", res->portalKey);
                return obj;
            });
            return;
        }
        if (req.method == "clipboard.getEntry") {
            const auto id = ipc::json::getInt(req.params, "id");
            if (!id.has_value() || *id <= 0) {
                conn.respondError(req.id, "id is required");
                return;
            }
            const auto e = getEntry(static_cast<uint64_t>(*id));
            if (!e.has_value()) {
                conn.respondError(req.id, "entry not found");
                return;
            }
            conn.respondWith(req.id, [&e](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeEntry(doc, obj, *e, true);
                return obj;
            });
            return;
        }
        if (req.method == "clipboard.store") {
            std::string raw;
            if (auto txt = ipc::json::getStr(req.params, "text")) {
                raw.assign(*txt);
            } else if (auto b64 = ipc::json::getStr(req.params, "data")) {
                const QByteArray dec = QByteArray::fromBase64(QByteArray::fromRawData(b64->data(), static_cast<qsizetype>(b64->size())));
                raw.assign(dec.constData(), static_cast<size_t>(dec.size()));
            }
            const std::string mime(ipc::json::getStr(req.params, "mimeType").value_or("text/plain;charset=utf-8"));
            const bool pinned = ipc::json::getBool(req.params, "pinned").value_or(false);
            std::string err;
            auto stored = storeEntry(std::move(raw), mime, pinned, {}, {}, &err);
            if (!stored.has_value()) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&stored](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeEntry(doc, obj, *stored, false);
                return obj;
            });
            return;
        }
        if (req.method == "clipboard.copy") {
            const auto txt = ipc::json::getStr(req.params, "text");
            if (!txt.has_value() || txt->empty()) {
                conn.respondError(req.id, "text is required");
                return;
            }
            std::string err;
            if (!copyTextOrBytes(std::string(*txt), "text/plain;charset=utf-8", &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "clipboard.copyFile") {
            std::vector<std::string> paths;
            if (auto* values = yyjson_obj_get(req.params, "filePaths")) {
                if (!yyjson_is_arr(values) || yyjson_arr_size(values) == 0) {
                    conn.respondError(req.id, "filePaths must be a non-empty list of strings");
                    return;
                }
                size_t idx, max;
                yyjson_val* value;
                yyjson_arr_foreach(values, idx, max, value) {
                    if (!yyjson_is_str(value) || yyjson_get_len(value) == 0) {
                        conn.respondError(req.id, "filePaths must be a non-empty list of strings");
                        return;
                    }
                    paths.emplace_back(yyjson_get_str(value));
                }
            } else {
                auto path = ipc::json::getStr(req.params, "filePath");
                if (!path || path->empty()) {
                    conn.respondError(req.id, "filePath is required");
                    return;
                }
                paths.emplace_back(*path);
            }
            std::string err;
            if (!copyFiles(paths, ipc::json::getBool(req.params, "cut").value_or(false), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "copied");
            return;
        }
        if (req.method == "clipboard.copyFileContents") {
            const auto fp = ipc::json::getStr(req.params, "filePath");
            const auto mime = ipc::json::getStr(req.params, "mimeType");
            if (!fp.has_value() || fp->empty()) {
                conn.respondError(req.id, "filePath is required");
                return;
            }
            if (!mime.has_value() || mime->empty()) {
                conn.respondError(req.id, "mimeType is required");
                return;
            }
            std::string err;
            if (!copyFileContents(std::string(*fp), std::string(*mime), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "copied");
            return;
        }
        if (req.method == "clipboard.copyEntry") {
            const auto id = ipc::json::getInt(req.params, "id");
            if (!id.has_value() || *id <= 0) {
                conn.respondError(req.id, "id is required");
                return;
            }
            const bool textOnly = ipc::json::getBool(req.params, "textOnly").value_or(false);
            std::string err;
            if (!copyEntryById(static_cast<uint64_t>(*id), textOnly, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "clipboard.deleteEntry") {
            const auto id = ipc::json::getInt(req.params, "id");
            if (!id.has_value() || *id <= 0) {
                conn.respondError(req.id, "id is required");
                return;
            }
            if (!deleteEntry(static_cast<uint64_t>(*id))) {
                conn.respondError(req.id, "entry not found");
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "clipboard.deleteMatching") {
            const std::string q(ipc::json::getStr(req.params, "query").value_or(""));
            const std::string t(ipc::json::getStr(req.params, "type").value_or(""));
            if (q.empty() && t.empty()) {
                conn.respondError(req.id, "query or type is required");
                return;
            }
            const int removed = deleteMatching(q, t);
            conn.respondWith(req.id, [removed](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addBool(obj, "success", true);
                doc.addInt(obj, "deleted", removed);
                return obj;
            });
            return;
        }
        if (req.method == "clipboard.clearHistory") {
            clearHistory(true);
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "clipboard.search") {
            SearchParams p;
            if (auto q = ipc::json::getStr(req.params, "query")) {
                p.query.assign(*q);
            }
            if (auto mt = ipc::json::getStr(req.params, "mimeType")) {
                p.mimeType.assign(*mt);
            }
            if (auto tp = ipc::json::getStr(req.params, "type")) {
                p.type.assign(*tp);
            }
            p.isImage = ipc::json::getBool(req.params, "isImage");
            p.pinned = ipc::json::getBool(req.params, "pinned");
            p.limit = static_cast<int>(ipc::json::getInt(req.params, "limit").value_or(50));
            p.offset = static_cast<int>(ipc::json::getInt(req.params, "offset").value_or(0));
            const SearchResult sr = search(p);
            conn.respondWith(req.id, [&sr](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& e : sr.entries) {
                    yyjson_mut_val* item = doc.newObj();
                    serializeEntry(doc, item, e, false);
                    doc.arrAddVal(arr, item);
                }
                doc.addVal(obj, "entries", arr);
                doc.addInt(obj, "total", sr.total);
                doc.addBool(obj, "hasMore", sr.hasMore);
                return obj;
            });
            return;
        }
        if (req.method == "clipboard.pinEntry") {
            const auto id = ipc::json::getInt(req.params, "id");
            if (!id.has_value() || *id <= 0) {
                conn.respondError(req.id, "id is required");
                return;
            }
            std::string err;
            if (!pinEntry(static_cast<uint64_t>(*id), &err)) {
                conn.respondError(req.id, err.empty() ? "entry not found" : err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "clipboard.unpinEntry") {
            const auto id = ipc::json::getInt(req.params, "id");
            if (!id.has_value() || *id <= 0) {
                conn.respondError(req.id, "id is required");
                return;
            }
            unpinEntry(static_cast<uint64_t>(*id));
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "clipboard.editEntry") {
            const auto id = ipc::json::getInt(req.params, "id");
            const auto txt = ipc::json::getStr(req.params, "text");
            if (!id.has_value() || !txt.has_value()) {
                conn.respondError(req.id, "id and text are required");
                return;
            }
            std::string err;
            if (!editEntry(static_cast<uint64_t>(*id), std::string(*txt), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "clipboard.getPinnedEntries") {
            const auto entries = getPinnedEntries();
            conn.respondWith(req.id, [&entries](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& e : entries) {
                    yyjson_mut_val* item = doc.newObj();
                    serializeEntry(doc, item, e, false);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "clipboard.getPinnedCount") {
            const int cnt = getPinnedCount();
            conn.respondWith(req.id, [cnt](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addInt(obj, "count", cnt);
                return obj;
            });
            return;
        }
        if (req.method == "clipboard.pasteSupported") {
            conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addBool(obj, "supported", false);
                return obj;
            });
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

std::string detectImageMime(std::string_view data) {
    if (data.size() >= 8 &&
        static_cast<unsigned char>(data[0]) == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G' &&
        static_cast<unsigned char>(data[4]) == 0x0D && static_cast<unsigned char>(data[5]) == 0x0A &&
        static_cast<unsigned char>(data[6]) == 0x1A && static_cast<unsigned char>(data[7]) == 0x0A) {
        return "image/png";
    }
    if (data.size() >= 3 &&
        static_cast<unsigned char>(data[0]) == 0xFF &&
        static_cast<unsigned char>(data[1]) == 0xD8 &&
        static_cast<unsigned char>(data[2]) == 0xFF) {
        return "image/jpeg";
    }
    if (data.size() >= 6 && (data.substr(0, 6) == "GIF87a" || data.substr(0, 6) == "GIF89a")) {
        return "image/gif";
    }
    if (data.size() >= 12 && data.substr(0, 4) == "RIFF" && data.substr(8, 4) == "WEBP") {
        return "image/webp";
    }
    if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') {
        return "image/bmp";
    }
    if (data.size() >= 4 &&
        ((data[0] == 'I' && data[1] == 'I' && static_cast<unsigned char>(data[2]) == 0x2A && data[3] == 0x00) ||
         (data[0] == 'M' && data[1] == 'M' && data[2] == 0x00 && static_cast<unsigned char>(data[3]) == 0x2A))) {
        return "image/tiff";
    }
    return {};
}

}  // namespace dms::clipboard
