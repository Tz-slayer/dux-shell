#include "plugins/registry_manager.hpp"

#include <QProcess>
#include <QSaveFile>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace dms::plugins {

namespace {

std::string resolveConfigHome() {
    if (const char* p = std::getenv("XDG_CONFIG_HOME"); p != nullptr && p[0] != '\0') {
        return p;
    }
    if (const char* h = std::getenv("HOME"); h != nullptr && h[0] != '\0') {
        return std::string(h) + "/.config";
    }
    return "/tmp";
}

std::string resolveCacheHome() {
    if (const char* p = std::getenv("XDG_CACHE_HOME"); p != nullptr && p[0] != '\0') {
        return p;
    }
    if (const char* h = std::getenv("HOME"); h != nullptr && h[0] != '\0') {
        return std::string(h) + "/.cache";
    }
    return "/tmp";
}

std::string readFileStr(const fs::path& p) {
    std::ifstream in(p);
    if (!in.is_open()) {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string toLowerCopy(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

void serializePlugin(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const PluginMeta& p) {
    doc.addStr(obj, "id", p.id);
    doc.addStr(obj, "name", p.name);
    doc.addStr(obj, "version", p.version);
    doc.addStr(obj, "author", p.author);
    doc.addStr(obj, "description", p.description);
    if (!p.repo.empty()) {
        doc.addStr(obj, "repo", p.repo);
    }
    yyjson_mut_val* caps = doc.newArr();
    for (const auto& c : p.capabilities) {
        doc.arrAddStr(caps, c);
    }
    doc.addVal(obj, "capabilities", caps);
    doc.addBool(obj, "installed", p.installed);
    doc.addBool(obj, "systemInstalled", p.systemInstalled);
    doc.addBool(obj, "hasUpdate", p.hasUpdate);
}

void serializeTheme(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ThemeMeta& t) {
    doc.addStr(obj, "id", t.id);
    doc.addStr(obj, "name", t.name);
    doc.addStr(obj, "version", t.version);
    doc.addStr(obj, "author", t.author);
    doc.addStr(obj, "description", t.description);
    doc.addBool(obj, "installed", t.installed);
}

}  // namespace

RegistryManager::RegistryManager(
    std::string configHome, std::string cacheHome, std::string systemPluginsDir, QObject* parent)
    : QObject(parent),
      configHome_(configHome.empty() ? resolveConfigHome() : std::move(configHome)),
      cacheHome_(cacheHome.empty() ? resolveCacheHome() : std::move(cacheHome)),
      systemPluginsDir_(std::move(systemPluginsDir)) {}

bool RegistryManager::isSafeId(std::string_view id) noexcept {
    if (id.empty() || id == "." || id == "..") {
        return false;
    }
    return id.find('/') == std::string_view::npos && id.find('\\') == std::string_view::npos;
}

std::string RegistryManager::normalizeScreenshotUrl(std::string_view url) {
    std::string out(url);
    constexpr std::string_view kGhPrefix = "https://github.com/";
    if (!out.starts_with(kGhPrefix)) {
        return out;
    }
    std::string_view rest = std::string_view(out).substr(kGhPrefix.size());
    const size_t s1 = rest.find('/');
    const size_t s2 = (s1 == std::string_view::npos) ? s1 : rest.find('/', s1 + 1);
    if (s2 == std::string_view::npos) {
        return out;
    }
    std::string_view tail = rest.substr(s2);
    if (tail.starts_with("/blob/")) {
        return "https://raw.githubusercontent.com/" + std::string(rest.substr(0, s2)) + "/" +
               std::string(tail.substr(6));
    }
    if (tail.starts_with("/raw/")) {
        return "https://raw.githubusercontent.com/" + std::string(rest.substr(0, s2)) + "/" +
               std::string(tail.substr(5));
    }
    return out;
}

std::string RegistryManager::registriesJsonPath() const {
    return configHome_ + "/dms/registries.json";
}

std::string RegistryManager::userPluginsDir() const {
    return configHome_ + "/DankMaterialShell/plugins";
}

std::string RegistryManager::userThemesDir() const {
    return configHome_ + "/DankMaterialShell/themes";
}

std::string RegistryManager::cacheRegistryDir() const {
    return cacheHome_ + "/dms/registries";
}

std::vector<RegistrySource> RegistryManager::listRegistries() const {
    std::vector<RegistrySource> list;
    const std::string raw = readFileStr(registriesJsonPath());
    if (!raw.empty()) {
        auto doc = ipc::JsonDoc::parse(raw);
        if (doc.valid() && yyjson_is_arr(doc.root())) {
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(doc.root(), idx, max, item) {
                auto name = ipc::json::getStr(item, "name");
                auto url = ipc::json::getStr(item, "url");
                if (name && url) {
                    list.push_back(RegistrySource{
                        .name = std::string(*name),
                        .url = std::string(*url),
                        .official = ipc::json::getBool(item, "official").value_or(false),
                    });
                }
            }
        }
    }
    return list;
}

bool RegistryManager::saveRegistries(const std::vector<RegistrySource>& list, std::string* errOut) const {
    std::error_code ec;
    fs::create_directories(fs::path(registriesJsonPath()).parent_path(), ec);
    ipc::JsonMutDoc doc;
    yyjson_mut_val* arr = yyjson_mut_arr(doc.raw());
    yyjson_mut_doc_set_root(doc.raw(), arr);
    for (const auto& r : list) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "name", r.name);
        doc.addStr(item, "url", r.url);
        doc.addBool(item, "official", r.official);
        doc.arrAddVal(arr, item);
    }
    QSaveFile save(QString::fromStdString(registriesJsonPath()));
    if (!save.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (errOut != nullptr) {
            *errOut = "failed to write registries.json";
        }
        return false;
    }
    const std::string out = doc.toNdjson();
    save.write(out.data(), static_cast<qint64>(out.size()));
    if (!save.commit()) {
        if (errOut != nullptr) {
            *errOut = "failed to commit registries.json";
        }
        return false;
    }
    return true;
}

bool RegistryManager::addRegistry(const std::string& name, const std::string& url, std::string* errOut) {
    if (name.empty() || url.empty()) {
        if (errOut != nullptr) {
            *errOut = "name and url are required";
        }
        return false;
    }
    auto list = listRegistries();
    for (const auto& r : list) {
        if (r.name == name) {
            if (errOut != nullptr) {
                *errOut = "registry already exists: " + name;
            }
            return false;
        }
    }
    list.push_back(RegistrySource{.name = name, .url = url, .official = false});
    return saveRegistries(list, errOut);
}

bool RegistryManager::removeRegistry(const std::string& name, std::string* errOut) {
    auto list = listRegistries();
    const size_t before = list.size();
    list.erase(
        std::remove_if(list.begin(), list.end(), [&](const RegistrySource& r) { return r.name == name && !r.official; }),
        list.end());
    if (list.size() == before) {
        if (errOut != nullptr) {
            *errOut = "registry not found or protected: " + name;
        }
        return false;
    }
    return saveRegistries(list, errOut);
}

std::vector<PluginMeta> RegistryManager::scanPluginsInDir(const std::string& dir, bool isSystem) const {
    std::vector<PluginMeta> out;
    std::error_code ec;
    if (!fs::exists(dir, ec)) {
        return out;
    }
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec || !entry.is_directory(ec)) {
            continue;
        }
        const std::string id = entry.path().filename().string();
        if (!isSafeId(id)) {
            continue;
        }
        std::string raw = readFileStr(entry.path() / "manifest.json");
        if (raw.empty()) {
            raw = readFileStr(entry.path() / "plugin.json");
        }
        if (raw.empty()) {
            continue;
        }
        auto doc = ipc::JsonDoc::parse(raw);
        if (!doc.valid() || !yyjson_is_obj(doc.root())) {
            continue;
        }
        PluginMeta pm;
        pm.id = std::string(ipc::json::getStr(doc.root(), "id").value_or(id));
        pm.name = std::string(ipc::json::getStr(doc.root(), "name").value_or(id));
        pm.version = std::string(ipc::json::getStr(doc.root(), "version").value_or(""));
        pm.author = std::string(ipc::json::getStr(doc.root(), "author").value_or(""));
        pm.description = std::string(ipc::json::getStr(doc.root(), "description").value_or(""));
        pm.repo = std::string(ipc::json::getStr(doc.root(), "repo").value_or(""));
        pm.installed = true;
        pm.systemInstalled = isSystem;
        if (yyjson_val* caps = yyjson_obj_get(doc.root(), "capabilities"); caps && yyjson_is_arr(caps)) {
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(caps, idx, max, item) {
                if (yyjson_is_str(item)) {
                    pm.capabilities.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                }
            }
        }
        out.push_back(std::move(pm));
    }
    return out;
}

