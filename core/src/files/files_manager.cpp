#include "files/files_manager.hpp"

#include <QDateTime>
#include <QMimeDatabase>
#include <QStandardPaths>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace dms::files {

namespace {

std::string defaultTrashRoot() {
    const char* data = std::getenv("XDG_DATA_HOME");
    std::string base = (data != nullptr && data[0] != '\0') ? data : "";
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        base = (home != nullptr && home[0] != '\0') ? (std::string(home) + "/.local/share") : "/tmp";
    }
    return base + "/Trash";
}

std::string toLowerCopy(std::string_view sv) {
    std::string s(sv);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool wildcardMatch(std::string_view pattern, std::string_view text) noexcept {
    size_t p = 0, t = 0, star = std::string_view::npos, match = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            match = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++match;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

bool matchesFilters(const FileEntry& e, const std::vector<std::string>& filters) {
    if (e.isDir || filters.empty()) {
        return true;
    }
    const std::string lowName = toLowerCopy(e.name);
    for (const auto& f : filters) {
        if (f == "*" || f == "*.*") {
            return true;
        }
        if (wildcardMatch(toLowerCopy(f), lowName)) {
            return true;
        }
    }
    return false;
}

std::string errnoCodeString(int err) {
    switch (err) {
        case ENOENT:
            return "ENOENT";
        case EACCES:
        case EPERM:
            return "EACCES";
        case EEXIST:
            return "EEXIST";
        case ENOTDIR:
            return "ENOTDIR";
        default:
            return "EIO";
    }
}

ListOptions parseOptions(yyjson_val* params) {
    ListOptions opts;
    if (params == nullptr || !yyjson_is_obj(params)) {
        return opts;
    }
    opts.includeHidden = ipc::json::getBool(params, "includeHidden").value_or(false);
    if (auto s = ipc::json::getStr(params, "sort")) {
        opts.sortKey.assign(*s);
    }
    opts.sortDesc = ipc::json::getBool(params, "desc").value_or(false);
    opts.dirsFirst = ipc::json::getBool(params, "dirsFirst").value_or(true);
    if (auto l = ipc::json::getInt(params, "limit"); l && *l > 0) {
        opts.limit = static_cast<int>(*l);
    }
    if (auto cur = ipc::json::getStr(params, "cursor"); cur && !cur->empty()) {
        opts.offset = std::max(0, std::atoi(std::string(*cur).c_str()));
    }
    if (yyjson_val* arr = yyjson_obj_get(params, "filters"); arr && yyjson_is_arr(arr)) {
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(arr, idx, max, item) {
            if (yyjson_is_str(item)) {
                opts.filters.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
            }
        }
    }
    return opts;
}

}  // namespace

FilesManager::FilesManager(std::string trashRoot, QObject* parent)
    : QObject(parent),
      trashRoot_(trashRoot.empty() ? defaultTrashRoot() : std::move(trashRoot)) {
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, &FilesManager::onDirectoryChanged);
}

std::vector<UserDir> FilesManager::userDirs() const {
    std::vector<UserDir> out;
    auto add = [&](std::string key, QStandardPaths::StandardLocation loc, std::string icon) {
        const QString p = QStandardPaths::writableLocation(loc);
        if (p.isEmpty()) {
            return;
        }
        const std::string pStr = p.toStdString();
        out.push_back(UserDir{
            .key = std::move(key),
            .name = fs::path(pStr).filename().string(),
            .path = pStr,
            .iconName = std::move(icon),
        });
    };
    add("home", QStandardPaths::HomeLocation, "user-home");
    add("documents", QStandardPaths::DocumentsLocation, "folder-documents");
    add("download", QStandardPaths::DownloadLocation, "folder-download");
    add("music", QStandardPaths::MusicLocation, "folder-music");
    add("pictures", QStandardPaths::PicturesLocation, "folder-pictures");
    add("videos", QStandardPaths::MoviesLocation, "folder-videos");
    return out;
}

