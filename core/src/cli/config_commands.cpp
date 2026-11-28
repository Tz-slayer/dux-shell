#include "cli/config_commands.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <strings.h>

namespace fs = std::filesystem;

namespace dms::cli {

namespace {

fs::path absClean(const fs::path& p) {
    return (p.is_relative() ? fs::current_path() / p : p).lexically_normal();
}

std::string homeDir() {
    const char* home = std::getenv("HOME");
    return home && home[0] ? std::string(home) : std::string("/tmp");
}

std::string configRootDir() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) return xdg;
    return homeDir() + "/.config";
}

// Upstream paths.ExpandPath: a leading ~ is $HOME.
std::string expandTilde(const std::string& raw) {
    if (raw == "~") return homeDir();
    if (raw.starts_with("~/")) return homeDir() + raw.substr(1);
    return raw;
}

std::optional<std::string> readFile(const fs::path& path) {
    std::ifstream in(path);
    if (!in.is_open()) return std::nullopt;
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

// --- niri: transitive `include "path"` lines in .kdl files ---

bool niriIncludes(const fs::path& file, const fs::path& target, std::set<fs::path>& visited) {
    const fs::path abs = absClean(file);
    if (!visited.insert(abs).second) return false;
    const auto content = readFile(abs);
    if (!content) return false;

    const std::string base = abs.parent_path().string();
    std::istringstream lines(*content);
    std::string line;
    while (std::getline(lines, line)) {
        size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        std::string trimmed = line.substr(b);
        // A trailing `//` comment would make the line still start with include; upstream only
        // skips lines whose first non-space is //, so match that.
        if (trimmed.starts_with("//") || !trimmed.starts_with("include")) continue;

        const size_t first = trimmed.find('"');
        if (first == std::string::npos) continue;
        const size_t last = trimmed.rfind('"');
        if (last == std::string::npos || last <= first) continue;

        const std::string raw = expandTilde(trimmed.substr(first + 1, last - first - 1));
        const fs::path resolved = absClean(fs::path(raw).is_relative() ? fs::path(base) / raw : fs::path(raw));
        if (resolved == target || niriIncludes(resolved, target, visited)) return true;
    }
    return false;
}

// --- hyprland: transitive require("module") calls in .lua files ---

std::string_view stripLuaComment(std::string_view line) {
    int inStr = 0;  // 0, '"' or '\''
    bool esc = false;
    for (size_t i = 0; i + 1 < line.size(); i++) {
        const char c = line[i];
        if (inStr != 0) {
            if (esc) {
                esc = false;
            } else if (c == '\\' && inStr == '"') {
                esc = true;
            } else if (c == inStr) {
                inStr = 0;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            inStr = c;
        } else if (c == '-' && line[i + 1] == '-') {
            return line.substr(0, i);
        }
    }
    return line;
}

// Finds `require("module")` args per line, mirroring upstream's case-insensitive regex.
std::vector<std::string> luaRequires(std::string_view line) {
    line = stripLuaComment(line);
    auto isWordChar = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    std::vector<std::string> out;
    for (size_t i = 0; i + 7 <= line.size(); i++) {
        if (!isWordChar(line[i])) continue;
        if (i > 0 && isWordChar(line[i - 1])) continue;
        if (i > 0 && isWordChar(line[i - 1])) continue;
        if (strncasecmp(line.data() + i, "require", 7) != 0) continue;
        size_t j = i + 7;
        while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j]))) j++;
        if (j >= line.size() || line[j] != '(') continue;
        j++;
        while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j]))) j++;
        if (j >= line.size() || (line[j] != '"' && line[j] != '\'')) continue;
        const char quote = line[j++];
        const size_t start = j;
        while (j < line.size() && line[j] != quote) j++;
        if (j >= line.size()) continue;
        std::string module(line.substr(start, j - start));
        j++;
        while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j]))) j++;
        if (j < line.size() && line[j] == ')') {
            if (!module.empty()) out.push_back(module);
            i = j;
        }
    }
    return out;
}

fs::path luaModulePath(const fs::path& rootDir, const std::string& module) {
    std::string rel;
    rel.reserve(module.size() + 4);
    for (const char c : module) rel += (c == '.' || c == '/') ? '/' : c;
    if (rel.empty()) return {};
    return absClean(rootDir / (rel + ".lua"));
}

bool luaRequiresTarget(const fs::path& file, const fs::path& rootDir, const fs::path& target, std::set<fs::path>& visited) {
    const fs::path abs = absClean(file);
    if (!visited.insert(abs).second) return false;
    const auto content = readFile(abs);
    if (!content) return false;

    std::istringstream lines(*content);
    std::string line;
    while (std::getline(lines, line)) {
        for (const std::string& module : luaRequires(line)) {
            const fs::path candidate = luaModulePath(rootDir, module);
            if (candidate.empty()) continue;
            if (candidate == target) return true;
            std::error_code ec;
            if (fs::is_regular_file(candidate, ec) && luaRequiresTarget(candidate, rootDir, target, visited)) return true;
        }
    }
    return false;
}

