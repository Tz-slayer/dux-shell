#include "mime/mime_manager.hpp"

#include <QDir>
#include <QMimeDatabase>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace dms::mime {

namespace {

std::string trim(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

std::vector<std::string> splitSemicolonList(std::string_view sv) {
    std::vector<std::string> out;
    while (!sv.empty()) {
        const size_t pos = sv.find(';');
        const std::string_view token = (pos == std::string_view::npos) ? sv : sv.substr(0, pos);
        std::string cleaned = trim(token);
        if (!cleaned.empty()) {
            out.push_back(std::move(cleaned));
        }
        if (pos == std::string_view::npos) {
            break;
        }
        sv.remove_prefix(pos + 1);
    }
    return out;
}

void appendUnique(std::vector<std::string>& dst, const std::string& val) {
    if (std::find(dst.begin(), dst.end(), val) == dst.end()) {
        dst.push_back(val);
    }
}

std::vector<std::string> resolveDefaultDataDirs() {
    std::vector<std::string> dirs;
    if (const char* homeData = std::getenv("XDG_DATA_HOME"); homeData != nullptr && homeData[0] != '\0') {
        dirs.emplace_back(homeData);
    } else if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        dirs.push_back(std::string(home) + "/.local/share");
    }
    const char* sysDirs = std::getenv("XDG_DATA_DIRS");
    const std::string raw = (sysDirs != nullptr && sysDirs[0] != '\0') ? sysDirs : "/usr/local/share:/usr/share";
    std::stringstream ss(raw);
    std::string item;
    while (std::getline(ss, item, ':')) {
        if (!item.empty()) {
            appendUnique(dirs, item);
        }
    }
    return dirs;
}

std::string resolveDefaultConfigHome() {
    if (const char* cfg = std::getenv("XDG_CONFIG_HOME"); cfg != nullptr && cfg[0] != '\0') {
        return cfg;
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::string(home) + "/.config";
    }
    return "/tmp";
}

}  // namespace

MimeManager::MimeManager(std::string configHome, std::vector<std::string> dataDirs)
    : configHome_(configHome.empty() ? resolveDefaultConfigHome() : std::move(configHome)),
      dataDirs_(dataDirs.empty() ? resolveDefaultDataDirs() : std::move(dataDirs)) {}

void MimeManager::invalidateCache() {
    std::lock_guard lock(mu_);
    loaded_ = false;
    defaults_.clear();
    added_.clear();
    removed_.clear();
    cachedAssociations_.clear();
    desktopApps_.clear();
}

std::string MimeManager::stripMimeParams(std::string_view raw) {
    const size_t semi = raw.find(';');
    std::string s = trim((semi == std::string_view::npos) ? raw : raw.substr(0, semi));
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (s.find('/') == std::string::npos) {
        return {};
    }
    return s;
}

std::string MimeManager::mimeTypeForPath(const std::string& path) const {
    QMimeDatabase db;
    const QMimeType mt = db.mimeTypeForFile(QString::fromStdString(path), QMimeDatabase::MatchDefault);
    return mt.isValid() ? mt.name().toStdString() : std::string{};
}

std::string MimeManager::userMimeappsPath() const {
    return configHome_ + "/mimeapps.list";
}

void MimeManager::parseMimeappsFileLocked(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        return;
    }
    enum class Section { None, Default, Added, Removed };
    Section sec = Section::None;
    std::string line;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t.front() == '#') {
            continue;
        }
        if (t.front() == '[' && t.back() == ']') {
            if (t == "[Default Applications]") {
                sec = Section::Default;
            } else if (t == "[Added Associations]") {
                sec = Section::Added;
            } else if (t == "[Removed Associations]") {
                sec = Section::Removed;
            } else {
                sec = Section::None;
            }
            continue;
        }
        if (sec == Section::None) {
            continue;
        }
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string mime = stripMimeParams(t.substr(0, eq));
        if (mime.empty()) {
            continue;
        }
        const auto entries = splitSemicolonList(std::string_view(t).substr(eq + 1));
        for (const auto& id : entries) {
            if (sec == Section::Default) {
                appendUnique(defaults_[mime], id);
            } else if (sec == Section::Added) {
                appendUnique(added_[mime], id);
            } else if (sec == Section::Removed) {
                appendUnique(removed_[mime], id);
            }
        }
    }
}

