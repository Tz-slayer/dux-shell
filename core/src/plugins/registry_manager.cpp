#include "plugins/registry_manager.hpp"

#include <QProcess>
#include <QPointer>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace dms::plugins {

namespace {

constexpr std::string_view kEditApp = "dux-edit";
constexpr std::string_view kOfficialRegistry = "https://github.com/duxlabs-dev/dux-plugin-registry.git";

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
    if (!p.app.empty()) {
        auto* app = doc.newObj();
        doc.addStr(app, "id", p.app);
        doc.addStr(app, "name", "Dux Edit");
        doc.addVal(obj, "app", app);
    }
    if (!p.category.empty()) doc.addStr(obj, "category", p.category);
    if (!p.screenshot.empty()) doc.addStr(obj, "screenshot", p.screenshot);
    if (!p.requiresDms.empty()) doc.addStr(obj, "requires_dms", p.requiresDms);
    yyjson_mut_val* caps = doc.newArr();
    for (const auto& c : p.capabilities) {
        doc.arrAddStr(caps, c);
    }
    doc.addVal(obj, "capabilities", caps);
    doc.addBool(obj, "firstParty", p.firstParty);
    doc.addBool(obj, "featured", p.featured);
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
      systemPluginsDir_(std::move(systemPluginsDir)) {
    workers_.setMaxThreadCount(1);
    workers_.setExpiryTimeout(0);
}

bool RegistryManager::isSafeId(std::string_view id) noexcept {
    if (id.empty() || id == "." || id == "..") {
        return false;
    }
    return id.find('/') == std::string_view::npos && id.find('\\') == std::string_view::npos &&
           std::none_of(id.begin(), id.end(), [](unsigned char c) { return std::iscntrl(c) != 0; });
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
    return configHome_ + "/dms/plugins";
}

std::string RegistryManager::userThemesDir() const {
    return configHome_ + "/DankMaterialShell/themes";
}

std::string RegistryManager::cacheRegistryDir() const {
    return cacheHome_ + "/dms/registries";
}

std::vector<RegistrySource> RegistryManager::listRegistries() const {
    std::vector<RegistrySource> list{{"official", std::string(kOfficialRegistry), true}};
    const std::string raw = readFileStr(registriesJsonPath());
    if (!raw.empty()) {
        auto doc = ipc::JsonDoc::parse(raw);
        if (doc.valid() && yyjson_is_arr(doc.root())) {
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(doc.root(), idx, max, item) {
                auto name = ipc::json::getStr(item, "name");
                auto url = ipc::json::getStr(item, "url");
                if (name && url && isSafeId(*name) && *name != "official") {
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
        if (r.official) continue;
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
    if (!isSafeId(name) || name == "official" || url.empty()) {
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

std::vector<PluginMeta> RegistryManager::scanPluginsInDir(
    const std::string& dir, bool isSystem, bool registry, std::string_view app) const {
    std::vector<PluginMeta> out;
    std::error_code ec;
    for (fs::directory_iterator entry(dir, ec), end; !ec && entry != end; entry.increment(ec)) {
        std::error_code entryError;
        const bool directory = entry->is_directory(entryError);
        const auto path = entry->path();
        std::string raw;
        if (directory) {
            raw = readFileStr(path / "manifest.json");
            if (raw.empty()) raw = readFileStr(path / "plugin.json");
        } else if (registry && path.extension() == ".json" && entry->is_regular_file(entryError)) {
            raw = readFileStr(path);
        }
        if (raw.empty()) continue;
        auto doc = ipc::JsonDoc::parse(raw);
        if (!doc.valid() || !yyjson_is_obj(doc.root())) continue;

        PluginMeta pm;
        const std::string fallbackId = (directory ? path.filename() : path.stem()).string();
        const auto str = [&](const char* key, std::string_view fallback = {}) {
            return std::string(ipc::json::getStr(doc.root(), key).value_or(fallback));
        };
        pm.id = str("id", fallbackId);
        if (pm.id.empty()) pm.id = fallbackId;
        if (!isSafeId(pm.id) || pm.id == ".repos" || pm.id.ends_with(".meta")) continue;
        pm.name = str("name", pm.id);
        pm.version = str("version");
        pm.author = str("author");
        pm.description = str("description");
        pm.repo = str("repo");
        pm.repoPath = str("path");
        pm.firstParty = pm.repo.starts_with("https://github.com/duxlabs-dev/") ||
                        pm.repo.starts_with("https://github.com/AvengeMedia/");
        pm.featured = ipc::json::getBool(doc.root(), "featured").value_or(false);
        pm.category = str("category");
        pm.screenshot = normalizeScreenshotUrl(str("screenshot"));
        pm.requiresDms = str("requires_dms");
        pm.app = app;
        if (registry && directory) pm.localSource = path.string();
        pm.installed = !registry;
        pm.systemInstalled = isSystem;
        if (yyjson_val* caps = yyjson_obj_get(doc.root(), "capabilities"); yyjson_is_arr(caps)) {
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(caps, idx, max, item) {
                if (yyjson_is_str(item)) {
                    const std::string_view capability(yyjson_get_str(item), yyjson_get_len(item));
                    if (capability != kEditApp) pm.capabilities.emplace_back(capability);
                }
            }
        }
        if (!app.empty()) pm.capabilities.emplace_back(app);
        out.push_back(std::move(pm));
    }
    return out;
}

std::vector<PluginMeta> RegistryManager::listRegistryPlugins() const {
    std::vector<PluginMeta> out;
    std::unordered_set<std::string> seen;
    const auto append = [&](std::vector<PluginMeta> plugins) {
        for (auto& plugin : plugins) {
            if (seen.insert(plugin.id).second) out.push_back(std::move(plugin));
        }
    };
    std::error_code ec;
    std::unordered_set<std::string> active;
    const auto load = [&](const fs::path& directory) {
        append(scanPluginsInDir((directory / "plugins").string(), false, true));
        append(scanPluginsInDir((directory / "edit/plugins").string(), false, true, kEditApp));
    };
    for (const auto& source : listRegistries()) {
        active.insert(source.name);
        load(fs::path(cacheRegistryDir()) / source.name);
    }
    for (fs::directory_iterator entry(cacheRegistryDir(), ec), end; !ec && entry != end; entry.increment(ec)) {
        const std::string name = entry->path().filename().string();
        if (!name.starts_with('.') && !active.contains(name)) load(entry->path());
    }
    std::stable_sort(out.begin(), out.end(), [](const PluginMeta& a, const PluginMeta& b) {
        if (a.featured != b.featured) return a.featured;
        return a.firstParty && !b.firstParty;
    });
    return out;
}

std::vector<PluginMeta> RegistryManager::listInstalledPlugins() const {
    std::vector<PluginMeta> out;
    std::unordered_set<std::string> seen;
    const auto append = [&](std::vector<PluginMeta> plugins) {
        for (auto& plugin : plugins) {
            if (seen.insert(plugin.id).second) out.push_back(std::move(plugin));
        }
    };
    append(scanPluginsInDir(userPluginsDir(), false));
    append(scanPluginsInDir(configHome_ + "/DankMaterialShell/plugins", false));
    append(scanPluginsInDir(systemPluginsDir_, true));
    append(scanPluginsInDir(configHome_ + "/dux/edit/plugins", false, false, kEditApp));
    append(scanPluginsInDir("/usr/share/dux/edit/plugins", true, false, kEditApp));
    std::sort(out.begin(), out.end(), [](const PluginMeta& a, const PluginMeta& b) { return a.name < b.name; });
    return out;
}

std::vector<PluginMeta> RegistryManager::listAvailablePlugins() const {
    auto installed = listInstalledPlugins();
    auto registry = listRegistryPlugins();
    for (auto& plugin : registry) {
        const auto existing = std::find_if(installed.begin(), installed.end(), [&](const PluginMeta& p) {
            return p.id == plugin.id && p.app == plugin.app;
        });
        if (existing != installed.end()) {
            plugin.installed = true;
            plugin.systemInstalled = existing->systemInstalled;
            plugin.hasUpdate = !plugin.version.empty() && !existing->version.empty() && plugin.version != existing->version;
            installed.erase(existing);
        }
    }
    for (auto& plugin : installed) {
        if (std::none_of(registry.begin(), registry.end(), [&](const PluginMeta& p) { return p.id == plugin.id; })) {
            registry.push_back(std::move(plugin));
        }
    }
    return registry;
}

namespace {

bool report(std::string* err, const std::string& message) {
    if (err) *err = message;
    return false;
}

bool remoteRepository(const std::string& value) {
    const QUrl url(QString::fromStdString(value), QUrl::StrictMode);
    const auto scheme = url.scheme();
    if ((scheme == QStringLiteral("https") || scheme == QStringLiteral("http") || scheme == QStringLiteral("ssh") ||
         scheme == QStringLiteral("git")) && url.isValid() && !url.host().isEmpty() && url.password().isEmpty()) {
        return true;
    }
    const auto at = value.find('@');
    const auto colon = value.find(':');
    return at != std::string::npos && at > 0 && colon > at && colon != std::string::npos &&
           !value.starts_with('-') && value.find_first_of(" \r\n\t/") > colon;
}

bool runGit(const QStringList& args, std::string* err) {
    QProcess git;
    git.start(QStringLiteral("git"), args);
    if (!git.waitForFinished(20000)) {
        git.kill();
        git.waitForFinished();
        return report(err, "git command did not finish");
    }
    if (git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0) {
        return report(err, "git could not complete the request");
    }
    return true;
}

bool cloneRepository(const std::string& url, const fs::path& dst, std::string* err) {
    if (!remoteRepository(url)) return report(err, "invalid repository URL");
    return runGit({QStringLiteral("clone"), QStringLiteral("--depth=1"), QStringLiteral("--"),
        QString::fromStdString(url), QString::fromStdString(dst.string())}, err);
}

fs::path nestedCheckout(const fs::path& repo, const std::string& relative, std::error_code& ec) {
    const fs::path nested(relative);
    if (nested.is_absolute()) return {};
    const fs::path canonical = fs::canonical(repo / nested, ec);
    if (ec || !fs::is_directory(canonical, ec)) return {};
    const auto resolved = canonical.lexically_relative(repo);
    if (resolved.empty() || *resolved.begin() == "..") return {};
    return canonical;
}

bool publishPlugin(const fs::path& source, const fs::path& destination, const fs::path& backup, std::string* err) {
    std::error_code ec;
    const bool exists = fs::symlink_status(destination, ec).type() != fs::file_type::not_found;
    if (exists) {
        if (ec) return report(err, ec.message());
        fs::rename(destination, backup, ec);
        if (ec) return report(err, ec.message());
    }
    fs::rename(source, destination, ec);
    if (!ec) return true;
    if (exists) {
        std::error_code restoreError;
        fs::rename(backup, destination, restoreError);
        if (restoreError) return report(err, "could not restore previous plugin: " + restoreError.message());
    }
    return report(err, ec.message());
}

void refreshRegistryCaches(const fs::path& cache, const std::vector<RegistrySource>& sources, bool forced) {
    std::error_code ec;
    fs::create_directories(cache, ec);
    if (ec) return;
    const fs::path base = fs::canonical(cache, ec);
    if (ec) return;
    for (const auto& source : sources) {
        if (!RegistryManager::isSafeId(source.name) || !remoteRepository(source.url)) continue;
        const auto repo = base / source.name;
        if (fs::is_symlink(fs::symlink_status(repo, ec))) continue;
        if (fs::is_directory(repo / ".git", ec)) {
            const auto last = fs::last_write_time(repo / ".git" / "FETCH_HEAD", ec);
            using Clock = fs::file_time_type::clock;
            const auto now = Clock::now();
            if (!forced && !ec && now >= last && now - last < std::chrono::minutes(5)) continue;
            if (runGit({QStringLiteral("-C"), QString::fromStdString(repo.string()),
                    QStringLiteral("pull"), QStringLiteral("--ff-only")}, nullptr)) continue;
        } else if (fs::exists(repo, ec)) {
            // Legacy registry directories may contain local plugin files.
            continue;
        }

        QTemporaryDir stage(QString::fromStdString((base / ".dms-registry-XXXXXX").string()));
        if (!stage.isValid()) continue;
        const fs::path scratch(stage.path().toStdString());
        if (cloneRepository(source.url, scratch / "fresh", nullptr)) {
            if (!publishPlugin(scratch / "fresh", repo, scratch / "previous", nullptr)) {
                std::error_code backupError;
                if (fs::exists(scratch / "previous", backupError)) stage.setAutoRemove(false);
            }
        }
    }
}

yyjson_mut_val* serializePlugins(ipc::JsonMutDoc& doc, const std::vector<PluginMeta>& plugins, const std::string& query = {}) {
    auto* result = doc.newArr();
    for (const auto& p : plugins) {
        if (!query.empty() && toLowerCopy(p.name).find(query) == std::string::npos &&
            toLowerCopy(p.description).find(query) == std::string::npos) continue;
        auto* item = doc.newObj();
        serializePlugin(doc, item, p);
        doc.arrAddVal(result, item);
    }
    return result;
}

}  // namespace

bool RegistryManager::installPlugin(const std::string& idOrRepo, std::string* errOut, bool* external) {
    if (idOrRepo.empty()) return report(errOut, "plugin name is required");
    const auto registry = listRegistryPlugins();
    auto found = std::find_if(registry.begin(), registry.end(), [&](const PluginMeta& p) { return p.id == idOrRepo; });
    if (found == registry.end()) {
        found = std::find_if(registry.begin(), registry.end(), [&](const PluginMeta& p) { return p.name == idOrRepo; });
    }
    if (found == registry.end() && !remoteRepository(idOrRepo)) {
        return report(errOut, "plugin not found in registry cache: " + idOrRepo);
    }
    PluginMeta target;
    if (found != registry.end()) {
        target = *found;
    } else {
        target.id = fs::path(idOrRepo).stem().string();
        target.repo = idOrRepo;
    }
    if (!isSafeId(target.id) || target.id == ".repos" || target.id.ends_with(".meta")) {
        return report(errOut, "invalid plugin id");
    }

    const bool isExternal = target.app == kEditApp;
    const fs::path base = isExternal ? configHome_ + "/dux/edit/plugins" : userPluginsDir();
    std::error_code ec;
    fs::create_directories(base, ec);
    if (ec) return report(errOut, ec.message());
    const fs::path realBase = fs::canonical(base, ec);
    if (ec) return report(errOut, ec.message());
    QTemporaryDir stage(QString::fromStdString((realBase / ".dms-install-XXXXXX").string()));
    if (!stage.isValid()) return report(errOut, "failed to stage plugin install");
    const fs::path scratch(stage.path().toStdString());
    const fs::path checkout = scratch / target.id;
    fs::path source = checkout;
    if (!target.localSource.empty()) {
        fs::copy(target.localSource, checkout, fs::copy_options::recursive | fs::copy_options::skip_symlinks, ec);
        if (ec) return report(errOut, ec.message());
    } else {
        if (!cloneRepository(target.repo, checkout, errOut)) return false;
        if (!target.repoPath.empty()) {
            source = nestedCheckout(checkout, target.repoPath, ec);
            if (source.empty()) return report(errOut, "invalid plugin path in repository");
        }
    }
    if (isExternal) {
        std::string raw = readFileStr(source / "plugin.json");
        if (raw.empty()) raw = readFileStr(source / "manifest.json");
        const auto manifest = ipc::JsonDoc::parse(raw);
        if (!manifest.valid() || ipc::json::getStr(manifest.root(), "id") != target.id) {
            return report(errOut, "plugin manifest id does not match the registry");
        }
    }
    if (!publishPlugin(source, realBase / target.id, scratch / "previous", errOut)) {
        std::error_code backupError;
        if (fs::symlink_status(scratch / "previous", backupError).type() != fs::file_type::not_found && !backupError) {
            stage.setAutoRemove(false);
        }
        return false;
    }
    if (external) *external = isExternal;
    return true;
}

bool RegistryManager::uninstallPlugin(const std::string& id, std::string* errOut, bool* external) {
    if (!isSafeId(id) || id == ".repos" || id.ends_with(".meta")) return report(errOut, "invalid plugin id");
    std::error_code ec;
    fs::path path;
    bool isExternal = false;
    for (const char* folder : {"/dms/plugins", "/DankMaterialShell/plugins", "/dux/edit/plugins"}) {
        const fs::path candidate = fs::path(configHome_ + folder) / id;
        const auto status = fs::symlink_status(candidate, ec);
        if (!fs::exists(status)) continue;
        if (!path.empty()) return report(errOut, "plugin id exists in multiple locations: " + id);
        path = candidate;
        isExternal = std::string_view(folder) == "/dux/edit/plugins";
    }
    if (path.empty() || fs::remove_all(path, ec) == 0) return report(errOut, "plugin not installed: " + id);
    if (ec) return report(errOut, ec.message());
    if (external) *external = isExternal;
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

    server.router().handlePrefix("plugins.", [this, &server](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "plugins.listInstalled") {
            const auto list = listInstalledPlugins();
            conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) { return serializePlugins(doc, list); });
            return;
        }
        if (req.method == "plugins.search") {
            const std::string query = toLowerCopy(ipc::json::getStr(req.params, "query").value_or(""));
            const auto list = listAvailablePlugins();
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) { return serializePlugins(doc, list, query); });
            return;
        }
        const bool listing = req.method == "plugins.list";
        const bool uninstall = req.method == "plugins.uninstall";
        if (!listing && !uninstall && req.method != "plugins.install" && req.method != "plugins.update") {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }
        const std::string name(ipc::json::getStr(req.params, "name").value_or(""));
        if (!listing && name.empty()) {
            conn.respondError(req.id, "name is required");
            return;
        }
        if (pendingWork_ >= 32) {
            conn.respondError(req.id, "plugin registry is busy");
            return;
        }
        ++pendingWork_;
        const bool force = ipc::json::getBool(req.params, "refresh").value_or(false);
        workers_.start([this, server = QPointer(&server), id = req.id, connId = conn.connectionId(),
                        listing, uninstall, force, name, config = configHome_, cache = cacheHome_,
                        system = systemPluginsDir_]() {
            RegistryManager worker(config, cache, system);
            std::vector<PluginMeta> plugins;
            std::string error;
            bool external = false;
            if (listing) {
                refreshRegistryCaches(worker.cacheRegistryDir(), worker.listRegistries(), force);
                plugins = worker.listAvailablePlugins();
            } else if (!(uninstall ? worker.uninstallPlugin(name, &error, &external)
                                   : worker.installPlugin(name, &error, &external)) && error.empty()) {
                error = "plugin operation failed";
            }

            QMetaObject::invokeMethod(this, [this, server, id, connId, listing, external,
                                           plugins = std::move(plugins), error = std::move(error)]() {
                --pendingWork_;
                if (!server) return;
                if (!error.empty()) {
                    server->respondAsyncError(connId, id, error);
                    return;
                }
                server->respondAsync(connId, id, [&](ipc::JsonMutDoc& doc) {
                    if (listing) return serializePlugins(doc, plugins);
                    if (!external) return yyjson_mut_str(doc.raw(), "ok");
                    auto* result = doc.newObj();
                    doc.addBool(result, "success", true);
                    doc.addBool(result, "external", true);
                    return result;
                });
            }, Qt::QueuedConnection);
        });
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
