#include "matugen/browser_themes.hpp"

#include "matugen/matugen_color.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::matugen {
namespace {

constexpr std::string_view kZenImport = "@import \"dms-zen.css\"; /* DMS */\n";
constexpr std::string_view kStylesheets = "toolkit.legacyUserProfileCustomizations.stylesheets";

struct Browser {
    std::string_view id;
    std::string_view policyDir;
    std::array<std::string_view, 4> commands;
};

constexpr Browser kBrowsers[] = {
    {"chromium", "/etc/chromium/policies/managed", {"chromium", "chromium-browser", "helium", "helium-browser"}},
    {"chrome", "/etc/opt/chrome/policies/managed", {"google-chrome-stable", "google-chrome", "google-chrome-beta", "google-chrome-unstable"}},
    {"brave", "/etc/brave/policies/managed", {"brave", "brave-browser", "brave-browser-stable"}},
    {"edge", "/etc/opt/edge/policies/managed", {"microsoft-edge-stable", "microsoft-edge"}},
};

constexpr std::string_view kFirefoxRoots[] = {
    ".mozilla/firefox", ".config/mozilla/firefox",
    ".var/app/org.mozilla.firefox/.mozilla/firefox", ".var/app/org.mozilla.firefox/config/mozilla/firefox",
    ".librewolf", ".var/app/io.gitlab.librewolf-community/.librewolf",
    ".floorp", ".var/app/one.ablaze.floorp/.floorp", ".waterfox", ".var/app/net.waterfox.waterfox/.waterfox",
};

constexpr std::string_view kZenRoots[] = {
    ".zen", ".config/zen", ".var/app/app.zen_browser.zen/.zen", ".var/app/app.zen_browser.zen/config/zen",
};

std::optional<std::string> readRegular(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(path, ec))) return std::nullopt;
    std::ifstream stream(path);
    if (!stream.is_open()) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(stream), {});
}

bool saveText(const fs::path& path, std::string_view text) {
    if (const auto current = readRegular(path); current && *current == text) return true;
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(path, ec))) return false;
    QSaveFile file(QString::fromStdString(path.string()));
    if (!file.open(QIODevice::WriteOnly)) return false;
    return file.write(text.data(), static_cast<qint64>(text.size())) == static_cast<qint64>(text.size()) &&
           file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                               QFileDevice::ReadGroup | QFileDevice::ReadOther) &&
           file.commit();
}

bool inside(const fs::path& candidate, const fs::path& base) {
    const fs::path relative = candidate.lexically_relative(base);
    return !relative.empty() && relative != "." && *relative.begin() != "..";
}

std::set<fs::path> findProfiles(const fs::path& home, std::string_view rootName) {
    const fs::path root = home / rootName;
    auto raw = readRegular(root / "profiles.ini");
    if (!raw) return {};
    fs::path bound = home;
    constexpr std::string_view flatpak = ".var/app/";
    if (rootName.starts_with(flatpak)) {
        const auto app = rootName.substr(flatpak.size());
        std::error_code ec;
        bound = fs::canonical(home / flatpak / app.substr(0, app.find('/')), ec);
        if (ec || !inside(bound, home)) return {};
    }

    std::set<fs::path> result;
    std::string path;
    bool relative = true;
    bool profile = false;
    const auto flush = [&] {
        if (!path.empty()) {
            std::error_code ec;
            const auto candidate = fs::canonical(relative ? root / path : fs::path(path), ec);
            if (!ec && inside(candidate, bound) && fs::is_directory(candidate, ec)) result.insert(candidate);
        }
        path.clear();
        relative = true;
    };
    std::istringstream stream(*raw);
    for (std::string line; std::getline(stream, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.starts_with('[')) {
            flush();
            profile = line.starts_with("[Profile") && line.ends_with(']');
        } else if (profile && line.starts_with("Path=")) {
            path = line.substr(5);
        } else if (profile && line.starts_with("IsRelative=")) {
            relative = line.substr(11) != "0";
        }
    }
    flush();
    return result;
}

