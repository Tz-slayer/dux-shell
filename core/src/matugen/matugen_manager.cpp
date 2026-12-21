#include "matugen/matugen_manager.hpp"

#include "iconfolders/iconfolders.hpp"
#include "matugen/matugen_color.hpp"
#include "matugen/browser_themes.hpp"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <unordered_set>

namespace fs = std::filesystem;

namespace dms::matugen {

namespace {

std::string envOrDefault(const char* name, std::string fallback) {
    const char* v = std::getenv(name);
    return (v != nullptr && v[0] != '\0') ? std::string(v) : std::move(fallback);
}

std::string xdgConfigHome() {
    return envOrDefault("XDG_CONFIG_HOME", envOrDefault("HOME", "/tmp") + "/.config");
}

std::string xdgDataHome() {
    return envOrDefault("XDG_DATA_HOME", envOrDefault("HOME", "/tmp") + "/.local/share");
}

std::string xdgCacheHome() {
    return envOrDefault("XDG_CACHE_HOME", envOrDefault("HOME", "/tmp") + "/.cache");
}

QProcessEnvironment envWithUserBin() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString home = QString::fromStdString(envOrDefault("HOME", "/tmp"));
    const QString localBin = home + QStringLiteral("/.local/bin");
    QString path = env.value(QStringLiteral("PATH"));
    if (!path.split(QLatin1Char(':')).contains(localBin)) {
        path = localBin + (path.isEmpty() ? QString() : QStringLiteral(":") + path);
        env.insert(QStringLiteral("PATH"), path);
    }
    return env;
}

bool commandExists(const char* name) {
    if (name == nullptr || name[0] == '\0') {
        return false;
    }
    if (!QStandardPaths::findExecutable(QString::fromUtf8(name)).isEmpty()) {
        return true;
    }
    const QString localCandidate =
        QString::fromStdString(envOrDefault("HOME", "/tmp") + "/.local/bin/") + QString::fromUtf8(name);
    return QFileInfo(localCandidate).isExecutable();
}

bool anyCommandExists(std::initializer_list<const char*> cmds) {
    for (const char* c : cmds) {
        if (commandExists(c)) {
            return true;
        }
    }
    return false;
}

bool anyFlatpakExists(std::initializer_list<const char*> ids) {
    if (ids.size() == 0) {
        return false;
    }
    const QString userFlatpak = QString::fromStdString(xdgDataHome()) + QStringLiteral("/flatpak/app/");
    const QString sysFlatpak = QStringLiteral("/var/lib/flatpak/app/");
    for (const char* id : ids) {
        const QString qid = QString::fromUtf8(id);
        if (QFileInfo::exists(userFlatpak + qid) || QFileInfo::exists(sysFlatpak + qid)) {
            return true;
        }
    }
    return false;
}

bool configDirExists(std::initializer_list<const char*> names) {
    const std::string base = xdgConfigHome();
    for (const char* n : names) {
        std::error_code ec;
        if (fs::is_directory(fs::path(base) / n, ec)) {
            return true;
        }
    }
    return false;
}

std::string emacsConfigDir() {
    const std::string home = envOrDefault("HOME", "/tmp");
    for (const fs::path& p : {fs::path(home) / ".config" / "emacs", fs::path(home) / ".emacs.d"}) {
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            return p.string();
        }
    }
    return {};
}

bool qtengineActive() {
    const char* a = std::getenv("QT_QPA_PLATFORMTHEME");
    const char* b = std::getenv("QT_QPA_PLATFORMTHEME_QT6");
    return (a != nullptr && std::string_view(a) == "qtengine") ||
           (b != nullptr && std::string_view(b) == "qtengine");
}

struct MatugenVersion {
    bool valid = false;
    bool supportsCOE = false;
    bool isV4 = false;
    bool isV42 = false;
    bool supportsPrefer = false;
    std::string version;
};

MatugenVersion detectMatugenVersion(std::string* errOut = nullptr) {
    static std::mutex mu;
    static MatugenVersion cached;
    std::lock_guard<std::mutex> lock(mu);
    if (cached.valid) {
        return cached;
    }

    QProcess proc;
    proc.setProcessEnvironment(envWithUserBin());
    proc.start(QStringLiteral("matugen"), {QStringLiteral("--version")});
    if (!proc.waitForFinished(5000) || proc.exitCode() != 0) {
        if (errOut) *errOut = "matugen binary not found or failed";
        return {};
    }

    QString out = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    if (out.startsWith(QStringLiteral("matugen "))) {
        out = out.mid(8).trimmed();
    }
    const QStringList parts = out.split(QLatin1Char('.'));
    if (parts.size() < 2) {
        if (errOut) *errOut = "unexpected matugen version output";
        return {};
    }
    bool okMaj = false, okMin = false;
    const int major = parts[0].toInt(&okMaj);
    const int minor = parts[1].split(QLatin1Char('-')).first().toInt(&okMin);
    if (!okMaj || !okMin) {
        if (errOut) *errOut = "failed to parse matugen version";
        return {};
    }

    cached.valid = true;
    cached.supportsCOE = (major > 3) || (major == 3 && minor >= 1);
    cached.isV4 = (major >= 4);
    cached.isV42 = (major > 4) || (major == 4 && minor >= 2);
    cached.supportsPrefer = (major > 4) || (major == 4 && minor >= 1);
    cached.version = out.toStdString();
    return cached;
}

bool isPreferValue(std::string_view mode) {
    return mode == "darkness" || mode == "lightness" || mode == "saturation" || mode == "less-saturation" ||
           mode == "value";
}

QStringList sourceSelectionArgs(std::string_view sourceMode, bool supportsPrefer) {
    if (supportsPrefer && isPreferValue(sourceMode)) {
        return {QStringLiteral("--prefer"), QString::fromUtf8(sourceMode.data(), static_cast<qsizetype>(sourceMode.size()))};
    }
    return {QStringLiteral("--source-color-index"), QStringLiteral("0")};
}

std::string normalizeSeedCacheMode(std::string_view mode) {
    if (mode == "colorful" || isPreferValue(mode)) {
        return std::string(mode);
    }
    return "dominant";
}

bool readFileBytes(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

bool writeFileAtomic(const std::string& path, std::string_view content) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    QSaveFile f(QString::fromStdString(path));
    if (!f.open(QIODevice::WriteOnly)) {
        return false;
    }
    f.write(content.data(), static_cast<qint64>(content.size()));
    return f.commit();
}

// Seed cache matching Go's <stateDir>/matugen-seeds.json (8 LRU entries keyed by path|mode|version).
std::optional<std::string> lookupSeedCache(
    const std::string& stateDir,
    const std::string& imagePath,
    const std::string& sourceMode,
    const std::string& version) {
    std::string raw;
    if (!readFileBytes(stateDir + "/matugen-seeds.json", raw)) {
        return std::nullopt;
    }
    auto doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid()) {
        return std::nullopt;
    }
    yyjson_val* entries = yyjson_obj_get(doc.root(), "entries");
    if (entries == nullptr || !yyjson_is_obj(entries)) {
        return std::nullopt;
    }
    const std::string key = imagePath + "|" + normalizeSeedCacheMode(sourceMode) + "|" + version;
    yyjson_val* ent = yyjson_obj_get(entries, key.c_str());
    if (ent == nullptr || !yyjson_is_obj(ent)) {
        return std::nullopt;
    }
    struct stat st {};
    if (::stat(imagePath.c_str(), &st) != 0) {
        return std::nullopt;
    }
    const int64_t mtimeNs = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec;
    const auto sz = ipc::json::getInt(ent, "size");
    const auto mt = ipc::json::getInt(ent, "modTime");
    const auto seed = ipc::json::getStr(ent, "seed");
    if (!sz.has_value() || !mt.has_value() || !seed.has_value()) {
        return std::nullopt;
    }
    if (*sz != st.st_size || *mt != mtimeNs) {
        return std::nullopt;
    }
    return std::string(*seed);
}

void storeSeedCache(
    const std::string& stateDir,
    const std::string& imagePath,
    const std::string& sourceMode,
    const std::string& version,
    const std::string& seed) {
    struct stat st {};
    if (::stat(imagePath.c_str(), &st) != 0) {
        return;
    }
    const int64_t mtimeNs = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec;
    const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
    const std::string key = imagePath + "|" + normalizeSeedCacheMode(sourceMode) + "|" + version;

    struct CachedEntry {
        std::string key;
        int64_t size = 0;
        int64_t modTime = 0;
        std::string seed;
        int64_t used = 0;
    };
    std::vector<CachedEntry> list;
    std::string raw;
    if (readFileBytes(stateDir + "/matugen-seeds.json", raw)) {
        auto doc = ipc::JsonDoc::parse(raw);
        if (doc.valid()) {
            yyjson_val* entries = yyjson_obj_get(doc.root(), "entries");
            if (entries != nullptr && yyjson_is_obj(entries)) {
                size_t idx, max;
                yyjson_val *k, *v;
                yyjson_obj_foreach(entries, idx, max, k, v) {
                    const std::string ek(yyjson_get_str(k), yyjson_get_len(k));
                    if (ek == key) continue;
                    CachedEntry ce;
                    ce.key = ek;
                    ce.size = ipc::json::getInt(v, "size").value_or(0);
                    ce.modTime = ipc::json::getInt(v, "modTime").value_or(0);
                    ce.seed = std::string(ipc::json::getStr(v, "seed").value_or(""));
                    ce.used = ipc::json::getInt(v, "used").value_or(0);
                    if (!ce.seed.empty()) list.push_back(std::move(ce));
                }
            }
        }
    }
    list.push_back({key, st.st_size, mtimeNs, seed, nowNs});
    if (list.size() > 8) {
        std::sort(list.begin(), list.end(), [](const CachedEntry& a, const CachedEntry& b) { return a.used > b.used; });
        list.resize(8);
    }

    ipc::JsonMutDoc mdoc;
    yyjson_mut_val* root = mdoc.setRootObj();
    yyjson_mut_val* entries = mdoc.newObj();
    for (const auto& ce : list) {
        yyjson_mut_val* obj = mdoc.newObj();
        mdoc.addInt(obj, "size", ce.size);
        mdoc.addInt(obj, "modTime", ce.modTime);
        mdoc.addStr(obj, "seed", ce.seed);
        mdoc.addInt(obj, "used", ce.used);
        yyjson_mut_obj_add(entries, yyjson_mut_strncpy(mdoc.raw(), ce.key.data(), ce.key.size()), obj);
    }
    mdoc.addVal(root, "entries", entries);
    size_t len = 0;
    if (char* s = yyjson_mut_write(mdoc.raw(), YYJSON_WRITE_NOFLAG, &len)) {
        writeFileAtomic(stateDir + "/matugen-seeds.json", std::string_view(s, len));
        std::free(s);
    }
}

