#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QThreadPool>

#include <string>
#include <vector>

namespace dms::plugins {

struct RegistrySource {
    std::string name;
    std::string url;
    bool official = false;
};

struct PluginMeta {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::string repo;
    std::string repoPath;
    std::string app;
    std::string localSource;
    std::string category;
    std::string screenshot;
    std::string requiresDms;
    std::vector<std::string> capabilities;
    bool firstParty = false;
    bool featured = false;
    bool installed = false;
    bool systemInstalled = false;
    bool hasUpdate = false;
};

struct ThemeMeta {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::string rawJson;
    bool installed = false;
};

/// Manages the shared plugin registry and each Dux application’s plugin directory.
class RegistryManager : public QObject {
    Q_OBJECT

public:
    RegistryManager(
        std::string configHome = {},
        std::string cacheHome = {},
        std::string systemPluginsDir = "/etc/xdg/quickshell/dms-plugins",
        QObject* parent = nullptr);

    [[nodiscard]] static bool isSafeId(std::string_view id) noexcept;
    [[nodiscard]] static std::string normalizeScreenshotUrl(std::string_view url);

    [[nodiscard]] std::vector<RegistrySource> listRegistries() const;
    bool addRegistry(const std::string& name, const std::string& url, std::string* errOut = nullptr);
    bool removeRegistry(const std::string& name, std::string* errOut = nullptr);

    [[nodiscard]] std::vector<PluginMeta> listInstalledPlugins() const;
    [[nodiscard]] std::vector<PluginMeta> listAvailablePlugins() const;
    bool installPlugin(const std::string& idOrRepo, std::string* errOut = nullptr, bool* external = nullptr);
    bool uninstallPlugin(const std::string& id, std::string* errOut = nullptr, bool* external = nullptr);

    [[nodiscard]] std::vector<ThemeMeta> listInstalledThemes() const;
    [[nodiscard]] std::vector<ThemeMeta> listAvailableThemes() const;
    bool installTheme(const std::string& id, std::string* errOut = nullptr);
    bool uninstallTheme(const std::string& id, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);

private:
    [[nodiscard]] std::string registriesJsonPath() const;
    [[nodiscard]] std::string userPluginsDir() const;
    [[nodiscard]] std::string userThemesDir() const;
    [[nodiscard]] std::string cacheRegistryDir() const;

    bool saveRegistries(const std::vector<RegistrySource>& list, std::string* errOut) const;
    std::vector<PluginMeta> scanPluginsInDir(
        const std::string& dir, bool isSystem, bool registry = false, std::string_view app = {}) const;
    std::vector<PluginMeta> listRegistryPlugins() const;
    std::vector<ThemeMeta> scanThemesInDir(const std::string& dir, bool installed) const;

    std::string configHome_;
    std::string cacheHome_;
    std::string systemPluginsDir_;
    QThreadPool workers_;
    size_t pendingWork_ = 0;
};

}  // namespace dms::plugins
