#include "wallpaper/wallpaper_manager.hpp"
#include "wallpaper/wallpaper_glow.hpp"

#include <QDateTime>
#include <QImageReader>
#include <QMetaObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTimeZone>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace dms::wallpaper {

namespace {

std::string toLowerCopy(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string formatIso8601Utc(int64_t ms) {
    if (ms <= 0) {
        return "1970-01-01T00:00:00Z";
    }
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(Qt::ISODate).toStdString();
}

void serializeSchedule(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ScheduleConfig& sc) {
    doc.addBool(obj, "enabled", sc.enabled);
    doc.addStr(obj, "mode", sc.mode);
    doc.addInt(obj, "intervalSec", sc.intervalSec);
    doc.addStr(obj, "time", sc.time);
}

}  // namespace

WallpaperManager::WallpaperManager(QObject* parent) : QObject(parent) {
    rotationTimer_.setSingleShot(true);
    connect(&rotationTimer_, &QTimer::timeout, this, [this]() { armTimerAndNotify(true, {}); });
}

WallpaperManager::~WallpaperManager() {
    shuttingDown_.store(true);
    std::vector<QThread*> threads;
    {
        std::lock_guard<std::mutex> lock(glowMu_);
        threads.swap(glowThreads_);
    }
    for (QThread* th : threads) {
        if (th != nullptr) {
            th->wait();
            delete th;
        }
    }
}

State WallpaperManager::getState() const {
    std::shared_lock lock(mu_);
    return state_;
}

void WallpaperManager::setConfig(const Config& cfg) {
    {
        std::unique_lock lock(mu_);
        state_.config = cfg;
    }
    armTimerAndNotify(false, {});
}

void WallpaperManager::resetSchedule(const std::string& target) {
    armTimerAndNotify(true, target);
}

void WallpaperManager::armTimerAndNotify(bool incrementSeq, const std::string& target) {
    int nextIntervalMs = 0;
    {
        std::unique_lock lock(mu_);
        if (incrementSeq) {
            ++state_.cycleSeq;
            state_.target = target;
        }
        if (state_.config.global.enabled && state_.config.global.intervalSec > 0) {
            nextIntervalMs = state_.config.global.intervalSec * 1000;
            state_.nextRotationMs = nowMs() + nextIntervalMs;
        } else {
            state_.nextRotationMs = 0;
        }
    }

    if (nextIntervalMs > 0) {
        rotationTimer_.start(nextIntervalMs);
    } else {
        rotationTimer_.stop();
    }

    if (ipcServer_ != nullptr) {
        const State st = getState();
        ipcServer_->publishEvent("wallpaper", [&st](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, st);
            return obj;
        });
    }
}

Library WallpaperManager::listWallpapers(
    const std::vector<Folder>& folders, const std::vector<std::string>& extensions, size_t maxItems) {
    Library lib;
    std::unordered_set<std::string> extSet;
    for (const auto& ext : extensions) {
        std::string e = toLowerCopy(ext);
        if (!e.empty() && e.front() != '.') {
            e.insert(e.begin(), '.');
        }
        if (!e.empty()) {
            extSet.insert(std::move(e));
        }
    }
    std::unordered_set<std::string> seen;

    for (const auto& f : folders) {
        std::error_code ec;
        const fs::path root(f.path);
        if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
            lib.missing.push_back(f.path);
            continue;
        }

        auto handleEntry = [&](const fs::directory_entry& entry) {
            if (!entry.is_regular_file(ec)) {
                return;
            }
            const std::string ext = toLowerCopy(entry.path().extension().string());
            if (extSet.find(ext) == extSet.end()) {
                return;
            }
            const fs::path canon = fs::weakly_canonical(entry.path(), ec);
            const std::string key = ec ? entry.path().string() : canon.string();
            if (!seen.insert(key).second) {
                return;
            }
            if (lib.items.size() >= maxItems) {
                lib.truncated = true;
                return;
            }
            const auto sz = static_cast<int64_t>(entry.file_size(ec));
            const auto ftime = entry.last_write_time(ec);
            const auto sctp = std::chrono::time_point_cast<std::chrono::seconds>(
                ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            lib.items.push_back(Item{
                .path = entry.path().string(),
                .folder = f.path,
                .size = ec ? 0 : sz,
                .mtime = ec ? 0 : sctp.time_since_epoch().count(),
            });
        };

        if (f.recursive) {
            for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator();
                 it.increment(ec)) {
                if (ec) {
                    continue;
                }
                const std::string fname = it->path().filename().string();
                if (!fname.empty() && fname.front() == '.' && it->is_directory(ec)) {
                    it.disable_recursion_pending();
                    continue;
                }
                handleEntry(*it);
                if (lib.truncated) {
                    return lib;
                }
            }
        } else {
            for (const auto& entry : fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
                handleEntry(entry);
                if (lib.truncated) {
                    return lib;
                }
            }
        }
    }

    std::sort(lib.items.begin(), lib.items.end(), [](const Item& a, const Item& b) { return a.path < b.path; });
    return lib;
}

