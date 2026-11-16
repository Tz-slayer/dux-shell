#pragma once

#include "ipc/ipc_server.hpp"

#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dms::mime {

struct HandlerApp {
    std::string id;
    std::string name;
    std::string icon;

    bool operator==(const HandlerApp& other) const noexcept = default;
};

/// Pure C++ XDG mimeapps.list + .desktop handler manager (zero xdg-mime subprocesses).
class MimeManager {
public:
    MimeManager(std::string configHome = {}, std::vector<std::string> dataDirs = {});

    void invalidateCache();

    [[nodiscard]] static std::string stripMimeParams(std::string_view raw);
    [[nodiscard]] std::string mimeTypeForPath(const std::string& path) const;

    [[nodiscard]] std::string getDefault(std::string_view mimeType);
    [[nodiscard]] std::vector<std::string> appsForMime(std::string_view mimeType);
    [[nodiscard]] std::vector<HandlerApp> handlersForMime(std::string_view mimeType);
    [[nodiscard]] std::unordered_map<std::string, std::string> queryDefaults(
        const std::vector<std::string>& mimeTypes);

    bool setDefault(std::string_view mimeType, std::string_view desktopId, std::string* errOut = nullptr);
    bool setDefaults(
        const std::vector<std::string>& mimeTypes, std::string_view desktopId, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);

private:
    struct DesktopInfo {
        std::string id;
        std::string name;
        std::string icon;
        bool hidden = false;
    };

    void ensureLoadedLocked();
    [[nodiscard]] std::string userMimeappsPath() const;
    void parseMimeappsFileLocked(const std::string& path);
    void parseMimeinfoCacheLocked(const std::string& path);
    void scanDesktopDirLocked(const std::string& dir);

    std::string configHome_;
    std::vector<std::string> dataDirs_;

    std::mutex mu_;
    bool loaded_ = false;
    std::unordered_map<std::string, std::vector<std::string>> defaults_;
    std::unordered_map<std::string, std::vector<std::string>> added_;
    std::unordered_map<std::string, std::vector<std::string>> removed_;
    std::unordered_map<std::string, std::vector<std::string>> cachedAssociations_;
    std::unordered_map<std::string, DesktopInfo> desktopApps_;
};

}  // namespace dms::mime