class FileLockGuard {
public:
    explicit FileLockGuard(const std::string& path) {
        fd_ = ::open(path.c_str(), O_CREAT | O_RDWR, 0644);
        if (fd_ < 0) return;
        for (int i = 0; i < 450; ++i) {
            if (::flock(fd_, LOCK_EX | LOCK_NB) == 0) {
                locked_ = true;
                return;
            }
            if (errno != EWOULDBLOCK) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    ~FileLockGuard() {
        if (fd_ >= 0) {
            if (locked_) ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }
    [[nodiscard]] bool isLocked() const noexcept { return locked_; }

private:
    int fd_ = -1;
    bool locked_ = false;
};

bool shouldSkipTemplate(std::string_view skipCsv, std::string_view id) {
    size_t pos = 0;
    while (pos <= skipCsv.size()) {
        size_t comma = skipCsv.find(',', pos);
        if (comma == std::string_view::npos) comma = skipCsv.size();
        std::string_view token = skipCsv.substr(pos, comma - pos);
        while (!token.empty() && token.front() == ' ') token.remove_prefix(1);
        while (!token.empty() && token.back() == ' ') token.remove_suffix(1);
        if (token == id) return true;
        pos = comma + 1;
    }
    return false;
}

std::string substituteConfigVars(std::string content, const std::string& shellDir) {
    auto replaceAll = [&](std::string_view from, const std::string& to) {
        size_t pos = 0;
        while ((pos = content.find(from, pos)) != std::string::npos) {
            content.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    const std::string flatpakDir = envOrDefault("HOME", "/tmp") + "/.var/app";
    replaceAll("'SHELL_DIR/", "'" + shellDir + "/");
    replaceAll("'CONFIG_DIR/", "'" + xdgConfigHome() + "/");
    replaceAll("'DATA_DIR/", "'" + xdgDataHome() + "/");
    replaceAll("'CACHE_DIR/", "'" + xdgCacheHome() + "/");
    replaceAll("'FLATPAK_CONFIG_DIR/", "'" + flatpakDir + "/");
    if (const std::string em = emacsConfigDir(); !em.empty()) {
        replaceAll("'EMACS_DIR/", "'" + em + "/");
    }
    return content;
}

std::string extractTomlSection(std::string_view content, std::string_view startMarker, std::string_view endMarker) {
    const size_t start = content.find(startMarker);
    if (start == std::string_view::npos) return {};
    if (endMarker.empty()) return std::string(content.substr(start));
    const size_t end = content.find(endMarker, start + 1);
    return end == std::string_view::npos ? std::string(content.substr(start))
                                         : std::string(content.substr(start, end - start));
}

std::string userConfigSection(const Options& opts) {
    if (!opts.runUserTemplates || opts.configDir.empty()) {
        return "[config]\n\n";
    }
    std::string raw;
    if (!readFileBytes(opts.configDir + "/matugen/config.toml", raw)) {
        return "[config]\n\n";
    }
    const std::string sec = extractTomlSection(raw, "[config]", "\n[templates");
    return sec.empty() ? "[config]\n\n" : (sec + "\n");
}

enum class TemplateKind { Normal, Terminal, Gtk, VSCode, Emacs };

struct TemplateDef {
    const char* id;
    std::initializer_list<const char*> cmds;
    std::initializer_list<const char*> flatpaks;
    std::initializer_list<const char*> cfgDirs;
    const char* configFile;
    const char* flatpakCfgDir;
    TemplateKind kind;
    bool runUnconditionally;
    const char* requiredEnv;
};

constexpr TemplateDef kTemplates[] = {
    {"gtk", {}, {}, {}, "gtk.toml", nullptr, TemplateKind::Gtk, true, nullptr},
    {"niri", {"niri"}, {}, {}, "niri.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"hyprland", {"Hyprland"}, {}, {}, "hyprland.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"mangowc", {"mango"}, {}, {}, "mangowc.toml", nullptr, TemplateKind::Normal, false, "MANGO_INSTANCE_SIGNATURE"},
    {"qt5ct", {"qt5ct"}, {}, {}, "qt5ct.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"qt6ct", {"qt6ct"}, {}, {}, "qt6ct.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"fcitx5", {"fcitx5"}, {}, {"fcitx5"}, "fcitx5.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"firefox", {"firefox", "librewolf", "floorp", "waterfox"}, {"org.mozilla.firefox", "io.gitlab.librewolf-community", "one.ablaze.floorp", "net.waterfox.waterfox"}, {}, "firefox.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"pywalfox", {"pywalfox"}, {}, {}, "pywalfox.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"zenbrowser", {"zen", "zen-browser", "zen-beta", "zen-twilight"}, {"app.zen_browser.zen"}, {}, "zenbrowser.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"vesktop", {"vesktop"}, {"dev.vencord.Vesktop"}, {"vesktop"}, "vesktop.toml", "config", TemplateKind::Normal, false, nullptr},
    {"vencord", {"discord", "Discord", "discord-canary", "DiscordCanary"}, {"com.discordapp.Discord", "com.discordapp.DiscordCanary"}, {"Vencord"}, "vencord.toml", "config", TemplateKind::Normal, false, nullptr},
    {"equicord", {}, {"com.discordapp.Discord", "com.discordapp.DiscordCanary"}, {"Equicord"}, "equicord.toml", "config", TemplateKind::Normal, false, nullptr},
    {"betterdiscord", {}, {"com.discordapp.Discord", "com.discordapp.DiscordCanary"}, {"BetterDiscord"}, "betterdiscord.toml", "config", TemplateKind::Normal, false, nullptr},
    {"equibop", {"equibop"}, {}, {"equibop"}, "equibop.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"ghostty", {"ghostty"}, {}, {}, "ghostty.toml", nullptr, TemplateKind::Terminal, false, nullptr},
    {"kitty", {"kitty"}, {}, {}, "kitty.toml", nullptr, TemplateKind::Terminal, false, nullptr},
    {"foot", {"foot"}, {}, {}, "foot.toml", nullptr, TemplateKind::Terminal, false, nullptr},
    {"alacritty", {"alacritty"}, {}, {}, "alacritty.toml", nullptr, TemplateKind::Terminal, false, nullptr},
    {"wezterm", {"wezterm"}, {}, {}, "wezterm.toml", nullptr, TemplateKind::Terminal, false, nullptr},
    {"nvim", {"nvim"}, {}, {}, "neovim.toml", nullptr, TemplateKind::Terminal, false, nullptr},
    {"dgop", {"dgop"}, {}, {}, "dgop.toml", nullptr, TemplateKind::Normal, false, nullptr},
    {"kcolorscheme", {}, {}, {}, "kcolorscheme.toml", nullptr, TemplateKind::Normal, true, nullptr},
    {"vscode", {}, {}, {}, nullptr, nullptr, TemplateKind::VSCode, false, nullptr},
    {"emacs", {"emacs"}, {}, {}, "emacs.toml", nullptr, TemplateKind::Emacs, false, nullptr},
    {"zed", {"zed", "zeditor", "zedit"}, {}, {}, "zed.toml", nullptr, TemplateKind::Normal, false, nullptr},
};

bool templateSessionActive(const TemplateDef& t) {
    if (t.requiredEnv == nullptr) return true;
    const char* sock = std::getenv(t.requiredEnv);
    if (sock == nullptr || sock[0] == '\0') return false;
    std::error_code ec;
    return fs::exists(sock, ec);
}

std::vector<std::string> flatpakTemplatePaths(const TemplateDef& definition) {
    std::vector<std::string> paths;
    if (definition.flatpakCfgDir == nullptr) return paths;
    const fs::path appBase = fs::path(envOrDefault("HOME", "/tmp")) / ".var/app";
    for (const char* id : definition.flatpaks) {
        const fs::path path = fs::path(id) / definition.flatpakCfgDir;
        for (const char* cfgDir : definition.cfgDirs) {
            std::error_code ec;
            if (fs::is_directory(appBase / path / cfgDir, ec)) {
                paths.push_back(path.string());
                break;
            }
        }
    }
    return paths;
}

bool templateDetected(const TemplateDef& t) {
    if (t.runUnconditionally) return true;
    if (t.kind == TemplateKind::VSCode) {
        const std::string home = envOrDefault("HOME", "/tmp");
        static constexpr const char* kDotDirs[] = {".vscode", ".vscode-oss", ".cursor", ".windsurf", ".positron", ".antigravity-ide", ".vscode-insiders"};
        for (const char* dd : kDotDirs) {
            const QDir dir(QString::fromStdString(home + "/" + dd + "/extensions"));
            if (dir.exists() && !dir.entryList({QStringLiteral("danklinux.dms-theme-*")}, QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) {
                return true;
            }
        }
        return false;
    }
    if (t.kind == TemplateKind::Emacs) {
        return anyCommandExists(t.cmds) && !emacsConfigDir().empty();
    }
    const bool flatpak = t.flatpakCfgDir != nullptr ? !flatpakTemplatePaths(t).empty() : anyFlatpakExists(t.flatpaks);
    return (anyCommandExists(t.cmds) || flatpak || configDirExists(t.cfgDirs)) && templateSessionActive(t);
}

std::string applyTerminalTemplateTweaks(std::string_view name, std::string content, const Options& opts) {
    if (opts.terminalsAlwaysDark) {
        size_t pos = 0;
        while ((pos = content.find(".default.", pos)) != std::string::npos) {
            content.replace(pos, 9, ".dark.");
            pos += 6;
        }
    }
    if (opts.terminalOpacity >= 1 && opts.terminalOpacity <= 99) {
        const double alpha = static_cast<double>(opts.terminalOpacity) / 100.0;
        std::ostringstream oss;
        oss << alpha;
        const std::string val = oss.str();
        std::string snippet;
        if (name == "kitty.conf") snippet = "background_opacity " + val + "\ndynamic_background_opacity yes\n";
        else if (name == "foot.ini") snippet = "alpha=" + val + "\n";
        else if (name == "ghostty.conf") snippet = "background-opacity = " + val + "\n";
        else if (name == "alacritty.toml") snippet = "[window]\nopacity = " + val + "\n";
        if (!snippet.empty()) {
            if (!content.empty() && content.back() != '\n') content.push_back('\n');
            content += snippet;
        }
    }
    return content;
}

std::string buildMergedTomlConfig(const Options& opts, const std::string& stagingColorsPath, const std::string& tmpDir) {
    std::string cfg = userConfigSection(opts);
    std::string baseRaw;
    if (readFileBytes(opts.shellDir + "/matugen/configs/base.toml", baseRaw)) {
        std::istringstream iss(baseRaw);
        std::string line;
        while (std::getline(iss, line)) {
            if (line == "[config]" || line == "[config]\r") continue;
            cfg += substituteConfigVars(line, opts.shellDir) + "\n";
        }
        cfg += "\n";
    }

    cfg += "[templates.dank]\ninput_path = '" + opts.shellDir + "/matugen/templates/dank.json'\noutput_path = '" +
           stagingColorsPath + "'\n\n";

    if (opts.colorsOnly) {
        return cfg;
    }

    const std::string home = envOrDefault("HOME", "/tmp");
    for (const auto& t : kTemplates) {
        if (shouldSkipTemplate(opts.skipTemplates, t.id)) continue;
        if (!templateSessionActive(t)) continue;

        if (t.kind == TemplateKind::VSCode) {
            static constexpr std::pair<const char*, const char*> kEditors[] = {
                {"vscode", ".vscode"},
                {"codium", ".vscode-oss"},
                {"cursor", ".cursor"},
                {"windsurf", ".windsurf"},
                {"positron", ".positron"},
                {"antigravity", ".antigravity-ide"},
                {"vscode-insiders", ".vscode-insiders"},
            };
            for (const auto& [name, dotDir] : kEditors) {
                const QDir dir(QString::fromStdString(home + "/" + dotDir + "/extensions"));
                if (!dir.exists()) continue;
                const QStringList matches =
                    dir.entryList({QStringLiteral("danklinux.dms-theme-*")}, QDir::Dirs | QDir::NoDotAndDotDot);
                if (matches.isEmpty()) continue;
                const std::string extDir = dir.filePath(matches.first()).toStdString();
                const std::string tmplDir = opts.shellDir + "/matugen/templates";
                cfg += "[templates.dms" + std::string(name) + "default]\ninput_path = '" + tmplDir +
                       "/vscode-color-theme-default.json'\noutput_path = '" + extDir +
                       "/themes/dankshell-default.json'\n\n";
                cfg += "[templates.dms" + std::string(name) + "dark]\ninput_path = '" + tmplDir +
                       "/vscode-color-theme-dark.json'\noutput_path = '" + extDir +
                       "/themes/dankshell-dark.json'\n\n";
                cfg += "[templates.dms" + std::string(name) + "light]\ninput_path = '" + tmplDir +
                       "/vscode-color-theme-light.json'\noutput_path = '" + extDir +
                       "/themes/dankshell-light.json'\n\n";
            }
            continue;
        }

        if (!t.runUnconditionally && !templateDetected(t)) continue;
        if (t.configFile == nullptr) continue;

        auto appendToml = [&](const std::string& flatpakPath) {
            std::string raw;
            if (!readFileBytes(opts.shellDir + "/matugen/configs/" + t.configFile, raw)) return;
            if (!flatpakPath.empty()) {
                size_t p = 0;
                const std::string rep = "'FLATPAK_CONFIG_DIR/" + flatpakPath + "/";
                while ((p = raw.find("'CONFIG_DIR/", p)) != std::string::npos) {
                    raw.replace(p, 12, rep);
                    p += rep.size();
                }
                std::istringstream iss(raw);
                std::string line, out;
                while (std::getline(iss, line)) {
                    if (line.starts_with("[templates.") && line.ends_with("]")) {
                        line.pop_back();
                        std::string app = flatpakPath.substr(0, flatpakPath.find('/'));
                        std::replace(app.begin(), app.end(), '.', '-');
                        line += "-flatpak-" + app + "]";
                    }
                    out += line + "\n";
                }
                raw = std::move(out);
            }
            if (t.kind == TemplateKind::Terminal && (opts.terminalsAlwaysDark || (opts.terminalOpacity >= 1 && opts.terminalOpacity <= 99))) {
                const std::string needle = "'SHELL_DIR/matugen/templates/";
                size_t pos = 0;
                while ((pos = raw.find(needle, pos)) != std::string::npos) {
                    const size_t endq = raw.find('\'', pos + 1);
                    if (endq == std::string::npos) break;
                    const std::string tName = raw.substr(pos + needle.size(), endq - (pos + needle.size()));
                    std::string tmplOrig;
                    if (readFileBytes(opts.shellDir + "/matugen/templates/" + tName, tmplOrig)) {
                        const std::string modified = applyTerminalTemplateTweaks(tName, std::move(tmplOrig), opts);
                        const std::string tmpTmplPath = tmpDir + "/" + tName;
                        if (writeFileAtomic(tmpTmplPath, modified)) {
                            raw.replace(pos, endq - pos + 1, "'" + tmpTmplPath + "'");
                        }
                    }
                    pos += 1;
                }
            }
            cfg += substituteConfigVars(std::move(raw), opts.shellDir) + "\n";
        };

        if (t.flatpakCfgDir == nullptr || anyCommandExists(t.cmds) || configDirExists(t.cfgDirs)) {
            appendToml({});
        }
        for (const auto& flatpakPath : flatpakTemplatePaths(t)) {
            appendToml(flatpakPath);
        }
    }

    if (opts.runUserTemplates && !opts.configDir.empty()) {
        std::string userRaw;
        if (readFileBytes(opts.configDir + "/matugen/config.toml", userRaw)) {
            const std::string sec = extractTomlSection("\n" + userRaw, "\n[templates", "\n[config]");
            if (!sec.empty()) cfg += sec + "\n";
        }
    }

    const fs::path pluginCfgDir = fs::path(opts.configDir) / "matugen" / "dms" / "configs";
    std::error_code ec;
    if (fs::is_directory(pluginCfgDir, ec)) {
        for (const auto& entry : fs::directory_iterator(pluginCfgDir, ec)) {
            if (entry.path().extension() == ".toml") {
                std::string pRaw;
                if (readFileBytes(entry.path().string(), pRaw)) cfg += pRaw + "\n";
            }
        }
    }

    return cfg;
}

std::string buildExtractCacheKey(const Options& opts) {
    std::ostringstream oss;
    oss << opts.kind << '|' << opts.value << '|';
    if (opts.kind == "image" && !opts.value.empty()) {
        std::error_code ec;
        const auto mtime = fs::last_write_time(opts.value, ec).time_since_epoch().count();
        const auto fsize = fs::file_size(opts.value, ec);
        oss << mtime << ':' << fsize;
    }
    oss << '|' << opts.mode << '|' << opts.matugenType << '|' << opts.contrast << '|' << opts.sourceMode << '|'
        << opts.seedColor << '|' << opts.spec << '|' << opts.surfaceTint << '|' << opts.stockColors;
    return oss.str();
}

Options parseMatugenOptions(yyjson_val* params) {
    Options opts;
    opts.stateDir = std::string(ipc::json::getStr(params, "stateDir").value_or(""));
    opts.shellDir = std::string(ipc::json::getStr(params, "shellDir").value_or(""));
    opts.configDir = std::string(ipc::json::getStr(params, "configDir").value_or(""));
    opts.kind = std::string(ipc::json::getStr(params, "kind").value_or(""));
    opts.value = std::string(ipc::json::getStr(params, "value").value_or(""));
    opts.mode = std::string(ipc::json::getStr(params, "mode").value_or(""));
    opts.iconTheme = std::string(ipc::json::getStr(params, "iconTheme").value_or("System Default"));
    opts.matugenType = std::string(ipc::json::getStr(params, "matugenType").value_or("scheme-tonal-spot"));
    opts.contrast = ipc::json::getDouble(params, "contrast").value_or(0.0);
    opts.sourceMode = std::string(ipc::json::getStr(params, "sourceMode").value_or("dominant"));
    opts.seedColor = std::string(ipc::json::getStr(params, "seedColor").value_or(""));
    opts.spec = std::string(ipc::json::getStr(params, "spec").value_or("2021"));
    opts.surfaceTint = std::string(ipc::json::getStr(params, "surfaceTint").value_or(""));
    opts.stockColors = std::string(ipc::json::getStr(params, "stockColors").value_or(""));
    opts.skipTemplates = std::string(ipc::json::getStr(params, "skipTemplates").value_or(""));
    opts.terminalPalette = std::string(ipc::json::getStr(params, "terminalPalette").value_or(""));
    opts.terminalOpacity = static_cast<int>(ipc::json::getInt(params, "terminalOpacity").value_or(0));
    opts.runUserTemplates = ipc::json::getBool(params, "runUserTemplates").value_or(true);
    opts.colorsOnly = ipc::json::getBool(params, "colorsOnly").value_or(false);
    opts.syncModeWithPortal = ipc::json::getBool(params, "syncModeWithPortal").value_or(false);
    opts.chromiumPolicy = ipc::json::getBool(params, "chromiumPolicy").value_or(false);
    opts.browserProfiles = ipc::json::getBool(params, "browserProfiles").value_or(false);
    opts.terminalsAlwaysDark = ipc::json::getBool(params, "terminalsAlwaysDark").value_or(false);
    opts.iconFolders = ipc::json::getBool(params, "iconFolders").value_or(false);
    opts.iconAppStyle = std::string(ipc::json::getStr(params, "iconAppStyle").value_or("color"));
    opts.iconShape = std::string(ipc::json::getStr(params, "iconShape").value_or(""));
    opts.iconGradient = ipc::json::getBool(params, "iconGradient").value_or(false);
    opts.iconTileColor = std::string(ipc::json::getStr(params, "iconTileColor").value_or("theme"));
    opts.iconColorSource = std::string(ipc::json::getStr(params, "iconColorSource").value_or("score"));
    opts.iconTileStyle = std::string(ipc::json::getStr(params, "iconTileStyle").value_or("tonal"));
    opts.iconTileTone = static_cast<int>(ipc::json::getInt(params, "iconTileTone").value_or(-1));
    opts.iconOwnTone = static_cast<int>(ipc::json::getInt(params, "iconOwnTone").value_or(-1));
    opts.iconFileStyle = std::string(ipc::json::getStr(params, "iconFileStyle").value_or("standard"));
    opts.iconNoHighlight = ipc::json::getBool(params, "iconNoHighlight").value_or(false);
    opts.iconOwnTile = std::string(ipc::json::getStr(params, "iconOwnTile").value_or("theme"));
    opts.iconNoInitials = ipc::json::getBool(params, "iconNoInitials").value_or(false);
    opts.iconShadow = ipc::json::getBool(params, "iconShadow").value_or(false);
    opts.iconFinishStrength = ipc::json::getInt(params, "iconFinishStrength").value_or(-1);
    return opts;
}

bool runProcessSync(const QString& program, const QStringList& args, const QProcessEnvironment& env, std::string* stdoutOut, std::string* errOut) {
    QProcess proc;
    proc.setProcessEnvironment(env);
    proc.start(program, args);
    if (!proc.waitForFinished(60000)) {
        if (errOut) *errOut = program.toStdString() + " timed out";
        return false;
    }
    if (stdoutOut) *stdoutOut = proc.readAllStandardOutput().toStdString();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        const QString errStr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (errOut) *errOut = errStr.isEmpty() ? (program.toStdString() + " failed") : errStr.toStdString();
        return false;
    }
    return true;
}

std::string stripLeadingNonJson(std::string raw) {
    if (!raw.empty() && raw.front() != '{') {
        const size_t idx = raw.find("\n{\n");
        if (idx != std::string::npos) {
            raw.erase(0, idx + 1);
        }
    }
    raw.erase(std::remove(raw.begin(), raw.end(), '\n'), raw.end());
    raw.erase(std::remove(raw.begin(), raw.end(), '\r'), raw.end());
    return raw;
}

bool runMatugenDryRun(const Options& opts, const MatugenVersion& flags, std::string& jsonOut, std::string* errOut) {
    QTemporaryFile cfgFile(QDir::tempPath() + QStringLiteral("/matugen-dryrun-XXXXXX.toml"));
    if (!cfgFile.open()) {
        if (errOut) *errOut = "failed to create dry-run config";
        return false;
    }
    const std::string cfgData = userConfigSection(opts) + "[templates]\n";
    cfgFile.write(cfgData.data(), static_cast<qint64>(cfgData.size()));
    cfgFile.close();

    QStringList args;
    if (opts.kind == "hex") {
        args << QStringLiteral("color") << QStringLiteral("hex") << QString::fromStdString(opts.value);
    } else {
        args << QString::fromStdString(opts.kind) << QString::fromStdString(opts.value);
    }
    args << QStringLiteral("-m") << QString::fromStdString(opts.mode.empty() ? "dark" : opts.mode)
         << QStringLiteral("-t") << QString::fromStdString(opts.matugenType.empty() ? "scheme-tonal-spot" : opts.matugenType)
         << QStringLiteral("-c") << cfgFile.fileName()
         << QStringLiteral("--json") << QStringLiteral("hex")
         << QStringLiteral("--dry-run");
    if (opts.contrast != 0.0) {
        args << QStringLiteral("--contrast") << QString::number(opts.contrast);
    }
    if (flags.isV4) {
        args << sourceSelectionArgs(opts.sourceMode, flags.supportsPrefer);
        args << QStringLiteral("--old-json-output");
    }

    std::string stdoutRaw;
    if (!runProcessSync(QStringLiteral("matugen"), args, envWithUserBin(), &stdoutRaw, errOut)) {
        return false;
    }
    jsonOut = stripLeadingNonJson(std::move(stdoutRaw));
    return !jsonOut.empty();
}

std::string extractMatugenColor(std::string_view jsonStr, const char* role, const char* variant) {
    auto doc = ipc::JsonDoc::parse(jsonStr);
    if (!doc.valid()) return {};
    yyjson_val* colors = yyjson_obj_get(doc.root(), "colors");
    yyjson_val* roleObj = (colors && yyjson_is_obj(colors)) ? yyjson_obj_get(colors, role) : nullptr;
    if (roleObj == nullptr || !yyjson_is_obj(roleObj)) return {};
    return std::string(ipc::json::getStr(roleObj, variant).value_or(""));
}

std::string extractNestedColor(std::string_view jsonStr, const char* role, const char* variant) {
    auto doc = ipc::JsonDoc::parse(jsonStr);
    if (!doc.valid()) return {};
    yyjson_val* roleObj = yyjson_obj_get(doc.root(), role);
    yyjson_val* varObj = (roleObj && yyjson_is_obj(roleObj)) ? yyjson_obj_get(roleObj, variant) : nullptr;
    if (varObj == nullptr || !yyjson_is_obj(varObj)) return {};
    return std::string(ipc::json::getStr(varObj, "color").value_or(""));
}

std::string collectPaletteInjections(const std::string& configDir, const std::string& sourceImage, const std::string& mode) {
    std::string raw;
    if (configDir.empty() || !readFileBytes(configDir + "/matugen/palette-inject.json", raw)) {
        return {};
    }
    auto doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return {};
    }

    struct InjSpec {
        bool enabled = false;
        std::string cmd;
        std::vector<std::string> args;
        std::string outputFile;
        std::string ns;
    };
    std::vector<InjSpec> specs;
    auto parseSpec = [](yyjson_val* obj, int idx) -> InjSpec {
        InjSpec s;
        s.enabled = ipc::json::getBool(obj, "enabled").value_or(false);
        s.cmd = std::string(ipc::json::getStr(obj, "command").value_or(""));
        s.outputFile = std::string(ipc::json::getStr(obj, "output_file").value_or(""));
        s.ns = std::string(ipc::json::getStr(obj, "namespace").value_or(""));
        if (s.ns.empty()) s.ns = "palette" + std::to_string(idx + 1);
        yyjson_val* arr = yyjson_obj_get(obj, "args");
        if (arr && yyjson_is_arr(arr)) {
            size_t ai, am;
            yyjson_val* av;
            yyjson_arr_foreach(arr, ai, am, av) {
                if (yyjson_is_str(av)) s.args.emplace_back(yyjson_get_str(av), yyjson_get_len(av));
            }
        }
        return s;
    };

    yyjson_val* palettes = yyjson_obj_get(doc.root(), "palettes");
    if (palettes && yyjson_is_arr(palettes)) {
        size_t i, m;
        yyjson_val* item;
        yyjson_arr_foreach(palettes, i, m, item) {
            if (yyjson_is_obj(item)) specs.push_back(parseSpec(item, static_cast<int>(i)));
        }
    } else {
        specs.push_back(parseSpec(doc.root(), 0));
    }

    auto sub = [&](std::string s) {
        size_t p = 0;
        while ((p = s.find("{image}", p)) != std::string::npos) {
            s.replace(p, 7, sourceImage);
            p += sourceImage.size();
        }
        p = 0;
        while ((p = s.find("{mode}", p)) != std::string::npos) {
            s.replace(p, 6, mode);
            p += mode.size();
        }
        return s;
    };

    std::string fields;
    std::unordered_set<std::string> seen{"dank16", "dank16term", "image", "colors"};
    for (const auto& sp : specs) {
        if (!sp.enabled || sp.cmd.empty() || seen.contains(sp.ns)) continue;
        QStringList qargs;
        for (const auto& a : sp.args) qargs << QString::fromStdString(sub(a));
        const std::string outPath = sub(sp.outputFile);
        QProcessEnvironment env = envWithUserBin();
        env.insert(QStringLiteral("DMS_WALLPAPER"), QString::fromStdString(sourceImage));
        env.insert(QStringLiteral("DMS_MODE"), QString::fromStdString(mode));
        if (!outPath.empty()) env.insert(QStringLiteral("DMS_PALETTE_OUT"), QString::fromStdString(outPath));

        std::string stdoutData;
        if (!runProcessSync(QString::fromStdString(sp.cmd), qargs, env, &stdoutData, nullptr)) continue;
        std::string payload = stdoutData;
        if (!outPath.empty() && !readFileBytes(outPath, payload)) continue;
        auto pdoc = ipc::JsonDoc::parse(payload);
        if (!pdoc.valid() || !yyjson_is_obj(pdoc.root())) continue;

        seen.insert(sp.ns);
        ipc::JsonMutDoc keyDoc;
        yyjson_mut_val* arr = keyDoc.newArr();
        keyDoc.arrAddStr(arr, sp.ns);
        size_t klen = 0;
        char* kjson = yyjson_mut_val_write(arr, 0, &klen);
        if (kjson != nullptr && klen > 2) {
            const std::string quotedNs(kjson + 1, klen - 2);
            std::free(kjson);
            fields += ", " + quotedNs + ": " + payload;
        }
    }
    return fields;
}

void signalProcByName(const char* targetName, int sig) {
    DIR* dir = ::opendir("/proc");
    if (dir == nullptr) return;
    while (struct dirent* ent = ::readdir(dir)) {
        char* endp = nullptr;
        const long pid = std::strtol(ent->d_name, &endp, 10);
        if (pid <= 1 || endp == nullptr || *endp != '\0') continue;
        std::string comm;
        if (!readFileBytes(std::string("/proc/") + ent->d_name + "/comm", comm)) continue;
        while (!comm.empty() && (comm.back() == '\n' || comm.back() == '\r')) comm.pop_back();
        if (comm == targetName) {
            ::kill(static_cast<pid_t>(pid), sig);
        }
    }
    ::closedir(dir);
}

bool cssUsesDankColors(const fs::path& p) {
    std::error_code ec;
    const fs::path link = fs::read_symlink(p, ec);
    if (!ec && link.string().find("dank-colors.css") != std::string::npos) return true;
    std::string raw;
    return readFileBytes(p.string(), raw) && raw.find("dank-colors.css") != std::string::npos;
}

void gsettingsSet(const char* schema, const char* key, const char* val) {
    QProcess::startDetached(QStringLiteral("gsettings"),
                            {QStringLiteral("set"), QString::fromUtf8(schema), QString::fromUtf8(key), QString::fromUtf8(val)});
}

void refreshDesktopIntegrations(const Options& opts, const std::string& primaryDark, const std::string& primaryLight) {
    if (!shouldSkipTemplate(opts.skipTemplates, "kitty") && commandExists("kitty")) {
        signalProcByName("kitty", SIGUSR1);
        signalProcByName(".kitty-wrapped", SIGUSR1);
    }
    if (!shouldSkipTemplate(opts.skipTemplates, "ghostty") && commandExists("ghostty")) {
        signalProcByName("ghostty", SIGUSR2);
        signalProcByName(".ghostty-wrappe", SIGUSR2);
    }

    const fs::path cfgRoot(opts.configDir);
    if (cssUsesDankColors(cfgRoot / "gtk-4.0" / "gtk.css") || cssUsesDankColors(cfgRoot / "gtk-3.0" / "gtk.css")) {
        const std::string& pri = (opts.mode == "light") ? primaryLight : primaryDark;
        if (!pri.empty()) {
            const std::string accent = closestAdwaitaAccent(pri);
            gsettingsSet("org.gnome.desktop.interface", "accent-color", accent.c_str());
        }
        if (opts.syncModeWithPortal) {
            gsettingsSet("org.gnome.desktop.interface", "color-scheme",
                         opts.mode == "light" ? "default" : "prefer-dark");
        }
    }

    if (!shouldSkipTemplate(opts.skipTemplates, "qt6ct") && commandExists("qt6ct")) {
        const fs::path qt6Conf = fs::path(xdgConfigHome()) / "qt6ct" / "qt6ct.conf";
        std::error_code ec;
        if (fs::exists(qt6Conf, ec)) {
            fs::last_write_time(qt6Conf, fs::file_time_type::clock::now(), ec);
        }
    }
    if (!shouldSkipTemplate(opts.skipTemplates, "qtengine") && !shouldSkipTemplate(opts.skipTemplates, "kcolorscheme") &&
        qtengineActive()) {
        MatugenManager::syncQtengineConfig(opts.configDir, opts.iconTheme, nullptr);
    }
    if (opts.iconFolders && !opts.colorsOnly) {
        iconfolders::Options ifOpts;
        ifOpts.stateDir = opts.stateDir;
        ifOpts.iconTheme = opts.iconTheme;
        ifOpts.mode = opts.mode.empty() ? "dark" : opts.mode;
        ifOpts.appStyle = opts.iconAppStyle;
        ifOpts.shape = opts.iconShape;
        ifOpts.gradient = opts.iconGradient;
        ifOpts.tileColor = opts.iconTileColor;
        ifOpts.colorSource = opts.iconColorSource;
        ifOpts.tileStyle = opts.iconTileStyle;
        ifOpts.tileTone = opts.iconTileTone;
        ifOpts.ownTone = opts.iconOwnTone;
        ifOpts.fileStyle = opts.iconFileStyle;
        ifOpts.noHighlight = opts.iconNoHighlight;
        ifOpts.ownTile = opts.iconOwnTile;
        ifOpts.noInitials = opts.iconNoInitials;
        ifOpts.shadow = opts.iconShadow;
        ifOpts.finishStrength = opts.iconFinishStrength;
        iconfolders::ApplyState st;
        std::string ifErr;
        if (!iconfolders::runIconFolders(ifOpts, false, st, ifErr))
            qWarning().noquote() << "Icon theme generation failed:" << QString::fromStdString(ifErr);
    }
    if (!shouldSkipTemplate(opts.skipTemplates, "fcitx5") && commandExists("fcitx5")) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QStringLiteral("org.fcitx.Fcitx5"),
            QStringLiteral("/controller"),
            QStringLiteral("org.fcitx.Fcitx.Controller1"),
            QStringLiteral("ReloadAddonConfig"));
        msg << QStringLiteral("classicui");
        QDBusConnection::sessionBus().send(msg);
    }
}

}  // namespace

MatugenManager::MatugenManager(RunFn runner, QObject* parent)
    : QObject(parent), runner_(std::move(runner)) {
    smartSupported_ = detectMatugenVersion().isV42;

    if (!runner_) {
        runner_ = [this](const Options& opts, std::function<void(bool ok, std::string err)> done) {
            if (shuttingDown_.load()) {
                done(false, "shutting down");
                return;
            }
            auto cb = std::make_shared<std::function<void(bool, std::string)>>(std::move(done));
            QThread* th = QThread::create([this, opts, cb]() {
                BuildResult res;
                std::string err;
                const bool ok = runBuild(opts, &res, &err);
                if (shuttingDown_.load()) {
                    return;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, ok, err = std::move(err), changed = res.changed, cb]() {
                        lastBuildNoChanges_ = ok && !changed;
                        (*cb)(ok, err);
                    },
                    Qt::QueuedConnection);
            });
            activeThread_ = th;
            connect(th, &QThread::finished, this, [this, th]() {
                if (activeThread_ == th) {
                    activeThread_ = nullptr;
                }
                th->deleteLater();
            });
            th->start();
        };
    }
}

MatugenManager::~MatugenManager() {
    shuttingDown_.store(true);
    if (activeThread_ != nullptr) {
        activeThread_->wait(3000);
        activeThread_ = nullptr;
    }
    std::vector<QThread*> extracts;
    {
        std::lock_guard<std::mutex> lock(extractMu_);
        extracts = extractThreads_;
    }
    for (QThread* th : extracts) {
        if (th != nullptr) {
            th->wait(3000);
        }
    }
}

bool MatugenManager::runBuild(const Options& inOpts, BuildResult* resultOut, std::string* errOut) {
    Options opts = inOpts;
    if (opts.stateDir.empty()) {
        if (errOut) *errOut = "state-dir is required";
        return false;
    }
    if (opts.shellDir.empty()) {
        if (errOut) *errOut = "shell-dir is required";
        return false;
    }
    if (opts.configDir.empty()) {
        if (errOut) *errOut = "config-dir is required";
        return false;
    }
    if (opts.kind.empty()) {
        if (errOut) *errOut = "kind is required";
        return false;
    }
    if (opts.value.empty()) {
        if (errOut) *errOut = "value is required";
        return false;
    }
    if (opts.mode.empty()) opts.mode = "dark";
    if (opts.matugenType.empty()) opts.matugenType = "scheme-tonal-spot";
    if (opts.iconTheme.empty()) opts.iconTheme = "System Default";
    if (opts.sourceMode.empty()) opts.sourceMode = "dominant";
    if (opts.spec.empty()) opts.spec = "2021";
    if (opts.colorsJsonOnly) opts.colorsOnly = true;

    std::error_code ec;
    fs::create_directories(opts.stateDir, ec);
    if (ec) {
        if (errOut) *errOut = "failed to create state-dir: " + ec.message();
        return false;
    }

    std::optional<FileLockGuard> flockGuard;
    if (!opts.colorsJsonOnly) {
        flockGuard.emplace(opts.stateDir + "/matugen.lock");
        if (!flockGuard->isLocked()) {
            if (errOut) *errOut = "timed out waiting for matugen lock";
            return false;
        }
    }

    const MatugenVersion flags = detectMatugenVersion(errOut);
    if (!flags.valid) {
        return false;
    }

    std::string sourceImage;
    std::string stagedSvgPng;
    struct SvgCleanup {
        std::string& path;
        ~SvgCleanup() {
            if (!path.empty()) QFile::remove(QString::fromStdString(path));
        }
    } svgCleanup{stagedSvgPng};

    if (opts.kind == "image") {
        std::error_code absEc;
        const fs::path abs = fs::absolute(opts.value, absEc);
        sourceImage = absEc ? opts.value : abs.string();
        std::string ext = fs::path(opts.value).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".svg") {
            auto png = stageSvgToTempPng(opts.value, errOut);
            if (!png.has_value()) {
                return false;
            }
            stagedSvgPng = *png;
            opts.value = stagedSvgPng;
        }
    }