std::vector<std::string> WallpaperManager::suggestFolders(const std::vector<std::string>& existing) {
    std::unordered_set<std::string> have(existing.begin(), existing.end());
    std::vector<std::string> out;
    const char* home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0') {
        return out;
    }
    const std::vector<fs::path> candidates = {
        fs::path(home) / "Pictures" / "Wallpapers",
        fs::path(home) / "Pictures",
        fs::path(home) / "Wallpapers",
    };
    std::error_code ec;
    for (const auto& c : candidates) {
        if (have.find(c.string()) == have.end() && fs::exists(c, ec) && fs::is_directory(c, ec)) {
            out.push_back(c.string());
        }
    }
    return out;
}

bool WallpaperManager::folderListed(const std::string& path, const std::vector<std::string>& folders) {
    std::error_code ec;
    const fs::path realTarget = fs::weakly_canonical(path, ec);
    for (const auto& f : folders) {
        const fs::path realFolder = fs::weakly_canonical(f, ec);
        if (realTarget == realFolder) {
            return true;
        }
    }
    return false;
}

std::string WallpaperManager::folderOf(const std::string& path, const std::vector<Folder>& folders) {
    std::error_code ec;
    const fs::path targetDir = fs::weakly_canonical(fs::path(path).parent_path(), ec);
    std::string best;
    for (const auto& f : folders) {
        const fs::path rf = fs::weakly_canonical(f.path, ec);
        if (rf.empty()) {
            continue;
        }
        const std::string rfStr = rf.string();
        const std::string tdStr = targetDir.string();
        if (tdStr == rfStr || (f.recursive && tdStr.starts_with(rfStr + "/"))) {
            if (f.path.size() > best.size()) {
                best = f.path;
            }
        }
    }
    return best;
}