// --- mangowc: transitive `source` entries in .conf/.toml files ---

struct MangoVars {
    std::map<std::string, std::string> table;

    // ${name} or $name; unknown refs stay as written, as in Mango.
    std::string expand(const std::string& value) const {
        std::string out;
        for (size_t i = 0; i < value.size();) {
            if (value[i] != '$') {
                out += value[i++];
                continue;
            }
            size_t end = ++i;
            std::string name;
            if (end < value.size() && value[end] == '{') {
                const size_t close = value.find('}', end + 1);
                if (close == std::string::npos) {
                    out += value[i - 1];
                    continue;
                }
                name = value.substr(end + 1, close - end - 1);
                end = close + 1;
            } else {
                if (end >= value.size() || !(std::isalpha(static_cast<unsigned char>(value[end])) || value[end] == '_')) {
                    out += value[i - 1];
                    continue;
                }
                while (end < value.size() && (std::isalnum(static_cast<unsigned char>(value[end])) || value[end] == '_')) end++;
                name = value.substr(i, end - i);
            }
            if (const auto it = table.find(name); it != table.end()) out += it->second;
            else out += value.substr(i - 1, end - i + 1);
            i = end;
        }
        return out;
    }

    void define(const std::string& value) {
        const size_t comma = value.find(',');
        if (comma == std::string::npos) return;
        std::string name = value.substr(0, comma);
        const auto trim = [](std::string s) {
            const auto b = s.find_first_not_of(" \t");
            if (b == std::string::npos) return std::string();
            const auto e = s.find_last_not_of(" \t");
            return s.substr(b, e - b + 1);
        };
        name = trim(name);
        if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) return;
        for (const char c : name) {
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return;
        }
        table[name] = trim(value.substr(comma + 1));
    }
};

std::string stripPairQuotes(const std::string& value) {
    if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
        return value.substr(1, value.size() - 2);
    return value;
}

// Conf comment rule: a # after whitespace starts a comment. Quotes are tracked so a # inside them is kept.
std::optional<std::pair<std::string, std::string>> confEntry(std::string_view line) {
    size_t b = line.find_first_not_of(" \t");
    if (b == std::string::npos || line[b] == '#') return std::nullopt;
    line = line.substr(b);

    char quote = 0;
    for (size_t i = 1; i < line.size(); i++) {
        const char c = line[i];
        if (quote != 0) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '#' && std::isspace(static_cast<unsigned char>(line[i - 1]))) {
            line = line.substr(0, i);
            break;
        }
    }

    const size_t eq = line.find('=');
    if (eq == std::string::npos) return std::nullopt;
    const auto trim = [](std::string_view s) {
        const auto b = s.find_first_not_of(" \t");
        if (b == std::string_view::npos) return std::string();
        const auto e = s.find_last_not_of(" \t");
        return std::string(s.substr(b, e - b + 1));
    };
    std::string key = trim(line.substr(0, eq));
    std::string value = trim(line.substr(eq + 1));
    if (key.empty()) return std::nullopt;
    return std::make_pair(std::move(key), stripPairQuotes(value));
}

// TOML comment rule: # anywhere outside quotes.
std::string_view stripTomlComment(std::string_view line) {
    char quote = 0;
    for (size_t i = 0; i < line.size(); i++) {
        const char c = line[i];
        if (quote != 0) {
            if (c == quote) quote = 0;
        } else if (c == '"') {
            quote = c;
        } else if (c == '#') {
            return line.substr(0, i);
        }
    }
    return line;
}

bool readsAsToml(const fs::path& path, const std::string& content) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".toml") return true;
    if (ext == ".conf") return false;
    std::istringstream lines(content);
    std::string line;
    while (std::getline(lines, line)) {
        const size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos || line[b] == '#') continue;
        return line[b] == '[';
    }
    return false;
}

// Mango resolves ./ from its config dir, ~ from $HOME, absolute as is; anything else is unresolvable.
std::optional<fs::path> resolveMangoSource(const fs::path& dir, const std::string& source) {
    if (source.starts_with("./")) return absClean(dir / source.substr(2));
    if (source == "~" || source.starts_with("~/")) return absClean(homeDir() + source.substr(1));
    if (fs::path(source).is_absolute()) return absClean(source);
    return std::nullopt;
}