    if (opts.matugenType == "scheme-smart" && !flags.isV42) {
        if (errOut) *errOut = "scheme-smart requires matugen 4.2+";
        return false;
    }

    std::string smartJSON;
    if (opts.mode == "smart") {
        if (!flags.isV42) {
            if (errOut) *errOut = "smart mode requires matugen 4.2+";
            return false;
        }
        if (opts.kind != "image" || !opts.stockColors.empty()) {
            opts.mode = "dark";
        } else {
            if (!runMatugenDryRun(opts, flags, smartJSON, errOut)) {
                return false;
            }
            auto doc = ipc::JsonDoc::parse(smartJSON);
            const std::string resolved(doc.valid() ? ipc::json::getStr(doc.root(), "mode").value_or("") : "");
            if (resolved != "light" && resolved != "dark") {
                if (errOut) *errOut = "smart mode resolution returned unexpected mode";
                return false;
            }
            opts.mode = resolved;
        }
    }

    QTemporaryDir tmpDir;
    if (!tmpDir.isValid()) {
        if (errOut) *errOut = "failed to create temp directory";
        return false;
    }

    const std::string colorsOutputPath = opts.stateDir + "/dms-colors.json";
    const std::string colorsStagingPath =
        opts.colorsJsonOnly ? (tmpDir.path().toStdString() + "/dms-colors.json") : (colorsOutputPath + ".tmp");
    std::string oldColors;
    if (!opts.colorsJsonOnly) {
        readFileBytes(colorsOutputPath, oldColors);
        QFile::remove(QString::fromStdString(colorsStagingPath));
    }