bool setPrefs(const fs::path& profile, std::initializer_list<std::string_view> prefs) {
    const auto path = profile / "user.js";
    std::string content = readRegular(path).value_or("");
    bool changed = false;
    for (const auto pref : prefs) {
        if (content.find("\"" + std::string(pref) + "\"") != std::string::npos ||
            content.find("'" + std::string(pref) + "'") != std::string::npos) continue;
        if (!content.empty() && !content.ends_with('\n')) content += '\n';
        content += "user_pref(\"" + std::string(pref) + "\", true);\n";
        changed = true;
    }
    return !changed || saveText(path, content);
}

bool syncFirefoxProfile(const fs::path& profile, const std::optional<std::string>& css) {
    const auto chrome = profile / "chrome";
    const auto colors = chrome / "theme-material-blue.css";
    const auto backup = chrome / "theme-material-blue.css.dms-orig";
    if (!css) {
        auto original = readRegular(backup);
        if (!original) return true;
        return saveText(colors, *original) && QFile::remove(QString::fromStdString(backup.string()));
    }
    auto original = readRegular(colors);
    if (!original) return true;
    std::error_code ec;
    if (!fs::exists(backup, ec) && !saveText(backup, *original)) return false;
    return saveText(colors, *css) && setPrefs(profile,
        {kStylesheets, "svg.context-properties.content.enabled", "userChrome.theme-material"});
}

bool syncZenProfile(const fs::path& profile, const std::optional<std::string>& css) {
    const auto chrome = profile / "chrome";
    const auto generated = chrome / "dms-zen.css";
    const auto userChrome = chrome / "userChrome.css";
    auto content = readRegular(userChrome).value_or("");
    const auto existing = content.find(kZenImport);
    std::error_code ec;
    if (!css) {
        if (existing != std::string::npos) {
            content.erase(existing, kZenImport.size());
            if (!saveText(userChrome, content)) return false;
        }
        fs::remove(generated, ec);
        return !ec;
    }
    fs::create_directory(chrome, ec);
    if (ec || !saveText(generated, *css)) return false;
    if (fs::is_symlink(fs::symlink_status(userChrome, ec))) return true;
    if (existing == std::string::npos) {
        size_t offset = 0;
        if (content.starts_with("@charset")) {
            const auto lineEnd = content.find('\n');
            if (lineEnd != std::string::npos) offset = lineEnd + 1;
            else {
                content += '\n';
                offset = content.size();
            }
        }
        content.insert(offset, kZenImport);
    }
    return saveText(userChrome, content) && setPrefs(profile, {kStylesheets});
}

std::string policyContent(std::string_view color) {
    return "{\"BrowserThemeColor\": \"#" + std::string(color) + "\"}\n";
}

bool checkPolicyDirectory(const fs::path& path, bool create, std::string* error) {
    fs::path current("/");
    for (const auto& part : path.relative_path()) {
        current /= part;
        struct stat info{};
        if (::lstat(current.c_str(), &info) != 0 && errno == ENOENT && create) {
            if (::mkdir(current.c_str(), 0755) != 0 && errno != EEXIST) {
                *error = "could not create policy directory " + current.string();
                return false;
            }
            ::lstat(current.c_str(), &info);
        }
        if (!S_ISDIR(info.st_mode) || info.st_uid != 0 || (info.st_mode & 0022) != 0) {
            *error = "unsafe policy directory " + current.string();
            return false;
        }
    }
    return true;
}

bool policyMatches(std::string_view color, const std::set<std::string_view>& targets) {
    for (const auto& browser : kBrowsers) {
        const fs::path policy = fs::path(browser.policyDir) / "dms-theme.json";
        if (!targets.contains(browser.id)) {
            std::error_code ec;
            if (fs::exists(fs::symlink_status(policy, ec))) return false;
        } else if (readRegular(policy).value_or("") != policyContent(color)) {
            return false;
        }
    }
    return true;
}

}  // namespace