bool mangoWalk(const fs::path& file, const fs::path& dir, const fs::path& target, MangoVars& vars, std::set<fs::path>& visited) {
    const fs::path abs = absClean(file);
    if (!visited.insert(abs).second) return false;
    const auto content = readFile(abs);
    if (!content) return false;

    const bool toml = readsAsToml(abs, *content);
    bool inVarSection = false;
    std::istringstream lines(*content);
    std::string raw;
    while (std::getline(lines, raw)) {
        if (toml) {
            std::string_view code = stripTomlComment(raw);
            const size_t b = code.find_first_not_of(" \t");
            if (b == std::string_view::npos) continue;
            code = code.substr(b);
            if (code.front() == '[') {
                const size_t close = code.find(']');
                std::string section(code.substr(1, close == std::string_view::npos ? std::string_view::npos : close - 1));
                inVarSection = section == "var";
                continue;
            }
            const size_t eq = code.find('=');
            if (eq == std::string_view::npos) continue;
            std::string key(code.substr(0, eq));
            const auto trim = [](std::string_view s) {
                const auto b = s.find_first_not_of(" \t");
                if (b == std::string_view::npos) return std::string();
                const auto e = s.find_last_not_of(" \t");
                return std::string(s.substr(b, e - b + 1));
            };
            key = trim(key);
            std::string value = stripPairQuotes(trim(code.substr(eq + 1)));
            if (inVarSection) {
                vars.define(key + "," + value);
                continue;
            }
            value = vars.expand(value);
            if (key == "var") {
                vars.define(value);
                continue;
            }
            if (key.starts_with("source")) {
                const auto resolved = resolveMangoSource(dir, value);
                if (resolved && *resolved == target) return true;
                if (resolved && mangoWalk(*resolved, dir, target, vars, visited)) return true;
            }
            continue;
        }

        const auto entry = confEntry(raw);
        if (!entry) continue;
        auto [key, value] = *entry;
        value = vars.expand(value);
        if (key == "var") {
            vars.define(value);
            continue;
        }
        if (key.starts_with("source")) {
            const auto resolved = resolveMangoSource(dir, value);
            if (resolved && *resolved == target) return true;
            if (resolved && mangoWalk(*resolved, dir, target, vars, visited)) return true;
        }
    }
    return false;
}

IncludeStatus checkNiri(const fs::path& configDir, const std::string& filename) {
    IncludeStatus result;
    const fs::path target = configDir / "dms" / filename;
    std::error_code ec;
    result.exists = fs::exists(target, ec);
    const fs::path mainConfig = configDir / "config.kdl";
    if (!fs::exists(mainConfig, ec)) return result;
    std::set<fs::path> visited;
    result.included = niriIncludes(mainConfig, absClean(target), visited);
    return result;
}

IncludeStatus checkHyprland(const fs::path& configDir, const std::string& filename) {
    IncludeStatus result;
    const fs::path target = configDir / "dms" / filename;
    std::error_code ec;
    result.exists = fs::exists(target, ec);
    const fs::path mainLua = configDir / "hyprland.lua";
    if (!fs::exists(mainLua, ec)) return result;
    std::set<fs::path> visited;
    result.included = luaRequiresTarget(mainLua, mainLua.parent_path(), absClean(target), visited);
    return result;
}

IncludeStatus checkMango(const fs::path& configDir, const std::string& filename) {
    IncludeStatus result;
    const fs::path target = configDir / "dms" / filename;
    std::error_code ec;
    result.exists = fs::exists(target, ec);
    // Mango loads config.conf, else config.toml, else defaults to config.conf.
    fs::path mainConfig = configDir / "config.conf";
    if (!fs::exists(mainConfig, ec)) mainConfig = configDir / "config.toml";
    if (!fs::exists(mainConfig, ec)) return result;
    MangoVars vars;
    std::set<fs::path> visited;
    result.included = mangoWalk(mainConfig, configDir, absClean(target), vars, visited);
    return result;
}

}  // namespace

IncludeStatus resolveInclude(const std::string& compositor, const std::string& filename, const std::string& configRoot) {
    const fs::path root(configRoot);
    if (compositor == "niri") return checkNiri(root / "niri", filename);
    if (compositor == "hyprland") return checkHyprland(root / "hypr", filename);
    return checkMango(root / "mango", filename);
}

int runConfigCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    const std::string sub = args.size() >= 2 ? args[1] : "";
    if (sub == "resolve-include") {
        if (args.size() != 4) {
            err << "Usage: dms config resolve-include <niri|hyprland|mangowc> <filename>\n";
            return 2;
        }
        std::string compositor = args[2];
        std::transform(compositor.begin(), compositor.end(), compositor.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (compositor != "niri" && compositor != "hyprland" && compositor != "mangowc" && compositor != "mango") {
            err << "Unknown compositor: " << args[2] << "\n";
            return 1;
        }
        // Mango ignores XDG_CONFIG_HOME upstream; it only ever reads $HOME/.config/mango.
        const std::string root = (compositor == "mangowc" || compositor == "mango") ? homeDir() + "/.config" : configRootDir();
        const IncludeStatus status = resolveInclude(compositor, args[3], root);
        out << "{\"exists\":" << (status.exists ? "true" : "false") << ",\"included\":" << (status.included ? "true" : "false") << "}\n";
        return 0;
    }
    err << "Usage: dms config resolve-include <niri|hyprland|mangowc> <filename>\n";
    return 2;
}

}  // namespace dms::cli