    std::string primaryDark, primaryLight, surfaceDark, surfaceLight, containerDark, containerLight;
    std::string secondaryDark, secondaryLight;
    std::string browserSurface;
    std::string importJson;
    QStringList baseMatugenArgs;

    if (opts.stockColors.empty() && !opts.seedColor.empty()) {
        auto norm = normalizeHexColor(opts.seedColor, errOut);
        if (!norm.has_value()) return false;
        opts.kind = "hex";
        opts.value = *norm;
        opts.sourceMode = "dominant";
    }

    static std::mutex seedCacheMu;
    if (opts.stockColors.empty() && opts.kind == "image" && opts.sourceMode == "colorful") {
        std::lock_guard<std::mutex> lock(seedCacheMu);
        auto cachedSeed = lookupSeedCache(opts.stateDir, sourceImage, opts.sourceMode, flags.version);
        if (!cachedSeed.has_value()) {
            std::string extractErr;
            cachedSeed = extractSourceColor(opts.value, &extractErr);
            if (cachedSeed.has_value()) {
                storeSeedCache(opts.stateDir, sourceImage, opts.sourceMode, flags.version, *cachedSeed);
            }
        }
        if (cachedSeed.has_value()) {
            opts.kind = "hex";
            opts.value = *cachedSeed;
        }
    }

