#pragma once

#include "ipc/ipc_server.hpp"

#include <QFileSystemWatcher>
#include <QObject>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace dms::files {

struct UserDir {
    std::string key;
    std::string name;
    std::string path;
    std::string iconName;
};

struct FileEntry {
    std::string name;
    std::string path;
    bool isDir = false;
    int64_t size = 0;
    int64_t mtimeMs = 0;
    bool hidden = false;
    bool isExecutable = false;
    std::string extension;
    std::string mime;
    std::string iconName;
};

struct ListOptions {
    bool includeHidden = false;
    std::vector<std::string> filters;
    std::string sortKey = "name";
    bool sortDesc = false;
    bool dirsFirst = true;
    int limit = 2000;
    int offset = 0;
};

/// Native C++ filesystem browser/watcher + XDG user-dirs + freedesktop Trash service.
class FilesManager : public QObject {
    Q_OBJECT

public:
    explicit FilesManager(std::string trashRoot = {}, QObject* parent = nullptr);

    [[nodiscard]] std::vector<UserDir> userDirs() const;
    [[nodiscard]] bool statPath(const std::string& path, FileEntry& out, std::string* codeOut = nullptr, std::string* errOut = nullptr) const;
    [[nodiscard]] std::vector<FileEntry> listDir(
        const std::string& path, const ListOptions& opts, std::string* codeOut = nullptr, std::string* errOut = nullptr) const;

    bool makeDir(const std::string& path, std::string* codeOut = nullptr, std::string* errOut = nullptr);
    bool renamePath(const std::string& path, const std::string& newName, std::string* codeOut = nullptr, std::string* errOut = nullptr);
    bool trashPaths(const std::vector<std::string>& paths, std::string* codeOut = nullptr, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);
    static void serializeEntry(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const FileEntry& e);

private slots:
    void onDirectoryChanged(const QString& dirPath);

private:
    struct WatchState {
        std::string id;
        std::string path;
        ListOptions opts;
        uint64_t seq = 0;
        std::vector<std::string> lastNames;
    };

    std::string trashRoot_;
    QFileSystemWatcher watcher_;
    uint64_t nextWatchId_ = 1;
    std::unordered_map<std::string, WatchState> watches_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::files