void MimeManager::parseMimeinfoCacheLocked(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        return;
    }
    bool inCache = false;
    std::string line;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t.front() == '#') {
            continue;
        }
        if (t.front() == '[' && t.back() == ']') {
            inCache = (t == "[MIME Cache]");
            continue;
        }
        if (!inCache) {
            continue;
        }
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string mime = stripMimeParams(t.substr(0, eq));
        if (mime.empty()) {
            continue;
        }
        for (const auto& id : splitSemicolonList(std::string_view(t).substr(eq + 1))) {
            appendUnique(cachedAssociations_[mime], id);
        }
    }
}

void MimeManager::scanDesktopDirLocked(const std::string& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) {
        return;
    }
    for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        if (ec || !entry.is_regular_file(ec)) {
            continue;
        }
        if (entry.path().extension() != ".desktop") {
            continue;
        }
        std::error_code relEc;
        std::string rel = fs::relative(entry.path(), dir, relEc).generic_string();
        if (relEc || rel.empty()) {
            continue;
        }
        std::replace(rel.begin(), rel.end(), '/', '-');
        if (desktopApps_.find(rel) != desktopApps_.end()) {
            continue;
        }

        std::ifstream in(entry.path());
        if (!in.is_open()) {
            continue;
        }
        DesktopInfo info;
        info.id = rel;
        bool inDesktopEntry = false;
        std::string line;
        while (std::getline(in, line)) {
            const std::string t = trim(line);
            if (t.empty() || t.front() == '#') {
                continue;
            }
            if (t.front() == '[' && t.back() == ']') {
                inDesktopEntry = (t == "[Desktop Entry]");
                continue;
            }
            if (!inDesktopEntry) {
                continue;
            }
            const size_t eq = t.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string_view k = std::string_view(t).substr(0, eq);
            const std::string v = trim(std::string_view(t).substr(eq + 1));
            if (k == "Name" && info.name.empty()) {
                info.name = v;
            } else if (k == "Icon" && info.icon.empty()) {
                info.icon = v;
            } else if ((k == "Hidden" || k == "NoDisplay") && v == "true") {
                info.hidden = true;
            }
        }
        if (info.name.empty()) {
            info.name = rel;
        }
        desktopApps_.emplace(rel, std::move(info));
    }
}

void MimeManager::ensureLoadedLocked() {
    if (loaded_) {
        return;
    }
    parseMimeappsFileLocked(userMimeappsPath());
    for (const auto& dir : dataDirs_) {
        const std::string appDir = dir + "/applications";
        parseMimeappsFileLocked(appDir + "/mimeapps.list");
        parseMimeinfoCacheLocked(appDir + "/mimeinfo.cache");
        scanDesktopDirLocked(appDir);
    }
    loaded_ = true;
}

std::string MimeManager::getDefault(std::string_view mimeType) {
    const std::string canonical = stripMimeParams(mimeType);
    if (canonical.empty()) {
        return {};
    }
    std::lock_guard lock(mu_);
    ensureLoadedLocked();

    if (auto it = defaults_.find(canonical); it != defaults_.end()) {
        for (const auto& id : it->second) {
            if (desktopApps_.find(id) != desktopApps_.end() || desktopApps_.empty()) {
                return id;
            }
        }
    }
    const auto& rem = removed_[canonical];
    auto pickFrom = [&](const std::unordered_map<std::string, std::vector<std::string>>& src) -> std::string {
        auto it = src.find(canonical);
        if (it == src.end()) {
            return {};
        }
        for (const auto& id : it->second) {
            if (std::find(rem.begin(), rem.end(), id) == rem.end()) {
                return id;
            }
        }
        return {};
    };
    if (std::string id = pickFrom(added_); !id.empty()) {
        return id;
    }
    return pickFrom(cachedAssociations_);
}

std::vector<std::string> MimeManager::appsForMime(std::string_view mimeType) {
    const std::string canonical = stripMimeParams(mimeType);
    if (canonical.empty()) {
        return {};
    }
    std::lock_guard lock(mu_);
    ensureLoadedLocked();

    std::vector<std::string> result;
    const auto& rem = removed_[canonical];
    auto collect = [&](const std::unordered_map<std::string, std::vector<std::string>>& src) {
        auto it = src.find(canonical);
        if (it == src.end()) {
            return;
        }
        for (const auto& id : it->second) {
            if (std::find(rem.begin(), rem.end(), id) == rem.end()) {
                appendUnique(result, id);
            }
        }
    };
    collect(defaults_);
    collect(added_);
    collect(cachedAssociations_);
    return result;
}