void WallpaperManager::populateDimensions(std::vector<Item>& items) {
    struct CacheEntry {
        int width = 0;
        int height = 0;
        int64_t size = 0;
        int64_t mtime = 0;
    };
    static std::mutex cacheMu;
    static std::unordered_map<std::string, CacheEntry> cache;
    static constexpr size_t kCacheMax = 100000;

    QString ffprobeBin;
    bool checkedFfprobe = false;

    for (auto& it : items) {
        if (it.path.ends_with(".svg") || it.path.ends_with(".SVG")) {
            continue;
        }
        {
            std::lock_guard lock(cacheMu);
            if (auto found = cache.find(it.path);
                found != cache.end() && found->second.size == it.size && found->second.mtime == it.mtime) {
                it.width = found->second.width;
                it.height = found->second.height;
                continue;
            }
        }

        QSize sz = QImageReader(QString::fromStdString(it.path)).size();
        bool cacheResult = true;
        if (!sz.isValid()) {
            if (!checkedFfprobe) {
                ffprobeBin = QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
                checkedFfprobe = true;
            }
            if (!ffprobeBin.isEmpty()) {
                QProcess probe;
                probe.start(
                    ffprobeBin,
                    {
                        QStringLiteral("-v"),
                        QStringLiteral("error"),
                        QStringLiteral("-select_streams"),
                        QStringLiteral("v:0"),
                        QStringLiteral("-show_entries"),
                        QStringLiteral("stream=width,height:stream_side_data=rotation"),
                        QStringLiteral("-of"),
                        QStringLiteral("json"),
                        QStringLiteral("-i"),
                        QString::fromStdString("file:" + it.path),
                    });
                if (probe.waitForFinished(2000) && probe.exitCode() == 0) {
                    const QByteArray out = probe.readAllStandardOutput();
                    yyjson_doc* doc = yyjson_read(out.constData(), static_cast<size_t>(out.size()), 0);
                    if (doc != nullptr) {
                        yyjson_val* root = yyjson_doc_get_root(doc);
                        yyjson_val* streams = yyjson_is_obj(root) ? yyjson_obj_get(root, "streams") : nullptr;
                        yyjson_val* st0 = (yyjson_is_arr(streams) && yyjson_arr_size(streams) > 0)
                            ? yyjson_arr_get_first(streams)
                            : nullptr;
                        if (yyjson_is_obj(st0)) {
                            int w = static_cast<int>(ipc::json::getInt(st0, "width").value_or(0));
                            int h = static_cast<int>(ipc::json::getInt(st0, "height").value_or(0));
                            if (yyjson_val* sd = yyjson_obj_get(st0, "side_data_list"); yyjson_is_arr(sd)) {
                                size_t si = 0, smax = 0;
                                yyjson_val* item = nullptr;
                                yyjson_arr_foreach(sd, si, smax, item) {
                                    if (auto rot = ipc::json::getInt(item, "rotation");
                                        rot.has_value() && (std::abs(*rot) % 180) == 90) {
                                        std::swap(w, h);
                                        break;
                                    }
                                }
                            }
                            if (w > 0 && h > 0) {
                                sz = QSize(w, h);
                            }
                        }
                        yyjson_doc_free(doc);
                    }
                } else {
                    cacheResult = false;
                }
            } else {
                cacheResult = false;
            }
        }

        const int w = (sz.isValid() && sz.width() > 0 && sz.height() > 0) ? sz.width() : 0;
        const int h = (w > 0) ? sz.height() : 0;
        it.width = w;
        it.height = h;
        if (cacheResult) {
            std::lock_guard lock(cacheMu);
            if (cache.size() >= kCacheMax) {
                cache.clear();
            }
            cache.insert_or_assign(it.path, CacheEntry{w, h, it.size, it.mtime});
        }
    }
}

void WallpaperManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    yyjson_mut_val* cfg = doc.newObj();
    doc.addBool(cfg, "perMonitor", st.config.perMonitor);
    yyjson_mut_val* glob = doc.newObj();
    serializeSchedule(doc, glob, st.config.global);
    doc.addVal(cfg, "global", glob);
    yyjson_mut_val* mons = doc.newObj();
    for (const auto& [name, sc] : st.config.monitors) {
        yyjson_mut_val* mo = doc.newObj();
        serializeSchedule(doc, mo, sc);
        doc.addVal(mons, name.c_str(), mo);
    }
    doc.addVal(cfg, "monitors", mons);
    doc.addVal(obj, "config", cfg);

    doc.addStr(obj, "nextRotation", formatIso8601Utc(st.nextRotationMs));
    doc.addUInt(obj, "cycleSeq", st.cycleSeq);
    doc.addStr(obj, "target", st.target);
}

void WallpaperManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("wallpaper");
    server.registerSubscriptionService("wallpaper", [this](ipc::JsonMutDoc& doc) {
        const State st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("wallpaper.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "wallpaper.getState") {
            const State st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "wallpaper.trigger") {
            resetSchedule(std::string(ipc::json::getStr(req.params, "target").value_or("")));
            conn.respondSuccess(req.id, "wallpaper schedule reset");
            return;
        }
        if (req.method == "wallpaper.setConfig") {
            yyjson_val* cfgVal = (req.params != nullptr && yyjson_is_obj(req.params))
                                     ? yyjson_obj_get(req.params, "config")
                                     : nullptr;
            if (cfgVal == nullptr || !yyjson_is_obj(cfgVal)) {
                conn.respondError(req.id, "missing or invalid 'config' parameter");
                return;
            }
            Config cfg;
            cfg.perMonitor = ipc::json::getBool(cfgVal, "perMonitor").value_or(false);
            if (yyjson_val* gv = yyjson_obj_get(cfgVal, "global"); gv != nullptr && yyjson_is_obj(gv)) {
                cfg.global.enabled = ipc::json::getBool(gv, "enabled").value_or(false);
                cfg.global.mode = std::string(ipc::json::getStr(gv, "mode").value_or("interval"));
                cfg.global.intervalSec = static_cast<int>(ipc::json::getInt(gv, "intervalSec").value_or(300));
                cfg.global.time = std::string(ipc::json::getStr(gv, "time").value_or(""));
            }
            setConfig(cfg);
            conn.respondSuccess(req.id, "wallpaper schedule set");
            return;
        }
        if (req.method == "wallpaper.list") {
            yyjson_val* foldersVal = (req.params != nullptr && yyjson_is_obj(req.params))
                                         ? yyjson_obj_get(req.params, "folders")
                                         : nullptr;
            yyjson_val* extVal = (req.params != nullptr && yyjson_is_obj(req.params))
                                     ? yyjson_obj_get(req.params, "extensions")
                                     : nullptr;
            if (foldersVal == nullptr || !yyjson_is_arr(foldersVal)) {
                conn.respondError(req.id, "missing or invalid 'folders' parameter");
                return;
            }
            if (extVal == nullptr || !yyjson_is_arr(extVal) || yyjson_arr_size(extVal) == 0) {
                conn.respondError(req.id, "missing or invalid 'extensions' parameter");
                return;
            }
            std::vector<Folder> folders;
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(foldersVal, idx, max, item) {
                if (auto p = ipc::json::getStr(item, "path")) {
                    folders.push_back(Folder{
                        .path = std::string(*p),
                        .recursive = ipc::json::getBool(item, "recursive").value_or(false),
                    });
                }
            }
            std::vector<std::string> exts;
            yyjson_arr_foreach(extVal, idx, max, item) {
                if (yyjson_is_str(item)) {
                    exts.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                }
            }
            Library lib = listWallpapers(folders, exts);
            if (ipc::json::getBool(req.params, "dimensions").value_or(false)) {
                populateDimensions(lib.items);
            }
            conn.respondWith(req.id, [&lib](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* itemsArr = doc.newArr();
                for (const auto& it : lib.items) {
                    yyjson_mut_val* io = doc.newObj();
                    doc.addStr(io, "path", it.path);
                    doc.addStr(io, "folder", it.folder);
                    doc.addInt(io, "size", it.size);
                    doc.addInt(io, "mtime", it.mtime);
                    if (it.width > 0) {
                        doc.addInt(io, "width", it.width);
                    }
                    if (it.height > 0) {
                        doc.addInt(io, "height", it.height);
                    }
                    doc.arrAddVal(itemsArr, io);
                }
                doc.addVal(obj, "items", itemsArr);
                yyjson_mut_val* missArr = doc.newArr();
                for (const auto& m : lib.missing) {
                    doc.arrAddStr(missArr, m);
                }
                doc.addVal(obj, "missing", missArr);
                doc.addBool(obj, "truncated", lib.truncated);
                return obj;
            });
            return;
        }
        if (req.method == "wallpaper.suggestFolders") {
            std::vector<std::string> existing;
            if (yyjson_val* arr = req.params ? yyjson_obj_get(req.params, "folders") : nullptr;
                arr && yyjson_is_arr(arr)) {
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(arr, idx, max, item) {
                    if (yyjson_is_str(item)) {
                        existing.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                    }
                }
            }
            const auto out = suggestFolders(existing);
            conn.respondWith(req.id, [&out](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& s : out) {
                    doc.arrAddStr(arr, s);
                }
                return arr;
            });
            return;
        }
        if (req.method == "wallpaper.folderListed") {
            const auto path = ipc::json::getStr(req.params, "path");
            if (!path.has_value() || path->empty()) {
                conn.respondError(req.id, "path is required");
                return;
            }
            std::vector<std::string> folders;
            if (yyjson_val* arr = req.params ? yyjson_obj_get(req.params, "folders") : nullptr;
                arr && yyjson_is_arr(arr)) {
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(arr, idx, max, item) {
                    if (yyjson_is_str(item)) {
                        folders.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                    }
                }
            }
            const bool listed = folderListed(std::string(*path), folders);
            conn.respondWith(req.id, [listed](ipc::JsonMutDoc& doc) {
                return yyjson_mut_bool(doc.raw(), listed);
            });
            return;
        }
        if (req.method == "wallpaper.folderOf") {
            const auto path = ipc::json::getStr(req.params, "path");
            if (!path.has_value() || path->empty()) {
                conn.respondError(req.id, "path is required");
                return;
            }
            std::vector<Folder> folders;
            if (yyjson_val* arr = req.params ? yyjson_obj_get(req.params, "folders") : nullptr;
                arr && yyjson_is_arr(arr)) {
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(arr, idx, max, item) {
                    if (auto p = ipc::json::getStr(item, "path")) {
                        folders.push_back(Folder{
                            .path = std::string(*p),
                            .recursive = ipc::json::getBool(item, "recursive").value_or(false),
                        });
                    }
                }
            }
            const std::string owner = folderOf(std::string(*path), folders);
            conn.respondWith(req.id, [&owner](ipc::JsonMutDoc& doc) {
                return yyjson_mut_strncpy(doc.raw(), owner.data(), owner.size());
            });
            return;
        }
        if (req.method == "wallpaper.glowMask") {
            const auto path = ipc::json::getStr(req.params, "image");
            if (!path.has_value() || path->empty()) {
                conn.respondError(req.id, "image is required");
                return;
            }
            if (shuttingDown_.load()) {
                conn.respondError(req.id, "wallpaper manager stopped");
                return;
            }
            GlowMaskRequest glowReq;
            glowReq.imagePath = std::string(*path);
            glowReq.cacheDir = std::string(ipc::json::getStr(req.params, "cache").value_or(""));
            glowReq.threshold = static_cast<int>(ipc::json::getInt(req.params, "threshold").value_or(50));
            glowReq.colors = std::string(ipc::json::getStr(req.params, "colors").value_or("hue"));
            glowReq.force = ipc::json::getBool(req.params, "force").value_or(false);

            const uint64_t connId = conn.connectionId();
            const ipc::RequestId reqId = req.id;
            QThread* th = QThread::create([this, glowReq = std::move(glowReq), connId, reqId]() {
                GlowMaskResult res;
                std::string err;
                const bool ok = computeGlowMask(glowReq, &res, &err);
                if (shuttingDown_.load()) {
                    return;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, ok, res = std::move(res), err = std::move(err), connId, reqId]() {
                        if (ipcServer_ == nullptr || shuttingDown_.load()) {
                            return;
                        }
                        if (ok) {
                            ipcServer_->respondAsync(connId, reqId, [&res](ipc::JsonMutDoc& doc) {
                                yyjson_mut_val* obj = doc.newObj();
                                doc.addStr(obj, "core", res.corePath);
                                doc.addStr(obj, "info", res.infoPath);
                                doc.addStr(obj, "dist", res.distPath);
                                doc.addStr(obj, "colors", res.colorsPath);
                                doc.addInt(obj, "width", res.width);
                                doc.addInt(obj, "height", res.height);
                                doc.addStr(obj, "color", res.color);
                                doc.addDouble(obj, "share", res.share);
                                doc.addInt(obj, "spots", res.spots);
                                doc.addDouble(obj, "minX", res.minX);
                                doc.addDouble(obj, "minY", res.minY);
                                doc.addDouble(obj, "maxX", res.maxX);
                                doc.addDouble(obj, "maxY", res.maxY);
                                doc.addBool(obj, "cached", res.cached);
                                return obj;
                            });
                        } else {
                            ipcServer_->respondAsyncError(connId, reqId, err);
                        }
                    },
                    Qt::QueuedConnection);
            });
            {
                std::lock_guard<std::mutex> lock(glowMu_);
                glowThreads_.push_back(th);
            }
            connect(th, &QThread::finished, this, [this, th]() {
                std::lock_guard<std::mutex> lock(glowMu_);
                glowThreads_.erase(std::remove(glowThreads_.begin(), glowThreads_.end(), th), glowThreads_.end());
                th->deleteLater();
            });
            th->start();
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::wallpaper