bool FilesManager::statPath(
    const std::string& path, FileEntry& out, std::string* codeOut, std::string* errOut) const {
    std::error_code ec;
    const fs::path fp(path);
    const fs::file_status st = fs::status(fp, ec);
    if (ec || !fs::exists(st)) {
        if (codeOut != nullptr) {
            *codeOut = ec ? errnoCodeString(ec.value()) : "ENOENT";
        }
        if (errOut != nullptr) {
            *errOut = "no such file: " + path;
        }
        return false;
    }

    out.path = path;
    out.name = (path == "/") ? "/" : fp.filename().string();
    out.isDir = fs::is_directory(st);
    out.hidden = !out.name.empty() && out.name.front() == '.';
    out.size = out.isDir ? 0 : static_cast<int64_t>(fs::file_size(fp, ec));

    const auto ftime = fs::last_write_time(fp, ec);
    if (!ec) {
        const auto sctp = std::chrono::time_point_cast<std::chrono::milliseconds>(
            ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
        out.mtimeMs = sctp.time_since_epoch().count();
    }

    if (out.isDir) {
        out.mime = "inode/directory";
        out.iconName = "folder";
    } else {
        std::string ext = fp.extension().string();
        if (!ext.empty() && ext.front() == '.') {
            ext.erase(ext.begin());
        }
        out.extension = toLowerCopy(ext);
        QMimeDatabase db;
        const QMimeType mt = db.mimeTypeForFile(QString::fromStdString(path), QMimeDatabase::MatchExtension);
        out.mime = mt.isValid() ? mt.name().toStdString() : "application/octet-stream";
        out.iconName = mt.isValid() ? mt.iconName().toStdString() : "text-x-generic";
    }
    return true;
}

std::vector<FileEntry> FilesManager::listDir(
    const std::string& path, const ListOptions& opts, std::string* codeOut, std::string* errOut) const {
    std::vector<FileEntry> out;
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        if (codeOut != nullptr) {
            *codeOut = "ENOENT";
        }
        if (errOut != nullptr) {
            *errOut = "not found: " + path;
        }
        return out;
    }
    if (!fs::is_directory(path, ec)) {
        if (codeOut != nullptr) {
            *codeOut = "ENOTDIR";
        }
        if (errOut != nullptr) {
            *errOut = "not a directory: " + path;
        }
        return out;
    }

    for (const auto& dirEntry : fs::directory_iterator(path, fs::directory_options::skip_permission_denied, ec)) {
        FileEntry fe;
        if (!statPath(dirEntry.path().string(), fe)) {
            continue;
        }
        if (!opts.includeHidden && fe.hidden) {
            continue;
        }
        if (!matchesFilters(fe, opts.filters)) {
            continue;
        }
        out.push_back(std::move(fe));
    }

    std::sort(out.begin(), out.end(), [&](const FileEntry& a, const FileEntry& b) {
        if (opts.dirsFirst && a.isDir != b.isDir) {
            return a.isDir > b.isDir;
        }
        int cmp = 0;
        if (opts.sortKey == "size") {
            cmp = (a.size < b.size) ? -1 : ((a.size > b.size) ? 1 : 0);
        } else if (opts.sortKey == "mtime") {
            cmp = (a.mtimeMs < b.mtimeMs) ? -1 : ((a.mtimeMs > b.mtimeMs) ? 1 : 0);
        } else if (opts.sortKey == "type") {
            cmp = a.extension.compare(b.extension);
        }
        if (cmp == 0) {
            cmp = toLowerCopy(a.name).compare(toLowerCopy(b.name));
        }
        return opts.sortDesc ? (cmp > 0) : (cmp < 0);
    });
    return out;
}

bool FilesManager::makeDir(const std::string& path, std::string* codeOut, std::string* errOut) {
    std::error_code ec;
    if (fs::exists(path, ec)) {
        if (codeOut != nullptr) {
            *codeOut = "EEXIST";
        }
        if (errOut != nullptr) {
            *errOut = "already exists: " + path;
        }
        return false;
    }
    if (!fs::create_directory(path, ec)) {
        if (codeOut != nullptr) {
            *codeOut = errnoCodeString(ec.value());
        }
        if (errOut != nullptr) {
            *errOut = ec.message();
        }
        return false;
    }
    return true;
}