std::vector<PluginMeta> RegistryManager::listInstalledPlugins() const {
    std::vector<PluginMeta> out = scanPluginsInDir(userPluginsDir(), false);
    std::unordered_set<std::string> seen;
    for (const auto& p : out) {
        seen.insert(p.id);
    }
    for (auto& sp : scanPluginsInDir(systemPluginsDir_, true)) {
        if (seen.insert(sp.id).second) {
            out.push_back(std::move(sp));
        }
    }
    std::sort(out.begin(), out.end(), [](const PluginMeta& a, const PluginMeta& b) { return a.name < b.name; });
    return out;
}

std::vector<PluginMeta> RegistryManager::listAvailablePlugins() const {
    std::vector<PluginMeta> out = listInstalledPlugins();
    std::unordered_set<std::string> seen;
    for (const auto& p : out) {
        seen.insert(p.id);
    }
    std::error_code ec;
    const fs::path regCache(cacheRegistryDir());
    if (fs::exists(regCache, ec)) {
        for (const auto& regEntry : fs::directory_iterator(regCache, ec)) {
            for (auto& p : scanPluginsInDir((regEntry.path() / "plugins").string(), false)) {
                p.installed = seen.count(p.id) > 0;
                if (seen.insert(p.id).second) {
                    out.push_back(std::move(p));
                }
            }
        }
    }
    return out;
}