    if (!opts.stockColors.empty()) {
        primaryDark = extractNestedColor(opts.stockColors, "primary", "dark");
        primaryLight = extractNestedColor(opts.stockColors, "primary", "light");
        secondaryDark = extractNestedColor(opts.stockColors, "secondary", "dark");
        secondaryLight = extractNestedColor(opts.stockColors, "secondary", "light");
        surfaceDark = extractNestedColor(opts.stockColors, "surface", "dark");
        surfaceLight = extractNestedColor(opts.stockColors, "surface", "light");
        containerDark = extractNestedColor(opts.stockColors, "primary_container", "dark");
        containerLight = extractNestedColor(opts.stockColors, "primary_container", "light");
        browserSurface = extractNestedColor(opts.stockColors, "surface_container", opts.mode.c_str());
        if (primaryDark.empty()) {
            if (errOut) *errOut = "failed to extract primary dark from stock colors";
            return false;
        }
        if (primaryLight.empty()) primaryLight = primaryDark;

        const bool isLight = (opts.mode == "light");
        const std::string dank16 =
            generateDank16VariantJson(primaryDark, primaryLight, surfaceDark, surfaceLight, containerDark, containerLight, isLight, "");
        const std::string dank16Term = generateDank16VariantJson(
            primaryDark, primaryLight, surfaceDark, surfaceLight, containerDark, containerLight, isLight, opts.terminalPalette);
        importJson = "{\"colors\": " + opts.stockColors + ", \"dank16\": " + dank16 + ", \"dank16term\": " + dank16Term + "}";
        baseMatugenArgs << QStringLiteral("color") << QStringLiteral("hex") << QString::fromStdString(primaryDark)
                        << QStringLiteral("-m") << QString::fromStdString(opts.mode)
                        << QStringLiteral("-t") << QString::fromStdString(opts.matugenType);
    } else {
        if (opts.kind == "image") {
            auto seed = lookupSeedCache(opts.stateDir, sourceImage, opts.sourceMode, flags.version);
            if (!seed.has_value()) {
                std::string dry = smartJSON;
                if (dry.empty()) {
                    std::string dryErr;
                    (void)runMatugenDryRun(opts, flags, dry, &dryErr);
                }
                if (!dry.empty()) {
                    const std::string s = extractMatugenColor(dry, "source_color", "dark");
                    if (!s.empty()) {
                        seed = s;
                        storeSeedCache(opts.stateDir, sourceImage, opts.sourceMode, flags.version, *seed);
                    }
                }
            }
            if (seed.has_value()) {
                opts.kind = "hex";
                opts.value = *seed;
            }
        }

        std::string matJSON;
        if (!runMatugenDryRun(opts, flags, matJSON, errOut)) {
            return false;
        }

        std::string specColors;
        if (specSupportsScheme(opts.spec, opts.matugenType)) {
            std::string seedHex = (opts.kind == "hex") ? opts.value : extractMatugenColor(matJSON, "source_color", "dark");
            auto specRes = generateSpecColorsJson(seedHex, opts.matugenType, opts.contrast, opts.mode == "light", opts.spec, errOut, opts.surfaceTint);
            if (!specRes.has_value()) {
                return false;
            }
            specColors = *specRes;
        }

        auto pickRole = [&](const char* role, const char* variant) {
            return !specColors.empty() ? extractNestedColor(specColors, role, variant)
                                       : extractMatugenColor(matJSON, role, variant);
        };
        primaryDark = pickRole("primary", "dark");
        primaryLight = pickRole("primary", "light");
        secondaryDark = pickRole("secondary", "dark");
        secondaryLight = pickRole("secondary", "light");
        surfaceDark = pickRole("surface", "dark");
        surfaceLight = pickRole("surface", "light");
        containerDark = pickRole("primary_container", "dark");
        containerLight = pickRole("primary_container", "light");
        browserSurface = pickRole("surface_container", opts.mode.c_str());

        if (primaryDark.empty()) {
            if (errOut) *errOut = "failed to extract primary color from matugen output";
            return false;
        }
        if (primaryLight.empty()) primaryLight = primaryDark;

        const bool isLight = (opts.mode == "light");
        const std::string dank16 =
            generateDank16VariantJson(primaryDark, primaryLight, surfaceDark, surfaceLight, containerDark, containerLight, isLight, "");
        const std::string dank16Term = generateDank16VariantJson(
            primaryDark, primaryLight, surfaceDark, surfaceLight, containerDark, containerLight, isLight, opts.terminalPalette);

        importJson = "{\"dank16\": " + dank16 + ", \"dank16term\": " + dank16Term;
        if (!sourceImage.empty()) {
            ipc::JsonMutDoc imgDoc;
            yyjson_mut_val* arr = imgDoc.newArr();
            imgDoc.arrAddStr(arr, sourceImage);
            size_t ilen = 0;
            if (char* ij = yyjson_mut_val_write(arr, 0, &ilen); ij != nullptr && ilen > 2) {
                importJson += ", \"image\": " + std::string(ij + 1, ilen - 2);
                std::free(ij);
            }
        }
        if (!specColors.empty()) {
            importJson += ", \"colors\": " + specColors;
        }
        importJson += collectPaletteInjections(opts.configDir, sourceImage, opts.mode);
        importJson += "}";

        if (opts.kind == "hex") {
            baseMatugenArgs << QStringLiteral("color") << QStringLiteral("hex") << QString::fromStdString(opts.value);
        } else {
            baseMatugenArgs << QString::fromStdString(opts.kind) << QString::fromStdString(opts.value);
        }
        baseMatugenArgs << QStringLiteral("-m") << QString::fromStdString(opts.mode)
                        << QStringLiteral("-t") << QString::fromStdString(opts.matugenType);
    }