bool FilesManager::renamePath(
    const std::string& path, const std::string& newName, std::string* codeOut, std::string* errOut) {
    if (newName.empty() || newName.find('/') != std::string::npos) {
        if (codeOut != nullptr) {
            *codeOut = "EINVAL";
        }
        if (errOut != nullptr) {
            *errOut = "invalid name";
        }
        return false;
    }
    const fs::path src(path);
    const fs::path dst = src.parent_path() / newName;
    std::error_code ec;
    fs::rename(src, dst, ec);
    if (ec) {
        if (codeOut != nullptr) {
            *codeOut = errnoCodeString(ec.value());
        }
        if (errOut != nullptr) {
            *errOut = ec.message();
        }
        return false;
    }
    return true;
}

bool FilesManager::trashPaths(
    const std::vector<std::string>& paths, std::string* codeOut, std::string* errOut) {
    std::error_code ec;
    const fs::path filesDir = fs::path(trashRoot_) / "files";
    const fs::path infoDir = fs::path(trashRoot_) / "info";
    fs::create_directories(filesDir, ec);
    fs::create_directories(infoDir, ec);
    if (ec) {
        if (codeOut != nullptr) {
            *codeOut = errnoCodeString(ec.value());
        }
        if (errOut != nullptr) {
            *errOut = ec.message();
        }
        return false;
    }

    const std::string stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss")).toStdString();
    for (const auto& rawPath : paths) {
        const fs::path src(rawPath);
        if (!fs::exists(src, ec)) {
            if (codeOut != nullptr) {
                *codeOut = "ENOENT";
            }
            if (errOut != nullptr) {
                *errOut = "no such file: " + rawPath;
            }
            return false;
        }
        std::string base = src.filename().string();
        std::string candidate = base;
        int suffix = 1;
        while (fs::exists(filesDir / candidate, ec)) {
            candidate = base + "." + std::to_string(suffix++);
        }
        {
            std::ofstream infoOut(infoDir / (candidate + ".trashinfo"));
            infoOut << "[Trash Info]\nPath=" << rawPath << "\nDeletionDate=" << stamp << "\n";
        }
        fs::rename(src, filesDir / candidate, ec);
        if (ec) {
            fs::remove(infoDir / (candidate + ".trashinfo"), ec);
            if (codeOut != nullptr) {
                *codeOut = errnoCodeString(ec.value());
            }
            if (errOut != nullptr) {
                *errOut = ec.message();
            }
            return false;
        }
    }
    return true;
}

void FilesManager::onDirectoryChanged(const QString& dirPath) {
    if (ipcServer_ == nullptr) {
        return;
    }
    const std::string target = dirPath.toStdString();
    for (auto& [wid, w] : watches_) {
        if (w.path != target) {
            continue;
        }
        const auto after = listDir(w.path, w.opts);
        std::vector<std::string> names;
        names.reserve(after.size());
        for (const auto& e : after) {
            names.push_back(e.name);
        }
        std::vector<std::string> removed;
        for (const auto& prev : w.lastNames) {
            if (std::find(names.begin(), names.end(), prev) == names.end()) {
                removed.push_back(prev);
            }
        }
        std::vector<FileEntry> added;
        std::vector<int> addedAt;
        for (size_t i = 0; i < after.size(); ++i) {
            if (std::find(w.lastNames.begin(), w.lastNames.end(), after[i].name) == w.lastNames.end()) {
                added.push_back(after[i]);
                addedAt.push_back(static_cast<int>(i));
            }
        }
        w.lastNames = std::move(names);
        if (removed.empty() && added.empty()) {
            continue;
        }
        ++w.seq;
        ipcServer_->publishEvent("files", [&](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addStr(obj, "watchId", wid);
            doc.addStaticStr(obj, "kind", "batch");
            doc.addUInt(obj, "seq", w.seq);
            yyjson_mut_val* remArr = doc.newArr();
            for (const auto& r : removed) {
                doc.arrAddStr(remArr, r);
            }
            doc.addVal(obj, "removed", remArr);
            yyjson_mut_val* addArr = doc.newArr();
            for (const auto& a : added) {
                yyjson_mut_val* item = doc.newObj();
                serializeEntry(doc, item, a);
                doc.arrAddVal(addArr, item);
            }
            doc.addVal(obj, "added", addArr);
            yyjson_mut_val* idxArr = doc.newArr();
            for (int idx : addedAt) {
                yyjson_mut_arr_add_sint(doc.raw(), idxArr, idx);
            }
            doc.addVal(obj, "addedAt", idxArr);
            return obj;
        });
    }
}