bool RegistryManager::installPlugin(const std::string& idOrRepo, std::string* errOut) {
    if (idOrRepo.empty()) {
        if (errOut != nullptr) {
            *errOut = "plugin name is required";
        }
        return false;
    }
    if (isSafeId(idOrRepo)) {
        // Check cached registry directory for local plugin copy
        std::error_code ec;
        const fs::path regCache(cacheRegistryDir());
        if (fs::exists(regCache, ec)) {
            for (const auto& regEntry : fs::directory_iterator(regCache, ec)) {
                const fs::path src = regEntry.path() / "plugins" / idOrRepo;
                if (fs::exists(src, ec) && fs::is_directory(src, ec)) {
                    const fs::path dst = fs::path(userPluginsDir()) / idOrRepo;
                    fs::create_directories(dst.parent_path(), ec);
                    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                    if (ec) {
                        if (errOut != nullptr) {
                            *errOut = ec.message();
                        }
                        return false;
                    }
                    return true;
                }
            }
        }
        if (errOut != nullptr) {
            *errOut = "plugin not found in registry cache: " + idOrRepo;
        }
        return false;
    }

    // Git clone URL into userPluginsDir
    const std::string folder = fs::path(idOrRepo).stem().string();
    if (!isSafeId(folder)) {
        if (errOut != nullptr) {
            *errOut = "invalid plugin repo target";
        }
        return false;
    }
    std::error_code ec;
    fs::create_directories(userPluginsDir(), ec);
    const std::string dst = (fs::path(userPluginsDir()) / folder).string();
    QProcess proc;
    proc.start(QStringLiteral("git"),
               {QStringLiteral("clone"), QStringLiteral("--depth=1"),
                QString::fromStdString(idOrRepo), QString::fromStdString(dst)});
    if (!proc.waitForFinished(30000) || proc.exitCode() != 0) {
        if (errOut != nullptr) {
            *errOut = proc.readAllStandardError().toStdString();
        }
        return false;
    }
    return true;
}