    if (opts.contrast != 0.0) {
        baseMatugenArgs << QStringLiteral("--contrast") << QString::number(opts.contrast);
    }
    baseMatugenArgs << QStringLiteral("--import-json-string") << QString::fromStdString(importJson);

    auto runMatugenCfg = [&](const QString& cfgPath) -> bool {
        QStringList args;
        if (flags.supportsCOE) args << QStringLiteral("--continue-on-error");
        args << baseMatugenArgs << QStringLiteral("-c") << cfgPath;
        if (flags.isV4) args << sourceSelectionArgs(opts.sourceMode, flags.supportsPrefer);
        return runProcessSync(QStringLiteral("matugen"), args, envWithUserBin(), nullptr, errOut);
    };

    // Pass 1: render dms-colors.json exclusively so the shell can reload immediately.
    Options colorsOnlyOpts = opts;
    colorsOnlyOpts.colorsOnly = true;
    const std::string colorsCfgPath = tmpDir.path().toStdString() + "/colors.toml";
    if (!writeFileAtomic(colorsCfgPath, buildMergedTomlConfig(colorsOnlyOpts, colorsStagingPath, tmpDir.path().toStdString()))) {
        if (errOut) *errOut = "failed to write colors config";
        return false;
    }
    if (!runMatugenCfg(QString::fromStdString(colorsCfgPath))) {
        QFile::remove(QString::fromStdString(colorsStagingPath));
        return false;
    }
    std::string newColors;
    if (!readFileBytes(colorsStagingPath, newColors) || newColors.empty()) {
        QFile::remove(QString::fromStdString(colorsStagingPath));
        if (errOut) *errOut = "matugen did not produce colors output";
        return false;
    }