std::vector<HandlerApp> MimeManager::handlersForMime(std::string_view mimeType) {
    const auto ids = appsForMime(mimeType);
    std::lock_guard lock(mu_);
    ensureLoadedLocked();

    std::vector<HandlerApp> apps;
    apps.reserve(ids.size());
    for (const auto& id : ids) {
        auto it = desktopApps_.find(id);
        if (it != desktopApps_.end()) {
            apps.push_back(HandlerApp{it->second.id, it->second.name, it->second.icon});
        } else {
            apps.push_back(HandlerApp{id, id, {}});
        }
    }
    return apps;
}

std::unordered_map<std::string, std::string> MimeManager::queryDefaults(const std::vector<std::string>& mimeTypes) {
    std::unordered_map<std::string, std::string> out;
    for (const auto& mt : mimeTypes) {
        const std::string canonical = stripMimeParams(mt);
        if (!canonical.empty()) {
            out.emplace(canonical, getDefault(canonical));
        }
    }
    return out;
}

bool MimeManager::setDefault(std::string_view mimeType, std::string_view desktopId, std::string* errOut) {
    return setDefaults({std::string(mimeType)}, desktopId, errOut);
}

bool MimeManager::setDefaults(
    const std::vector<std::string>& mimeTypes, std::string_view desktopId, std::string* errOut) {
    if (desktopId.empty()) {
        if (errOut != nullptr) {
            *errOut = "desktopId is required";
        }
        return false;
    }

    std::vector<std::string> canonicals;
    for (const auto& mt : mimeTypes) {
        std::string c = stripMimeParams(mt);
        if (!c.empty()) {
            canonicals.push_back(std::move(c));
        }
    }
    if (canonicals.empty()) {
        if (errOut != nullptr) {
            *errOut = "no valid mime types provided";
        }
        return false;
    }

    const std::string path = userMimeappsPath();
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);

    // Read existing lines preserving unrelated sections and formatting.
    std::vector<std::string> lines;
    {
        std::ifstream in(path);
        std::string line;
        while (std::getline(in, line)) {
            lines.push_back(line);
        }
    }

    std::vector<std::string> outLines;
    bool inDefault = false;
    bool sawDefaultSection = false;
    std::unordered_map<std::string, bool> updated;

    auto flushMissingDefaults = [&]() {
        for (const auto& m : canonicals) {
            if (!updated[m]) {
                outLines.push_back(m + "=" + std::string(desktopId));
                updated[m] = true;
            }
        }
    };

    for (const auto& line : lines) {
        const std::string t = trim(line);
        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            if (inDefault) {
                flushMissingDefaults();
            }
            inDefault = (t == "[Default Applications]");
            if (inDefault) {
                sawDefaultSection = true;
            }
            outLines.push_back(line);
            continue;
        }
        if (inDefault) {
            const size_t eq = t.find('=');
            if (eq != std::string::npos) {
                const std::string key = stripMimeParams(t.substr(0, eq));
                if (std::find(canonicals.begin(), canonicals.end(), key) != canonicals.end()) {
                    outLines.push_back(key + "=" + std::string(desktopId));
                    updated[key] = true;
                    continue;
                }
            }
        }
        outLines.push_back(line);
    }

    if (inDefault) {
        flushMissingDefaults();
    } else if (!sawDefaultSection) {
        if (!outLines.empty() && !outLines.back().empty()) {
            outLines.emplace_back();
        }
        outLines.emplace_back("[Default Applications]");
        flushMissingDefaults();
    }

    QSaveFile save(QString::fromStdString(path));
    if (!save.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (errOut != nullptr) {
            *errOut = "failed to open mimeapps.list for writing";
        }
        return false;
    }
    for (const auto& l : outLines) {
        save.write(l.data(), static_cast<qint64>(l.size()));
        save.write("\n", 1);
    }
    if (!save.commit()) {
        if (errOut != nullptr) {
            *errOut = "failed to commit mimeapps.list";
        }
        return false;
    }

    invalidateCache();
    return true;
}