bool RegistryManager::uninstallPlugin(const std::string& id, std::string* errOut) {
    if (!isSafeId(id)) {
        if (errOut != nullptr) {
            *errOut = "invalid plugin id";
        }
        return false;
    }
    const fs::path dst = fs::path(userPluginsDir()) / id;
    std::error_code ec;
    if (!fs::exists(dst, ec)) {
        if (errOut != nullptr) {
            *errOut = "plugin not installed: " + id;
        }
        return false;
    }
    fs::remove_all(dst, ec);
    if (ec) {
        if (errOut != nullptr) {
            *errOut = ec.message();
        }
        return false;
    }
    return true;
}

std::vector<ThemeMeta> RegistryManager::scanThemesInDir(const std::string& dir, bool installed) const {
    std::vector<ThemeMeta> out;
    std::error_code ec;
    if (!fs::exists(dir, ec)) {
        return out;
    }
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec || !entry.is_directory(ec)) {
            continue;
        }
        const std::string id = entry.path().filename().string();
        if (!isSafeId(id)) {
            continue;
        }
        const std::string raw = readFileStr(entry.path() / "theme.json");
        if (raw.empty()) {
            continue;
        }
        auto doc = ipc::JsonDoc::parse(raw);
        if (!doc.valid() || !yyjson_is_obj(doc.root())) {
            continue;
        }
        ThemeMeta tm;
        tm.id = std::string(ipc::json::getStr(doc.root(), "id").value_or(id));
        tm.name = std::string(ipc::json::getStr(doc.root(), "name").value_or(id));
        tm.version = std::string(ipc::json::getStr(doc.root(), "version").value_or(""));
        tm.author = std::string(ipc::json::getStr(doc.root(), "author").value_or(""));
        tm.description = std::string(ipc::json::getStr(doc.root(), "description").value_or(""));
        tm.rawJson = raw;
        tm.installed = installed;
        out.push_back(std::move(tm));
    }
    return out;
}

std::vector<ThemeMeta> RegistryManager::listInstalledThemes() const {
    auto out = scanThemesInDir(userThemesDir(), true);
    std::sort(out.begin(), out.end(), [](const ThemeMeta& a, const ThemeMeta& b) { return a.name < b.name; });
    return out;
}

std::vector<ThemeMeta> RegistryManager::listAvailableThemes() const {
    auto out = listInstalledThemes();
    std::unordered_set<std::string> seen;
    for (const auto& t : out) {
        seen.insert(t.id);
    }
    std::error_code ec;
    const fs::path regCache(cacheRegistryDir());
    if (fs::exists(regCache, ec)) {
        for (const auto& regEntry : fs::directory_iterator(regCache, ec)) {
            for (auto& t : scanThemesInDir((regEntry.path() / "themes").string(), false)) {
                if (seen.insert(t.id).second) {
                    out.push_back(std::move(t));
                }
            }
        }
    }
    return out;
}

bool RegistryManager::installTheme(const std::string& id, std::string* errOut) {
    if (!isSafeId(id)) {
        if (errOut != nullptr) {
            *errOut = "invalid theme id";
        }
        return false;
    }
    std::error_code ec;
    const fs::path regCache(cacheRegistryDir());
    if (fs::exists(regCache, ec)) {
        for (const auto& regEntry : fs::directory_iterator(regCache, ec)) {
            const fs::path src = regEntry.path() / "themes" / id;
            if (fs::exists(src, ec) && fs::is_directory(src, ec)) {
                const fs::path dst = fs::path(userThemesDir()) / id;
                if (fs::exists(dst, ec)) {
                    if (errOut != nullptr) {
                        *errOut = "theme already installed: " + id;
                    }
                    return false;
                }
                fs::create_directories(dst.parent_path(), ec);
                fs::copy(src, dst, fs::copy_options::recursive, ec);
                if (ec) {
                    if (errOut != nullptr) {
                        *errOut = ec.message();
                    }
                    return false;
                }
                return true;
            }
        }
    }
    if (errOut != nullptr) {
        *errOut = "theme not found: " + id;
    }
    return false;
}