    const bool changed = opts.colorsJsonOnly ? true : (oldColors.empty() || (oldColors != newColors));
    if (!opts.colorsJsonOnly) {
        if (changed) {
            fs::rename(colorsStagingPath, colorsOutputPath, ec);
            if (ec) {
                if (errOut) *errOut = "failed to commit dms-colors.json: " + ec.message();
                return false;
            }
        } else {
            QFile::remove(QString::fromStdString(colorsStagingPath));
        }

        // Pass 2: render system/application templates.
        if (!opts.colorsOnly) {
            const std::string tmplCfgPath = tmpDir.path().toStdString() + "/templates.toml";
            if (!writeFileAtomic(tmplCfgPath, buildMergedTomlConfig(opts, colorsStagingPath, tmpDir.path().toStdString()))) {
                if (errOut) *errOut = "failed to write templates config";
                return false;
            }
            if (!runMatugenCfg(QString::fromStdString(tmplCfgPath))) {
                QFile::remove(QString::fromStdString(colorsStagingPath));
                return false;
            }
            QFile::remove(QString::fromStdString(colorsStagingPath));
            if (changed) {
                refreshDesktopIntegrations(opts, primaryDark, primaryLight);
            }
            if (!syncGeckoThemes(envOrDefault("HOME", ""), opts.stateDir, xdgConfigHome(), opts.browserProfiles,
                    !shouldSkipTemplate(opts.skipTemplates, "firefox"), !shouldSkipTemplate(opts.skipTemplates, "zenbrowser"))) {
                qWarning() << "failed to synchronize Gecko browser themes";
            }

            flockGuard.reset();
            syncChromiumTheme(opts.stateDir, opts.chromiumPolicy, browserSurface);
        }
    }

    if (resultOut != nullptr) {
        resultOut->changed = changed;
        if (opts.colorsJsonOnly) {
            resultOut->colorsJson = std::move(newColors);
        }
        resultOut->primaryDark = primaryDark;
        resultOut->primaryLight = primaryLight;
        resultOut->secondaryDark = secondaryDark;
        resultOut->secondaryLight = secondaryLight;
    }
    return true;
}

std::string MatugenManager::checkTemplatesJson() {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* arr = doc.newArr();
    yyjson_mut_doc_set_root(doc.raw(), arr);
    for (const auto& t : kTemplates) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStaticStr(item, "id", t.id);
        doc.addBool(item, "detected", templateDetected(t));
        doc.arrAddVal(arr, item);
    }
    yyjson_mut_val* qtItem = doc.newObj();
    doc.addStaticStr(qtItem, "id", "qtengine");
    doc.addBool(qtItem, "detected", qtengineActive());
    doc.arrAddVal(arr, qtItem);

    size_t len = 0;
    char* raw = yyjson_mut_write(doc.raw(), YYJSON_WRITE_NOFLAG, &len);
    if (raw == nullptr) return "[]";
    std::string out(raw, len);
    std::free(raw);
    return out;
}

std::optional<std::string> MatugenManager::previewSchemesJson(
    const std::string& sourceColor,
    double contrast,
    const std::string& imagePath,
    const std::string& spec,
    std::string* errOut) {
    if (sourceColor.empty()) {
        if (errOut) *errOut = "source-color is required";
        return std::nullopt;
    }
    const MatugenVersion flags = detectMatugenVersion(errOut);
    if (!flags.valid) return std::nullopt;

    static constexpr const char* kSchemes[] = {
        "scheme-tonal-spot",
        "scheme-vibrant",
        "scheme-content",
        "scheme-expressive",
        "scheme-fidelity",
        "scheme-fruit-salad",
        "scheme-monochrome",
        "scheme-neutral",
        "scheme-rainbow",
    };

    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();

    auto appendScheme = [&](const char* name,
                            const std::string& dp, const std::string& ds, const std::string& dt,
                            const std::string& lp, const std::string& ls, const std::string& lt) {
        yyjson_mut_val* sObj = doc.newObj();
        yyjson_mut_val* dObj = doc.newObj();
        doc.addStr(dObj, "primary", dp);
        doc.addStr(dObj, "secondary", ds);
        doc.addStr(dObj, "tertiary", dt);
        yyjson_mut_val* lObj = doc.newObj();
        doc.addStr(lObj, "primary", lp);
        doc.addStr(lObj, "secondary", ls);
        doc.addStr(lObj, "tertiary", lt);
        doc.addVal(sObj, "dark", dObj);
        doc.addVal(sObj, "light", lObj);
        yyjson_mut_obj_add(root, yyjson_mut_str(doc.raw(), name), sObj);
    };

    std::string tonalFallback[6];
    for (const char* scheme : kSchemes) {
        if (specSupportsScheme(spec, scheme)) {
            auto specJson = generateSpecColorsJson(sourceColor, scheme, contrast, false, spec, errOut);
            if (!specJson.has_value()) return std::nullopt;
            const std::string dp = extractNestedColor(*specJson, "primary", "dark");
            const std::string ds = extractNestedColor(*specJson, "secondary", "dark");
            const std::string dt = extractNestedColor(*specJson, "tertiary", "dark");
            const std::string lp = extractNestedColor(*specJson, "primary", "light");
            const std::string ls = extractNestedColor(*specJson, "secondary", "light");
            const std::string lt = extractNestedColor(*specJson, "tertiary", "light");
            if (std::string_view(scheme) == "scheme-tonal-spot") {
                tonalFallback[0] = dp; tonalFallback[1] = ds; tonalFallback[2] = dt;
                tonalFallback[3] = lp; tonalFallback[4] = ls; tonalFallback[5] = lt;
            }
            appendScheme(scheme, dp, ds, dt, lp, ls, lt);
            continue;
        }
        Options o;
        o.kind = "hex";
        o.value = sourceColor;
        o.mode = "dark";
        o.matugenType = scheme;
        o.contrast = contrast;
        std::string dry;
        if (!runMatugenDryRun(o, flags, dry, errOut)) return std::nullopt;
        const std::string dp = extractMatugenColor(dry, "primary", "dark");
        const std::string ds = extractMatugenColor(dry, "secondary", "dark");
        const std::string dt = extractMatugenColor(dry, "tertiary", "dark");
        const std::string lp = extractMatugenColor(dry, "primary", "light");
        const std::string ls = extractMatugenColor(dry, "secondary", "light");
        const std::string lt = extractMatugenColor(dry, "tertiary", "light");
        if (dp.empty() || lp.empty()) {
            if (errOut) *errOut = std::string("preview ") + scheme + ": primary colors missing";
            return std::nullopt;
        }
        if (std::string_view(scheme) == "scheme-tonal-spot") {
            tonalFallback[0] = dp; tonalFallback[1] = ds; tonalFallback[2] = dt;
            tonalFallback[3] = lp; tonalFallback[4] = ls; tonalFallback[5] = lt;
        }
        appendScheme(scheme, dp, ds, dt, lp, ls, lt);
    }

    // scheme-smart preview on matugen 4.2+
    bool smartDone = false;
    if (flags.isV42) {
        Options o;
        o.kind = imagePath.empty() ? "hex" : "image";
        o.value = imagePath.empty() ? sourceColor : imagePath;
        o.mode = "dark";
        o.matugenType = "scheme-smart";
        o.contrast = contrast;
        std::string staged;
        struct Cleanup {
            std::string& p;
            ~Cleanup() { if (!p.empty()) QFile::remove(QString::fromStdString(p)); }
        } cleanup{staged};
        if (o.kind == "image" && fs::path(o.value).extension() == ".svg") {
            if (auto png = stageSvgToTempPng(o.value, nullptr)) {
                staged = *png;
                o.value = staged;
            }
        }
        std::string dry;
        if (runMatugenDryRun(o, flags, dry, nullptr)) {
            const std::string dp = extractMatugenColor(dry, "primary", "dark");
            const std::string lp = extractMatugenColor(dry, "primary", "light");
            if (!dp.empty() && !lp.empty()) {
                appendScheme("scheme-smart", dp, extractMatugenColor(dry, "secondary", "dark"),
                             extractMatugenColor(dry, "tertiary", "dark"), lp,
                             extractMatugenColor(dry, "secondary", "light"),
                             extractMatugenColor(dry, "tertiary", "light"));
                smartDone = true;
            }
        }
    }
    if (!smartDone) {
        appendScheme("scheme-smart", tonalFallback[0], tonalFallback[1], tonalFallback[2], tonalFallback[3],
                     tonalFallback[4], tonalFallback[5]);
    }

    size_t len = 0;
    char* raw = yyjson_mut_write(doc.raw(), YYJSON_WRITE_NOFLAG, &len);
    if (raw == nullptr) {
        if (errOut) *errOut = "failed to serialize preview JSON";
        return std::nullopt;
    }
    std::string out(raw, len);
    std::free(raw);
    return out;
}