void MimeManager::registerIpc(ipc::IpcServer& server) {
    server.router().handlePrefix("mime.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "mime.invalidate") {
            invalidateCache();
            conn.respondSuccess(req.id);
            return;
        }

        if (req.method == "mime.getDefault") {
            std::string mime;
            if (auto mt = ipc::json::getStr(req.params, "mimeType")) {
                mime = stripMimeParams(*mt);
            } else if (auto path = ipc::json::getStr(req.params, "path"); path.has_value() && !path->empty()) {
                mime = mimeTypeForPath(std::string(*path));
                if (mime.empty()) {
                    conn.respondError(req.id, "no mime type matches path");
                    return;
                }
            } else {
                conn.respondError(req.id, "missing 'mimeType' or 'path' parameter");
                return;
            }
            if (mime.empty()) {
                conn.respondError(req.id, "invalid 'mimeType' parameter");
                return;
            }
            const std::string desktopId = getDefault(mime);
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "mimeType", mime);
                doc.addStr(obj, "desktopId", desktopId);
                return obj;
            });
            return;
        }

        if (req.method == "mime.setDefault") {
            const auto mt = ipc::json::getStr(req.params, "mimeType");
            const auto id = ipc::json::getStr(req.params, "desktopId");
            if (!mt.has_value() || !id.has_value() || id->empty()) {
                conn.respondError(req.id, "mimeType and desktopId are required");
                return;
            }
            std::string err;
            if (!setDefault(*mt, *id, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }

        if (req.method == "mime.setDefaults" || req.method == "mime.queryDefaults") {
            yyjson_val* arr = (req.params != nullptr && yyjson_is_obj(req.params))
                                  ? yyjson_obj_get(req.params, "mimeTypes")
                                  : nullptr;
            if (arr == nullptr || !yyjson_is_arr(arr)) {
                conn.respondError(req.id, "missing or invalid 'mimeTypes' parameter");
                return;
            }
            std::vector<std::string> mimeTypes;
            size_t idx = 0;
            size_t max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(arr, idx, max, item) {
                if (yyjson_is_str(item)) {
                    mimeTypes.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                }
            }

            if (req.method == "mime.setDefaults") {
                const auto id = ipc::json::getStr(req.params, "desktopId");
                if (!id.has_value() || id->empty()) {
                    conn.respondError(req.id, "desktopId is required");
                    return;
                }
                std::string err;
                if (!setDefaults(mimeTypes, *id, &err)) {
                    conn.respondError(req.id, err);
                    return;
                }
                conn.respondSuccess(req.id);
                return;
            }

            const auto defaultsMap = queryDefaults(mimeTypes);
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* mapObj = doc.newObj();
                for (const auto& [k, v] : defaultsMap) {
                    doc.addStr(mapObj, k.c_str(), v);
                }
                doc.addVal(obj, "defaults", mapObj);
                return obj;
            });
            return;
        }

        if (req.method == "mime.appsForMime") {
            const auto mt = ipc::json::getStr(req.params, "mimeType");
            const std::string canonical = mt.has_value() ? stripMimeParams(*mt) : std::string{};
            if (canonical.empty()) {
                conn.respondError(req.id, "invalid 'mimeType' parameter");
                return;
            }
            const auto ids = appsForMime(canonical);
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "mimeType", canonical);
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& id : ids) {
                    doc.arrAddStr(arr, id);
                }
                doc.addVal(obj, "desktopIds", arr);
                return obj;
            });
            return;
        }

        if (req.method == "mime.handlersForMime") {
            const auto mt = ipc::json::getStr(req.params, "mimeType");
            const std::string canonical = mt.has_value() ? stripMimeParams(*mt) : std::string{};
            if (canonical.empty()) {
                conn.respondError(req.id, "invalid 'mimeType' parameter");
                return;
            }
            const auto apps = handlersForMime(canonical);
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "mimeType", canonical);
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& app : apps) {
                    yyjson_mut_val* entry = doc.newObj();
                    doc.addStr(entry, "id", app.id);
                    doc.addStr(entry, "name", app.name);
                    if (!app.icon.empty()) {
                        doc.addStr(entry, "icon", app.icon);
                    }
                    doc.arrAddVal(arr, entry);
                }
                doc.addVal(obj, "apps", arr);
                return obj;
            });
            return;
        }

        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::mime