bool syncGeckoThemes(const fs::path& home, const fs::path& stateDir, const fs::path& configHome,
                     bool enabled, bool firefox, bool zen) {
    const auto marker = stateDir / "browser-profiles";
    std::error_code ec;
    if (!enabled && !fs::is_regular_file(fs::symlink_status(marker, ec))) return true;
    const fs::path actualHome = fs::canonical(home, ec);
    if (ec) return false;
    if (enabled && !saveText(marker, "")) return false;
    bool success = true;
    const auto sync = [&](auto& roots, bool selected, const char* cssName, auto syncProfile) {
        if (enabled && !selected) return;
        const auto css = enabled ? readRegular(configHome / "dms" / cssName) : std::nullopt;
        if (enabled && !css) return;
        for (const auto root : roots) {
            for (const auto& profile : findProfiles(actualHome, root)) {
                std::error_code chromeError;
                if (fs::is_symlink(fs::symlink_status(profile / "chrome", chromeError))) continue;
                if (!syncProfile(profile, css)) success = false;
            }
        }
    };
    sync(kFirefoxRoots, firefox, "firefox.css", syncFirefoxProfile);
    sync(kZenRoots, zen, "zen.css", syncZenProfile);
    if (!enabled && success) fs::remove(marker, ec);
    return success && !ec;
}

bool runBrowserPolicyCommand(const std::vector<std::string>& args, std::string* error) {
    const auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    std::set<std::string_view> targets;
    std::string_view color;
    if (args.size() == 3 && args[0] == "set") {
        color = args[1];
        if (color.size() != 6 || color.find_first_not_of("0123456789abcdef") != std::string_view::npos) {
            return fail("invalid browser theme color");
        }
        std::istringstream names(args[2]);
        for (std::string id; std::getline(names, id, ',');) {
            const auto browser = std::find_if(std::begin(kBrowsers), std::end(kBrowsers),
                [&](const Browser& entry) { return entry.id == id; });
            if (browser == std::end(kBrowsers)) return fail("unknown browser policy target");
            targets.insert(browser->id);
        }
        if (targets.empty() || args[2].ends_with(',')) return fail("browser policy targets are required");
    } else if (args.size() != 1 || args[0] != "clear") {
        return fail("expected browser-policy clear or set HEX TARGETS");
    }
    if (::geteuid() != 0) return fail("browser policy requires administrator authorization");

    for (const auto& browser : kBrowsers) {
        const fs::path dir(browser.policyDir);
        const auto policy = dir / "dms-theme.json";
        const bool selected = targets.contains(browser.id);
        std::error_code ec;
        if (!selected && fs::symlink_status(policy, ec).type() == fs::file_type::not_found) continue;
        std::string unsafe;
        if (!checkPolicyDirectory(dir, selected, &unsafe)) return fail(unsafe);
        if (selected) {
            if (!saveText(policy, policyContent(color))) return fail("could not save browser policy " + policy.string());
        } else {
            fs::remove(policy, ec);
            if (ec) return fail("could not remove browser policy " + policy.string());
        }
    }
    return true;
}

void syncChromiumTheme(const fs::path& stateDir, bool enabled, std::string_view color) {
    const auto marker = stateDir / "chromium-policy";
    std::error_code ec;
    if (!enabled && !fs::is_regular_file(fs::symlink_status(marker, ec))) return;
    std::set<std::string_view> targets;
    std::string hex;
    if (enabled) {
        auto normalized = normalizeHexColor(color);
        if (!normalized) return;
        hex = normalized->substr(1);
        for (const auto& browser : kBrowsers) {
            if (std::any_of(browser.commands.begin(), browser.commands.end(), [](std::string_view command) {
                return !command.empty() && !QStandardPaths::findExecutable(QString::fromStdString(std::string(command))).isEmpty();
            })) targets.insert(browser.id);
        }
        if (targets.empty() && !fs::is_regular_file(fs::symlink_status(marker, ec))) return;
    }

    if (!policyMatches(hex, targets)) {
        const auto helper = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
        if (helper.isEmpty()) return;
        QStringList args{QCoreApplication::applicationFilePath(), QStringLiteral("browser-policy")};
        if (targets.empty()) {
            args << QStringLiteral("clear");
        } else {
            QStringList names;
            for (const auto target : targets) names << QString::fromStdString(std::string(target));
            args << QStringLiteral("set") << QString::fromStdString(hex) << names.join(',');
        }
        QProcess process;
        process.start(helper, args);
        if (!process.waitForFinished(60000)) {
            process.kill();
            process.waitForFinished();
            return;
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) return;
    }
    if (enabled) saveText(marker, "");
    else fs::remove(marker, ec);
}

}  // namespace dms::matugen