bool MatugenManager::syncQtengineConfig(const std::string& configDir, const std::string& iconTheme, std::string* errOut) {
    const std::string cfgBase = configDir.empty() ? xdgConfigHome() : configDir;
    const std::string path = cfgBase + "/qtengine/config.json";

    ipc::JsonDoc existing;
    std::string raw;
    if (readFileBytes(path, raw) && !raw.empty()) {
        existing = ipc::JsonDoc::parse(raw);
        if (!existing.valid() || !yyjson_is_obj(existing.root())) {
            if (errOut) *errOut = "refusing to overwrite unparseable " + path;
            return false;
        }
    }

    ipc::JsonMutDoc mdoc;
    yyjson_mut_val* root = existing.valid() ? yyjson_val_mut_copy(mdoc.raw(), existing.root()) : mdoc.newObj();
    yyjson_mut_doc_set_root(mdoc.raw(), root);

    yyjson_mut_val* theme = yyjson_mut_obj_get(root, "theme");
    if (theme != nullptr && !yyjson_mut_is_obj(theme)) {
        if (errOut) *errOut = "refusing to overwrite non-object theme key in " + path;
        return false;
    }
    if (theme == nullptr) {
        theme = mdoc.newObj();
        yyjson_mut_obj_add_val(mdoc.raw(), root, "theme", theme);
    }

    const std::string schemePath = xdgDataHome() + "/color-schemes/DankMatugen.colors";
    std::error_code ec;
    if (fs::exists(schemePath, ec)) {
        yyjson_mut_obj_remove_key(theme, "colorScheme");
        mdoc.addStr(theme, "colorScheme", schemePath);
    }
    if (!iconTheme.empty() && iconTheme != "System Default") {
        yyjson_mut_obj_remove_key(theme, "iconTheme");
        mdoc.addStr(theme, "iconTheme", iconTheme);
    }

    size_t len = 0;
    char* outRaw = yyjson_mut_write(mdoc.raw(), YYJSON_WRITE_PRETTY, &len);
    if (outRaw == nullptr) {
        if (errOut) *errOut = "failed to serialize qtengine config";
        return false;
    }
    std::string out(outRaw, len);
    out.push_back('\n');
    std::free(outRaw);

    if (!writeFileAtomic(path, out)) {
        if (errOut) *errOut = "failed to write " + path;
        return false;
    }
    return true;
}

void MatugenManager::submit(const Options& opts, std::optional<Waiter> waiter) {
    if (running_) {
        // Supersede older queued runs while informing their waiters they were cancelled.
        if (ipcServer_ != nullptr) {
            for (const auto& w : pendingWaiters_) {
                ipcServer_->respondAsync(w.connId, w.reqId, [](ipc::JsonMutDoc& doc) {
                    yyjson_mut_val* obj = doc.newObj();
                    doc.addBool(obj, "success", false);
                    doc.addStaticStr(obj, "message", "cancelled");
                    return obj;
                });
            }
        }
        pendingWaiters_.clear();
        pending_ = opts;
        if (waiter.has_value()) {
            pendingWaiters_.push_back(std::move(*waiter));
        }
        return;
    }

    pending_ = opts;
    if (waiter.has_value()) {
        pendingWaiters_.push_back(std::move(*waiter));
    }
    startNext();
}

void MatugenManager::startNext() {
    if (!pending_.has_value()) {
        running_ = false;
        return;
    }
    Options opts = std::move(*pending_);
    pending_.reset();
    activeWaiters_ = std::move(pendingWaiters_);
    pendingWaiters_.clear();
    running_ = true;
    lastBuildNoChanges_ = false;

    runner_(opts, [this](bool ok, std::string err) { finishCurrent(ok, err); });
}

void MatugenManager::finishCurrent(bool ok, const std::string& err) {
    running_ = false;
    const bool noChanges = lastBuildNoChanges_;
    lastBuildNoChanges_ = false;
    auto waiters = std::move(activeWaiters_);
    activeWaiters_.clear();

    if (ipcServer_ != nullptr) {
        for (const auto& w : waiters) {
            if (ok) {
                ipcServer_->respondAsync(w.connId, w.reqId, [noChanges](ipc::JsonMutDoc& doc) {
                    yyjson_mut_val* obj = doc.newObj();
                    doc.addBool(obj, "success", true);
                    doc.addBool(obj, "noChanges", noChanges);
                    doc.addStaticStr(obj, "message", noChanges ? "no-changes" : "completed");
                    return obj;
                });
            } else {
                ipcServer_->respondAsyncError(w.connId, w.reqId, err);
            }
        }
    }

    if (pending_.has_value()) {
        startNext();
    }
}

void MatugenManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("matugen");
    server.router().handle("matugen.status", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addBool(obj, "running", isRunning());
            doc.addBool(obj, "pending", hasPending());
            doc.addBool(obj, "smartSupported", supportsSmart());
            return obj;
        });
    });

    server.router().handle("matugen.queue", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        Options opts = parseMatugenOptions(req.params);

        const bool wait = ipc::json::getBool(req.params, "wait").value_or(true);
        if (!wait) {
            submit(opts, std::nullopt);
            conn.respondSuccess(req.id, "queued");
            return;
        }
        submit(opts, Waiter{.connId = conn.connectionId(), .reqId = req.id});
    });

    server.router().handle("matugen.extract", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        Options opts = parseMatugenOptions(req.params);
        opts.colorsOnly = true;
        opts.colorsJsonOnly = true;

        const std::string key = buildExtractCacheKey(opts);
        {
            std::lock_guard<std::mutex> lock(extractMu_);
            if (const auto it = extractCache_.find(key); it != extractCache_.end()) {
                const std::string cached = it->second;
                conn.respondWith(req.id, [&cached](ipc::JsonMutDoc& doc) {
                    yyjson_mut_val* obj = doc.newObj();
                    doc.addBool(obj, "success", true);
                    doc.addBool(obj, "cached", true);
                    doc.addStr(obj, "colors", cached);
                    return obj;
                });
                return;
            }
        }

        if (shuttingDown_.load()) {
            conn.respondError(req.id, "shutting down");
            return;
        }

        const uint64_t connId = conn.connectionId();
        const ipc::RequestId reqId = req.id;
        QThread* th = QThread::create([this, opts, key, connId, reqId]() {
            BuildResult res;
            std::string err;
            const bool ok = runBuild(opts, &res, &err);
            if (shuttingDown_.load()) {
                return;
            }
            if (ok && !res.colorsJson.empty()) {
                std::lock_guard<std::mutex> lock(extractMu_);
                if (extractCache_.find(key) == extractCache_.end()) {
                    static constexpr size_t kMaxCacheEntries = 32;
                    if (extractOrder_.size() >= kMaxCacheEntries) {
                        extractCache_.erase(extractOrder_.front());
                        extractOrder_.pop_front();
                    }
                    extractOrder_.push_back(key);
                }
                extractCache_[key] = res.colorsJson;
            }
            QMetaObject::invokeMethod(
                this,
                [this, ok, err = std::move(err), colors = std::move(res.colorsJson), connId, reqId]() {
                    if (ipcServer_ == nullptr || shuttingDown_.load()) {
                        return;
                    }
                    if (ok) {
                        ipcServer_->respondAsync(connId, reqId, [&colors](ipc::JsonMutDoc& doc) {
                            yyjson_mut_val* obj = doc.newObj();
                            doc.addBool(obj, "success", true);
                            doc.addBool(obj, "cached", false);
                            doc.addStr(obj, "colors", colors);
                            return obj;
                        });
                    } else {
                        ipcServer_->respondAsyncError(connId, reqId, err);
                    }
                },
                Qt::QueuedConnection);
        });
        {
            std::lock_guard<std::mutex> lock(extractMu_);
            extractThreads_.push_back(th);
        }
        connect(th, &QThread::finished, this, [this, th]() {
            std::lock_guard<std::mutex> lock(extractMu_);
            extractThreads_.erase(std::remove(extractThreads_.begin(), extractThreads_.end(), th), extractThreads_.end());
            th->deleteLater();
        });
        th->start();
    });
}

}  // namespace dms::matugen