bool RegistryManager::uninstallTheme(const std::string& id, std::string* errOut) {
    if (!isSafeId(id)) {
        if (errOut != nullptr) {
            *errOut = "invalid theme id";
        }
        return false;
    }
    const fs::path dst = fs::path(userThemesDir()) / id;
    std::error_code ec;
    if (!fs::exists(dst, ec)) {
        if (errOut != nullptr) {
            *errOut = "theme not installed: " + id;
        }
        return false;
    }
    fs::remove_all(dst, ec);
    return !ec;
}

void RegistryManager::registerIpc(ipc::IpcServer& server) {
    server.addCapability("plugins");

    server.router().handlePrefix("registries.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "registries.list") {
            const auto list = listRegistries();
            conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& r : list) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addStr(item, "name", r.name);
                    doc.addStr(item, "url", r.url);
                    doc.addBool(item, "official", r.official);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        std::string err;
        if (req.method == "registries.add") {
            const auto name = ipc::json::getStr(req.params, "name");
            const auto url = ipc::json::getStr(req.params, "url");
            if (!name || !url) {
                conn.respondError(req.id, "name and url are required");
                return;
            }
            if (!addRegistry(std::string(*name), std::string(*url), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "registry added");
            return;
        }
        if (req.method == "registries.remove") {
            const auto name = ipc::json::getStr(req.params, "name");
            if (!name) {
                conn.respondError(req.id, "name is required");
                return;
            }
            if (!removeRegistry(std::string(*name), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "registry removed");
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });

    server.router().handlePrefix("plugins.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "plugins.listInstalled") {
            const auto list = listInstalledPlugins();
            conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& p : list) {
                    yyjson_mut_val* item = doc.newObj();
                    serializePlugin(doc, item, p);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "plugins.list" || req.method == "plugins.search") {
            const std::string q = toLowerCopy(ipc::json::getStr(req.params, "query").value_or(""));
            const auto list = listAvailablePlugins();
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& p : list) {
                    if (!q.empty() && toLowerCopy(p.name).find(q) == std::string::npos &&
                        toLowerCopy(p.description).find(q) == std::string::npos) {
                        continue;
                    }
                    yyjson_mut_val* item = doc.newObj();
                    serializePlugin(doc, item, p);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        const auto name = ipc::json::getStr(req.params, "name");
        if (!name.has_value() || name->empty()) {
            conn.respondError(req.id, "name is required");
            return;
        }
        std::string err;
        if (req.method == "plugins.install" || req.method == "plugins.update") {
            if (!installPlugin(std::string(*name), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "ok");
            return;
        }
        if (req.method == "plugins.uninstall") {
            if (!uninstallPlugin(std::string(*name), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "ok");
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });

    server.router().handlePrefix("themes.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "themes.listInstalled") {
            const auto list = listInstalledThemes();
            conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& t : list) {
                    yyjson_mut_val* item = doc.newObj();
                    serializeTheme(doc, item, t);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "themes.list" || req.method == "themes.search") {
            const std::string q = toLowerCopy(ipc::json::getStr(req.params, "query").value_or(""));
            const auto list = listAvailableThemes();
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& t : list) {
                    if (!q.empty() && toLowerCopy(t.name).find(q) == std::string::npos &&
                        toLowerCopy(t.description).find(q) == std::string::npos) {
                        continue;
                    }
                    yyjson_mut_val* item = doc.newObj();
                    serializeTheme(doc, item, t);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        const auto name = ipc::json::getStr(req.params, "name");
        if (!name.has_value() || name->empty()) {
            conn.respondError(req.id, "name is required");
            return;
        }
        std::string err;
        if (req.method == "themes.install" || req.method == "themes.update") {
            if (!installTheme(std::string(*name), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "ok");
            return;
        }
        if (req.method == "themes.uninstall") {
            if (!uninstallTheme(std::string(*name), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "ok");
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::plugins