void FilesManager::serializeEntry(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const FileEntry& e) {
    doc.addStr(obj, "name", e.name);
    doc.addStr(obj, "path", e.path);
    doc.addBool(obj, "isDir", e.isDir);
    doc.addInt(obj, "size", e.size);
    doc.addInt(obj, "mtimeMs", e.mtimeMs);
    doc.addBool(obj, "hidden", e.hidden);
    doc.addBool(obj, "isExecutable", e.isExecutable);
    doc.addStr(obj, "extension", e.extension);
    doc.addStr(obj, "mime", e.mime);
    doc.addStr(obj, "iconName", e.iconName);
}

void FilesManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("files");

    server.router().handlePrefix("files.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "files.userDirs") {
            const auto dirs = userDirs();
            conn.respondWith(req.id, [&dirs](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& d : dirs) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addStr(item, "key", d.key);
                    doc.addStr(item, "name", d.name);
                    doc.addStr(item, "path", d.path);
                    doc.addStr(item, "iconName", d.iconName);
                    doc.arrAddVal(arr, item);
                }
                doc.addVal(obj, "dirs", arr);
                return obj;
            });
            return;
        }
        if (req.method == "files.stat") {
            const auto p = ipc::json::getStr(req.params, "path");
            if (!p.has_value() || p->empty()) {
                conn.respondError(req.id, "path is required");
                return;
            }
            FileEntry entry;
            std::string code, err;
            if (!statPath(std::string(*p), entry, &code, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&entry](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* eo = doc.newObj();
                serializeEntry(doc, eo, entry);
                doc.addVal(obj, "entry", eo);
                return obj;
            });
            return;
        }
        if (req.method == "files.count") {
            yyjson_val* arr = req.params ? yyjson_obj_get(req.params, "paths") : nullptr;
            const bool includeHidden = ipc::json::getBool(req.params, "includeHidden").value_or(false);
            if (arr == nullptr || !yyjson_is_arr(arr)) {
                conn.respondError(req.id, "paths is required");
                return;
            }
            ListOptions opts;
            opts.includeHidden = includeHidden;
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* counts = doc.newObj();
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(arr, idx, max, item) {
                    if (!yyjson_is_str(item)) {
                        continue;
                    }
                    const std::string p(yyjson_get_str(item), yyjson_get_len(item));
                    const auto entries = listDir(p, opts);
                    yyjson_mut_val* cObj = doc.newObj();
                    doc.addInt(cObj, "count", static_cast<int64_t>(entries.size()));
                    doc.addBool(cObj, "capped", false);
                    yyjson_mut_obj_add(
                        counts, yyjson_mut_strncpy(doc.raw(), p.data(), p.size()), cObj);
                }
                doc.addVal(obj, "counts", counts);
                return obj;
            });
            return;
        }
        if (req.method == "files.watch") {
            const auto p = ipc::json::getStr(req.params, "path");
            if (!p.has_value() || p->empty()) {
                conn.respondError(req.id, "path is required");
                return;
            }
            const ListOptions opts = parseOptions(req.params);
            std::string code, err;
            const auto all = listDir(std::string(*p), opts, &code, &err);
            if (!err.empty()) {
                conn.respondError(req.id, err);
                return;
            }
            WatchState ws;
            ws.id = "w" + std::to_string(nextWatchId_++);
            ws.path.assign(*p);
            ws.opts = opts;
            for (const auto& e : all) {
                ws.lastNames.push_back(e.name);
            }
            watcher_.addPath(QString::fromStdString(ws.path));
            const std::string wid = ws.id;
            watches_.emplace(wid, std::move(ws));

            const int end = std::min<int>(opts.limit, static_cast<int>(all.size()));
            const std::string nextCur = (end < static_cast<int>(all.size())) ? std::to_string(end) : std::string{};
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "path", *p);
                doc.addStr(obj, "watchId", wid);
                doc.addStr(obj, "topic", "files:" + wid);
                doc.addUInt(obj, "seq", 0);
                yyjson_mut_val* arr = doc.newArr();
                for (int i = 0; i < end; ++i) {
                    yyjson_mut_val* eo = doc.newObj();
                    serializeEntry(doc, eo, all[static_cast<size_t>(i)]);
                    doc.arrAddVal(arr, eo);
                }
                doc.addVal(obj, "entries", arr);
                doc.addInt(obj, "total", static_cast<int64_t>(all.size()));
                doc.addStr(obj, "cursor", nextCur);
                doc.addBool(obj, "watching", true);
                doc.addBool(obj, "pollOnFocus", false);
                return obj;
            });
            return;
        }
        if (req.method == "files.list") {
            const auto wid = ipc::json::getStr(req.params, "watchId");
            if (!wid.has_value()) {
                conn.respondError(req.id, "watchId is required");
                return;
            }
            auto it = watches_.find(std::string(*wid));
            if (it == watches_.end()) {
                conn.respondError(req.id, "unknown watch");
                return;
            }
            const ListOptions opts = parseOptions(req.params);
            it->second.opts = opts;
            const auto all = listDir(it->second.path, opts);
            const int start = std::min<int>(opts.offset, static_cast<int>(all.size()));
            const int end = std::min<int>(start + opts.limit, static_cast<int>(all.size()));
            const std::string nextCur = (end < static_cast<int>(all.size())) ? std::to_string(end) : std::string{};
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "path", it->second.path);
                doc.addStr(obj, "watchId", it->second.id);
                doc.addUInt(obj, "seq", it->second.seq);
                yyjson_mut_val* arr = doc.newArr();
                for (int i = start; i < end; ++i) {
                    yyjson_mut_val* eo = doc.newObj();
                    serializeEntry(doc, eo, all[static_cast<size_t>(i)]);
                    doc.arrAddVal(arr, eo);
                }
                doc.addVal(obj, "entries", arr);
                doc.addInt(obj, "total", static_cast<int64_t>(all.size()));
                doc.addStr(obj, "cursor", nextCur);
                return obj;
            });
            return;
        }
        if (req.method == "files.unwatch") {
            if (auto wid = ipc::json::getStr(req.params, "watchId")) {
                watches_.erase(std::string(*wid));
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "files.mkdir") {
            const auto p = ipc::json::getStr(req.params, "path");
            if (!p.has_value()) {
                conn.respondError(req.id, "path is required");
                return;
            }
            std::string code, err;
            if (!makeDir(std::string(*p), &code, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "files.rename") {
            const auto p = ipc::json::getStr(req.params, "path");
            const auto name = ipc::json::getStr(req.params, "name");
            if (!p.has_value() || !name.has_value()) {
                conn.respondError(req.id, "path and name are required");
                return;
            }
            std::string code, err;
            if (!renamePath(std::string(*p), std::string(*name), &code, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "files.trash") {
            yyjson_val* arr = req.params ? yyjson_obj_get(req.params, "paths") : nullptr;
            if (arr == nullptr || !yyjson_is_arr(arr)) {
                conn.respondError(req.id, "paths is required");
                return;
            }
            std::vector<std::string> paths;
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(arr, idx, max, item) {
                if (yyjson_is_str(item)) {
                    paths.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                }
            }
            std::string code, err;
            if (!trashPaths(paths, &code, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "files.thumbnail") {
            conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addVal(obj, "results", doc.newArr());
                return obj;
            });
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::files
