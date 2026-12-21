#include "iconfolders/iconfolders.hpp"

#include "ipc/json_codec.hpp"

#include <QBuffer>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QProcess>
#include <QStandardPaths>
#include <QFileInfo>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::iconfolders {

namespace {

constexpr int kPreviewSize = 48;
constexpr uint32_t kXcursorMagic = 0x72756358U;  // "Xcur"
constexpr uint32_t kXcursorImage = 0xfffd0002U;
constexpr uint32_t kMaxPointerSide = 512;
constexpr uint32_t kMaxPointerToc = 1024;

constexpr std::array<const char*, 8> kPreviewNames = {
    "folder", "user-home", "text-x-generic", "image-x-generic",
    "utilities-terminal", "system-file-manager", "preferences-system", "user-trash-full"};

std::string xdgDataHome() {
    if (const char* p = std::getenv("XDG_DATA_HOME"); p != nullptr && p[0] != '\0') return p;
    if (const char* h = std::getenv("HOME"); h != nullptr && h[0] != '\0') return std::string(h) + "/.local/share";
    return "/tmp";
}

bool isOverlayName(std::string_view name) {
    // Matches *-dms-<8hex>
    const size_t pos = name.rfind("-dms-");
    if (pos == std::string_view::npos || name.size() != pos + 13) return false;
    for (size_t i = pos + 5; i < name.size(); ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
    }
    return true;
}

QString findDuxIconsExecutable() {
    const auto name = QStringLiteral("dux-icons");
    const auto executable = QStandardPaths::findExecutable(name);
    if (!executable.isEmpty()) return executable;
    const auto sibling = QCoreApplication::applicationDirPath() + '/' + name;
    const QFileInfo besideDms(sibling);
    if (besideDms.isFile() && besideDms.isExecutable()) return sibling;
    const auto userLocal = QDir::homePath() + QStringLiteral("/.local/bin/") + name;
    const QFileInfo userTool(userLocal);
    if (userTool.isFile() && userTool.isExecutable()) return userLocal;
    return {};
}

std::optional<ApplyState> lastBuiltDuxIcons(const fs::path& stateDir, const fs::path& iconsDir) {
    if (stateDir.empty()) return std::nullopt;
    std::ifstream stream(stateDir / "icon-folders.json");
    if (!stream.is_open()) return std::nullopt;
    auto doc = ipc::JsonDoc::parse(std::string(std::istreambuf_iterator<char>(stream), {}));
    if (!doc.valid() || ipc::json::getStr(doc.root(), "base") != "dux-icons") return std::nullopt;
    const auto applied = ipc::json::getStr(doc.root(), "applied").value_or("");
    if (!applied.starts_with("dux-icons-dms-") || !isOverlayName(applied) || applied.size() != 22) return std::nullopt;
    const auto dir = iconsDir / applied;
    std::error_code ec;
    if (!fs::is_regular_file(dir / "index.theme", ec)) return std::nullopt;
    return ApplyState{
        .base = "dux-icons",
        .applied = std::string(applied),
        .inputs = std::string(ipc::json::getStr(doc.root(), "inputs").value_or("")),
        .dir = dir.string(),
        .icons = {},
        .bare = ipc::json::getBool(doc.root(), "bare").value_or(false),
        .key = std::string(ipc::json::getStr(doc.root(), "key").value_or("")),
    };
}

std::string stripOverlaySuffix(std::string name) {
    if (isOverlayName(name)) {
        return name.substr(0, name.size() - 13);
    }
    return name;
}

bool isReservedName(std::string_view name) {
    if (name.empty() || name == "hicolor" || name == "default" || name == "locolor") return true;
    if (name.front() == '.') return true;
    return isOverlayName(name);
}

std::string trimCopy(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

struct ThemeShelf {
    fs::path dir;
    std::vector<std::string> inherits;
    std::vector<std::string> dirs;
};

std::optional<ThemeShelf> readShelf(const fs::path& dir) {
    std::error_code ec;
    const fs::path indexPath = dir / "index.theme";
    if (!fs::is_regular_file(indexPath, ec)) return std::nullopt;
    std::ifstream in(indexPath);
    if (!in.is_open()) return std::nullopt;

    ThemeShelf sh;
    sh.dir = dir;
    struct DirRank {
        std::string rel;
        int rank;
    };
    std::vector<DirRank> ranked;

    std::string line;
    std::string curSection;
    bool curScalable = false;
    int curSize = 0;
    bool curValid = false;

    auto flushSection = [&]() {
        if (!curValid || curSection.empty() || curSection == "Icon Theme") return;
        if (!curScalable && (curSize < 32 || curSize > 256)) return;
        int r = 2 * std::abs(curSize - kPreviewSize);
        if (!curScalable) r += 1;
        ranked.push_back({curSection, r});
    };

    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string t = trimCopy(line);
        if (t.empty() || t.front() == '#') continue;
        if (t.front() == '[' && t.back() == ']') {
            flushSection();
            curSection = t.substr(1, t.size() - 2);
            curScalable = false;
            curSize = 0;
            curValid = true;
            continue;
        }
        const size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trimCopy(std::string_view(t).substr(0, eq));
        const std::string val = trimCopy(std::string_view(t).substr(eq + 1));
        if (curSection == "Icon Theme" && key == "Inherits") {
            std::istringstream iss(val);
            std::string tok;
            while (std::getline(iss, tok, ',')) {
                std::istringstream sub(tok);
                std::string w;
                while (sub >> w) sh.inherits.push_back(w);
            }
        } else if (curValid) {
            if (key == "Size") curSize = std::atoi(val.c_str());
            else if (key == "Type") curScalable = (val == "Scalable" || val == "scalable");
        }
    }
    flushSection();

    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const DirRank& a, const DirRank& b) { return a.rank < b.rank; });
    for (const auto& d : ranked) sh.dirs.push_back(d.rel);
    return sh;
}

class IconLibrary {
public:
    explicit IconLibrary(std::vector<std::string> bases) : bases_(std::move(bases)) {}

    const ThemeShelf* shelf(const std::string& name) {
        if (auto it = cache_.find(name); it != cache_.end()) {
            return it->second ? &(*it->second) : nullptr;
        }
        std::optional<ThemeShelf> sh;
        if (!name.empty() && name.find('/') == std::string::npos) {
            for (const auto& b : bases_) {
                sh = readShelf(fs::path(b) / name);
                if (sh.has_value()) break;
            }
        }
        auto [it, _] = cache_.emplace(name, std::move(sh));
        return it->second ? &(*it->second) : nullptr;
    }

    std::vector<const ThemeShelf*> chain(const ThemeShelf* first) {
        std::vector<const ThemeShelf*> out{first};
        std::set<std::string> seen;
        for (size_t i = 0; i < out.size() && out.size() < 16; ++i) {
            for (const auto& parent : out[i]->inherits) {
                if (seen.count(parent)) continue;
                seen.insert(parent);
                if (const ThemeShelf* sh = shelf(parent)) {
                    out.push_back(sh);
                }
            }
        }
        if (!seen.count("hicolor")) {
            if (const ThemeShelf* hi = shelf("hicolor")) out.push_back(hi);
        }
        return out;
    }

    std::vector<std::string> previewIcons(const std::string& name) {
        const ThemeShelf* first = shelf(name);
        if (first == nullptr) return {};
        const auto ch = chain(first);
        std::vector<std::string> icons;
        icons.reserve(kPreviewNames.size());
        std::error_code ec;
        for (const char* iconName : kPreviewNames) {
            std::string found;
            for (const ThemeShelf* sh : ch) {
                for (const auto& d : sh->dirs) {
                    for (const char* ext : {".svg", ".png"}) {
                        const fs::path cand = sh->dir / d / (std::string(iconName) + ext);
                        if (fs::is_regular_file(cand, ec)) {
                            found = cand.string();
                            break;
                        }
                    }
                    if (!found.empty()) break;
                }
                if (!found.empty()) break;
            }
            icons.push_back(std::move(found));
        }
        return icons;
    }

    const std::vector<std::string>& bases() const { return bases_; }

private:
    std::vector<std::string> bases_;
    std::map<std::string, std::optional<ThemeShelf>> cache_;
};

uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

std::string pointerUrl(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in.is_open()) return {};
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.size() < 16 || readLe32(data.data()) != kXcursorMagic) return {};
    const uint32_t hdrSize = readLe32(data.data() + 4);
    const uint32_t nToc = readLe32(data.data() + 12);
    if (hdrSize < 16 || nToc == 0 || nToc > kMaxPointerToc || data.size() < hdrSize + nToc * 12ULL) return {};

    uint32_t bestOffset = 0;
    int bestDiff = 1 << 30;
    for (uint32_t i = 0; i < nToc; ++i) {
        const size_t off = hdrSize + i * 12ULL;
        const uint32_t type = readLe32(data.data() + off);
        const uint32_t subtype = readLe32(data.data() + off + 4);
        const uint32_t pos = readLe32(data.data() + off + 8);
        if (type != kXcursorImage) continue;
        const int diff = std::abs(static_cast<int>(subtype) - kPreviewSize);
        if (bestOffset == 0 || diff < bestDiff) {
            bestDiff = diff;
            bestOffset = pos;
        }
    }
    if (bestOffset == 0 || data.size() < static_cast<size_t>(bestOffset) + 36) return {};
    const uint8_t* imgHdr = data.data() + bestOffset;
    const uint32_t w = readLe32(imgHdr + 16);
    const uint32_t h = readLe32(imgHdr + 20);
    if (w == 0 || h == 0 || w > kMaxPointerSide || h > kMaxPointerSide) return {};
    const size_t pixBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4ULL;
    if (data.size() < static_cast<size_t>(bestOffset) + 36 + pixBytes) return {};

    QImage img(static_cast<int>(w), static_cast<int>(h), QImage::Format_ARGB32_Premultiplied);
    const uint8_t* src = imgHdr + 36;
    for (uint32_t y = 0; y < h; ++y) {
        std::memcpy(img.scanLine(static_cast<int>(y)), src + y * w * 4ULL, w * 4ULL);
    }
    QByteArray pngBytes;
    QBuffer buf(&pngBytes);
    buf.open(QIODevice::WriteOnly);
    if (!img.save(&buf, "PNG")) return {};
    return "data:image/png;base64," + pngBytes.toBase64().toStdString();
}

std::string cursorByNames(IconLibrary& lib, const std::string& name, const std::vector<std::string>& names, int depth) {
    if (depth <= 0 || name.empty() || name.find('/') != std::string::npos) return {};
    for (const auto& base : lib.bases()) {
        for (const auto& f : names) {
            if (auto u = pointerUrl(fs::path(base) / name / "cursors" / f); !u.empty()) return u;
        }
    }
    if (const ThemeShelf* sh = lib.shelf(name)) {
        for (const auto& parent : sh->inherits) {
            if (auto u = cursorByNames(lib, parent, names, depth - 1); !u.empty()) return u;
        }
    }
    return {};
}

std::vector<int> cursorSizes(IconLibrary& lib, const std::string& name, int depth) {
    if (depth <= 0 || name.empty() || name.find('/') != std::string::npos) return {};
    for (const auto& base : lib.bases()) {
        for (const auto* file : {"left_ptr", "default", "arrow"}) {
            std::ifstream input(fs::path(base) / name / "cursors" / file, std::ios::binary);
            std::array<uint8_t, 16> header{};
            if (!input.read(reinterpret_cast<char*>(header.data()), header.size())) continue;
            if (readLe32(header.data()) != kXcursorMagic) continue;
            const auto count = readLe32(header.data() + 12);
            const auto offset = readLe32(header.data() + 4);
            if (count == 0 || count > kMaxPointerToc || offset < 16) continue;
            input.seekg(offset);
            std::set<int> sizes;
            for (uint32_t i = 0; i < count; ++i) {
                std::array<uint8_t, 12> toc{};
                if (!input.read(reinterpret_cast<char*>(toc.data()), toc.size())) break;
                const auto size = readLe32(toc.data() + 4);
                if (readLe32(toc.data()) == kXcursorImage && size > 0 && size <= kMaxPointerSide)
                    sizes.insert(static_cast<int>(size));
            }
            if (!sizes.empty()) return {sizes.begin(), sizes.end()};
        }
    }
    if (auto* shelf = lib.shelf(name)) {
        for (const auto& parent : shelf->inherits) {
            auto sizes = cursorSizes(lib, parent, depth - 1);
            if (!sizes.empty()) return sizes;
        }
    }
    return {};
}

bool hasCursorDir(const fs::path& dir) {
    std::error_code ec;
    return fs::is_directory(dir / "cursors", ec);
}

bool unpackSource(const fs::path& src, const fs::path& staging, std::string& errOut) {
    std::error_code ec;
    if (fs::is_directory(src, ec)) {
        const fs::path dst = staging / src.filename();
        fs::copy(src, dst, fs::copy_options::recursive, ec);
        if (ec) {
            errOut = "failed to copy folder: " + ec.message();
            return false;
        }
        return true;
    }
    if (!fs::is_regular_file(src, ec)) {
        errOut = "source not found";
        return false;
    }

    const std::string ext = src.extension().string();
    QProcess proc;
    if (ext == ".zip") {
        proc.start(QStringLiteral("unzip"),
                   {QStringLiteral("-q"), QString::fromStdString(src.string()),
                    QStringLiteral("-d"), QString::fromStdString(staging.string())});
    } else {
        proc.start(QStringLiteral("tar"),
                   {QStringLiteral("-xf"), QString::fromStdString(src.string()),
                    QStringLiteral("--no-same-owner"), QStringLiteral("-C"),
                    QString::fromStdString(staging.string())});
    }
    if (!proc.waitForFinished(60000) || proc.exitCode() != 0) {
        errOut = "failed to extract archive";
        return false;
    }
    return true;
}

bool installCommon(const Options& opts, const std::string& source, bool replace, bool cursorsOnly,
                   std::vector<std::string>& installedOut, LibraryError& errOut) {
    installedOut.clear();
    std::error_code ec;
    const fs::path iconsDir = defaultIconsDir();
    fs::create_directories(iconsDir, ec);
    const fs::path staging = iconsDir / (".dms-install-" + std::to_string(::getpid()));
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);

    auto cleanup = [&]() { fs::remove_all(staging, ec); };
    std::string unpackErr;
    if (!unpackSource(fs::path(source), staging, unpackErr)) {
        cleanup();
        errOut = {"bad-source", {}, unpackErr};
        return false;
    }

    // Find candidate theme roots at depth 1 (or depth 2 if wrapped in a single parent dir).
    std::vector<fs::path> candidates;
    auto isThemeDir = [&](const fs::path& p) {
        const std::string name = p.filename().string();
        if (isReservedName(name)) return false;
        return cursorsOnly ? hasCursorDir(p) : fs::is_regular_file(p / "index.theme", ec);
    };
    if (isThemeDir(staging)) {
        candidates.push_back(staging);
    } else {
        for (const auto& entry : fs::directory_iterator(staging, ec)) {
            if (!entry.is_directory(ec)) continue;
            if (isThemeDir(entry.path())) {
                candidates.push_back(entry.path());
            } else {
                for (const auto& sub : fs::directory_iterator(entry.path(), ec)) {
                    if (sub.is_directory(ec) && isThemeDir(sub.path())) {
                        candidates.push_back(sub.path());
                    }
                }
            }
        }
    }

    if (candidates.empty()) {
        cleanup();
        errOut = {"no-theme", {}, cursorsOnly ? "no cursor theme found in source" : "no icon theme found in source"};
        return false;
    }

    if (!replace) {
        std::vector<std::string> conflicts;
        for (const auto& c : candidates) {
            const std::string name = c.filename().string();
            if (fs::exists(iconsDir / name, ec)) conflicts.push_back(name);
        }
        if (!conflicts.empty()) {
            cleanup();
            errOut = {"exists", std::move(conflicts), "theme already exists"};
            return false;
        }
    }

    for (const auto& c : candidates) {
        const std::string name = c.filename().string();
        const fs::path dst = iconsDir / name;
        fs::remove_all(dst, ec);
        fs::rename(c, dst, ec);
        if (ec) {
            cleanup();
            errOut = {"bad-source", {}, "failed to install " + name + ": " + ec.message()};
            return false;
        }
        installedOut.push_back(name);
    }
    cleanup();
    (void)opts;
    return true;
}

bool removeCommon(const std::string& name, const std::vector<std::string>& inUse, LibraryError& errOut) {
    if (isReservedName(name) || name.find('/') != std::string::npos) {
        errOut = {"not-removable", {name}, "cannot remove reserved theme"};
        return false;
    }
    if (std::find(inUse.begin(), inUse.end(), name) != inUse.end()) {
        errOut = {"in-use", {name}, "theme is currently in use"};
        return false;
    }
    std::error_code ec;
    const fs::path target = fs::path(defaultIconsDir()) / name;
    if (!fs::exists(target, ec)) {
        errOut = {"not-removable", {name}, "theme is not installed in user icons directory"};
        return false;
    }
    fs::remove_all(target, ec);
    if (ec) {
        errOut = {"not-removable", {name}, "failed to remove theme: " + ec.message()};
        return false;
    }
    return true;
}

bool isFolderSvgName(std::string_view fname) {
    return fname.size() > 4 && fname.substr(fname.size() - 4) == ".svg" &&
           (fname.rfind("folder", 0) == 0 || fname.rfind("inode-directory", 0) == 0);
}

void replaceAllInPlace(std::string& s, std::string_view from, std::string_view to) {
    if (from.empty() || from == to) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

}  // namespace

std::string defaultIconsDir() {
    return (fs::path(xdgDataHome()) / "icons").string();
}

std::vector<std::string> defaultBaseDirs() {
    std::vector<std::string> dirs;
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        dirs.push_back((fs::path(home) / ".icons").string());
    }
    dirs.push_back(defaultIconsDir());
    const char* xdgDirs = std::getenv("XDG_DATA_DIRS");
    const std::string raw = (xdgDirs != nullptr && xdgDirs[0] != '\0') ? xdgDirs : "/usr/local/share:/usr/share";
    std::istringstream iss(raw);
    std::string tok;
    while (std::getline(iss, tok, ':')) {
        if (!tok.empty()) dirs.push_back((fs::path(tok) / "icons").string());
    }
    return dirs;
}

bool validateAppStyle(const std::string& style, std::string& errOut) {
    if (style.empty() || style == "color" || style == "tinted" || style == "themed" || style == "monochrome" || style == "glass") {
        return true;
    }
    errOut = "invalid app style: " + style;
    return false;
}

bool validateFileStyle(const std::string& style, std::string& errOut) {
    if (style.empty() || style == "standard" || style == "color") {
        return true;
    }
    errOut = "invalid file style: " + style;
    return false;
}

std::vector<ThemeInfo> listThemes(const Options&) {
    IconLibrary lib(defaultBaseDirs());
    const std::string userDir = defaultIconsDir();
    std::vector<ThemeInfo> out;
    std::set<std::string> seen;
    std::error_code ec;

    for (const auto& base : lib.bases()) {
        for (const auto& entry : fs::directory_iterator(base, ec)) {
            if (!entry.is_directory(ec)) continue;
            const std::string name = entry.path().filename().string();
            if (isReservedName(name) || seen.count(name)) continue;
            if (!fs::is_regular_file(entry.path() / "index.theme", ec)) continue;
            seen.insert(name);
            out.push_back(ThemeInfo{
                .name = name,
                .removable = (base == userDir),
                .icons = lib.previewIcons(name),
            });
        }
    }
    return out;
}

std::vector<CursorInfo> listCursors(const Options&) {
    IconLibrary lib(defaultBaseDirs());
    const std::string userDir = defaultIconsDir();
    std::vector<CursorInfo> out;
    std::set<std::string> seen;
    std::error_code ec;

    static const std::vector<std::vector<std::string>> kStates = {
        {"left_ptr", "default", "arrow"},
        {"hand2", "pointer", "pointing_hand", "hand1"},
        {"xterm", "text", "ibeam"},
        {"left_ptr_watch", "progress", "watch", "wait"},
        {"crosshair", "cross", "tcross"},
        {"fleur", "move", "all-scroll", "grab"},
        {"sb_h_double_arrow", "ew-resize", "h_double_arrow"},
        {"sb_v_double_arrow", "ns-resize", "v_double_arrow"},
        {"not-allowed", "crossed_circle", "no-drop"},
    };

    for (const auto& base : lib.bases()) {
        for (const auto& entry : fs::directory_iterator(base, ec)) {
            if (!entry.is_directory(ec)) continue;
            const std::string name = entry.path().filename().string();
            if (seen.count(name) || !hasCursorDir(entry.path())) continue;
            seen.insert(name);

            const std::string ptr = cursorByNames(lib, name, kStates[0], 4);
            std::vector<std::string> previews;
            if (!ptr.empty()) previews.push_back(ptr);
            for (size_t i = 1; i < kStates.size(); ++i) {
                if (auto u = cursorByNames(lib, name, kStates[i], 4); !u.empty()) {
                    previews.push_back(std::move(u));
                }
            }
            out.push_back(CursorInfo{
                .name = name,
                .removable = (base == userDir),
                .pointer = ptr,
                .cursors = std::move(previews),
                .sizes = fs::exists(entry.path() / "hyprcursor", ec) || fs::exists(entry.path() / "hyprcursors", ec)
                         ? std::vector<int>{} : cursorSizes(lib, name, 4),
            });
        }
    }
    return out;
}

bool installTheme(const Options& opts, const std::string& source, bool replace,
                  std::vector<std::string>& installedOut, LibraryError& errOut) {
    return installCommon(opts, source, replace, false, installedOut, errOut);
}

bool removeTheme(const Options&, const std::string& name, const std::vector<std::string>& inUse,
                 LibraryError& errOut) {
    return removeCommon(name, inUse, errOut);
}

bool installCursor(const Options& opts, const std::string& source, bool replace,
                   std::vector<std::string>& installedOut, LibraryError& errOut) {
    return installCommon(opts, source, replace, true, installedOut, errOut);
}

bool removeCursor(const Options&, const std::string& name, const std::vector<std::string>& inUse,
                  LibraryError& errOut) {
    return removeCommon(name, inUse, errOut);
}

ProbeResult probeTheme(const Options& opts) {
    const std::string base = stripOverlaySuffix(opts.iconTheme);
    if (base.empty() || base == "System Default") {
        return {false, "system-default", "No icon theme is selected"};
    }
    if (base == "dux-icons") {
        const auto generator = findDuxIconsExecutable();
        if (generator.isEmpty()) {
            if (lastBuiltDuxIcons(opts.stateDir, defaultIconsDir())) return {true, "self-colored", {}};
            return {false, "no-generator", "The dux-icons command is not installed"};
        }
        return {true, "self-built", {}};
    }
    IconLibrary lib(defaultBaseDirs());
    const ThemeShelf* sh = lib.shelf(base);
    if (sh == nullptr) {
        return {false, "not-found", "Icon theme is not installed"};
    }
    std::error_code ec;
    for (const auto& d : sh->dirs) {
        const fs::path dirPath = sh->dir / d;
        if (!fs::is_directory(dirPath, ec)) continue;
        for (const auto& f : fs::directory_iterator(dirPath, ec)) {
            if (f.is_regular_file(ec) && isFolderSvgName(f.path().filename().string())) {
                return {true, "supported", {}};
            }
        }
    }
    return {false, "no-colored-folders", "Icon theme has no folder icons that can be recolored"};
}

bool runIconFolders(const Options& opts, bool clearAll, ApplyState& stateOut, std::string& errOut) {
    std::error_code ec;
    const fs::path iconsDir = defaultIconsDir();
    const fs::path statePath = fs::path(opts.stateDir) / "icon-folders.json";

    auto removeOverlays = [&](std::string_view keepName) {
        for (const auto& entry : fs::directory_iterator(iconsDir, ec)) {
            if (!entry.is_directory(ec)) continue;
            const std::string n = entry.path().filename().string();
            if (isOverlayName(n) && n != keepName) {
                fs::remove_all(entry.path(), ec);
            }
        }
    };

    if (clearAll) {
        removeOverlays({});
        fs::remove(statePath, ec);
        stateOut = ApplyState{};
        return true;
    }

    const std::string base = stripOverlaySuffix(opts.iconTheme);
    if (base.empty() || base == "System Default") {
        removeOverlays({});
        fs::remove(statePath, ec);
        stateOut = ApplyState{};
        return true;
    }

    const auto generator = base == "dux-icons" ? findDuxIconsExecutable() : QString{};
    if (base == "dux-icons" && generator.isEmpty()) {
        if (auto installed = lastBuiltDuxIcons(opts.stateDir, iconsDir)) {
            stateOut = std::move(*installed);
            return true;
        }
        errOut = "Dux Icons generation requires the dux-icons executable";
        return false;
    }

    // Load primary/secondary colors from dms-colors.json
    const fs::path colorsPath = fs::path(opts.stateDir) / "dms-colors.json";
    std::ifstream cin(colorsPath);
    if (!cin.is_open()) {
        errOut = "dms-colors.json not found in " + opts.stateDir;
        return false;
    }
    std::string rawColors((std::istreambuf_iterator<char>(cin)), std::istreambuf_iterator<char>());
    auto cdoc = ipc::JsonDoc::parse(rawColors);
    if (!cdoc.valid() || !yyjson_is_obj(cdoc.root())) {
        errOut = "invalid dms-colors.json";
        return false;
    }
    const char* modeKey = (opts.mode == "light") ? "light" : "dark";
    yyjson_val* colorsObj = yyjson_obj_get(cdoc.root(), "colors");
    yyjson_val* modeObj = colorsObj ? yyjson_obj_get(colorsObj, modeKey) : nullptr;
    if (modeObj == nullptr) {
        errOut = "missing colors for mode";
        return false;
    }
    const std::string front(ipc::json::getStr(modeObj, "primary").value_or("#89b4fa"));
    const std::string back(ipc::json::getStr(modeObj, "primary_container").value_or("#45475a"));
    const std::string glyph(ipc::json::getStr(modeObj, "on_primary_container").value_or("#cdd6f4"));

    if (base == "dux-icons") {
        if (!validateAppStyle(opts.appStyle, errOut) || !validateFileStyle(opts.fileStyle, errOut)) return false;
        if (opts.ownTile != "auto" && opts.ownTile != "deep" && opts.ownTile != "theme") {
            errOut = "own-tile must be auto, deep or theme";
            return false;
        }
        QStringList args = {"--name", "Dux Icons", "--tile", QString::fromStdString(front),
                            "--glyph", QString::fromStdString(glyph), "--back", QString::fromStdString(back),
                            "--app-style", QString::fromStdString(opts.appStyle),
                            "--files-style", QString::fromStdString(opts.fileStyle),
                            "--own-tile", QString::fromStdString(opts.ownTile),
                            opts.gradient ? "--gradient" : "--no-gradient"};
        if (!opts.shape.empty()) args << "--shape" << QString::fromStdString(opts.shape);
        if (opts.ownTone >= 0) args << "--own-tone" << QString::number(std::clamp(opts.ownTone, 0, 100));
        if (opts.noHighlight) args << "--no-highlight";
        if (opts.noInitials) args << "--no-initials";
        if (opts.shadow) args << "--shadow";
        if (opts.finishStrength >= 0) args << "--finish-strength" << QString::number(std::clamp(opts.finishStrength, 0, 100));
        const auto version = QFileInfo(generator).lastModified().toMSecsSinceEpoch();
        const auto key = QCryptographicHash::hash((args.join('\n') + QString::number(version)).toUtf8(),
                                                QCryptographicHash::Sha256).toHex().toStdString();
        const auto applied = base + "-dms-" + key.substr(0, 8);
        const auto output = iconsDir / applied;
        if (!fs::exists(output / "index.theme", ec)) {
            fs::create_directories(iconsDir, ec);
            const auto staging = iconsDir / (".dms-icons-" + std::to_string(getpid()));
            fs::remove_all(staging, ec);
            args << "--out" << QString::fromStdString(staging.string());
            QProcess process;
            process.start(generator, args);
            if (!process.waitForFinished(120000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0
                || !fs::exists(staging / "index.theme", ec)) {
                process.kill();
                process.waitForFinished(1000);
                errOut = "Dux Icons generation failed: " + process.readAllStandardError().toStdString();
                fs::remove_all(staging, ec);
                return false;
            }
            fs::rename(staging, output, ec);
            if (ec) {
                errOut = "failed to publish Dux Icons: " + ec.message();
                fs::remove_all(staging, ec);
                return false;
            }
        }
        stateOut = ApplyState{.base = base, .applied = applied, .inputs = key, .dir = output.string(),
                              .icons = {}, .bare = false, .key = key};
        fs::create_directories(statePath.parent_path(), ec);
        std::ofstream state(statePath);
        state << serializeApplyStateJson(stateOut);
        if (!state) { errOut = "failed to write icon state"; return false; }
        removeOverlays(applied);
        return true;
    }

    IconLibrary lib(defaultBaseDirs());
    const ThemeShelf* sh = lib.shelf(base);
    if (sh == nullptr) {
        removeOverlays({});
        fs::remove(statePath, ec);
        stateOut = ApplyState{};
        return true;
    }

    const std::string inputKey = base + "|" + opts.mode + "|" + front + "|" + back + "|" + glyph;
    const std::string inputsHash = QCryptographicHash::hash(
        QByteArray::fromStdString(inputKey), QCryptographicHash::Sha256).toHex().toStdString();
    const std::string applied = base + "-dms-" + inputsHash.substr(0, 8);
    const fs::path overlayDir = iconsDir / applied;

    removeOverlays(applied);

    std::vector<std::pair<std::string, std::string>> writtenIcons;
    std::vector<std::string> overlayDirs;

    fs::create_directories(overlayDir, ec);
    for (const auto& d : sh->dirs) {
        const fs::path srcDir = sh->dir / d;
        if (!fs::is_directory(srcDir, ec)) continue;
        std::vector<fs::path> svgs;
        for (const auto& f : fs::directory_iterator(srcDir, ec)) {
            if (f.is_regular_file(ec) && isFolderSvgName(f.path().filename().string())) {
                svgs.push_back(f.path());
            }
        }
        if (svgs.empty()) continue;
        overlayDirs.push_back(d);
        fs::create_directories(overlayDir / d, ec);
        for (const auto& svgPath : svgs) {
            std::ifstream sin(svgPath);
            if (!sin.is_open()) continue;
            std::string svg((std::istreambuf_iterator<char>(sin)), std::istreambuf_iterator<char>());
            // Recolor common Breeze/Papirus/Adwaita folder palette hex tokens.
            for (const char* c : {"#5294e2", "#4877b1", "#3daee9", "#3584e4", "#1d99f3"}) {
                replaceAllInPlace(svg, c, front);
            }
            for (const char* c : {"#3c71b1", "#2b5b94", "#1b5e91", "#1c71d8"}) {
                replaceAllInPlace(svg, c, back);
            }
            for (const char* c : {"#1d344f", "#ffffff", "#eff0f1"}) {
                replaceAllInPlace(svg, c, glyph);
            }
            const fs::path dstSvg = overlayDir / d / svgPath.filename();
            std::ofstream sout(dstSvg, std::ios::binary | std::ios::trunc);
            sout.write(svg.data(), static_cast<std::streamsize>(svg.size()));
            writtenIcons.emplace_back(svgPath.stem().string(), (fs::path(d) / svgPath.filename()).string());
        }
    }

    if (writtenIcons.empty()) {
        fs::remove_all(overlayDir, ec);
        fs::remove(statePath, ec);
        stateOut = ApplyState{};
        return true;
    }

    // Write minimal index.theme inheriting base
    {
        std::ofstream idxOut(overlayDir / "index.theme", std::ios::trunc);
        idxOut << "[Icon Theme]\nName=" << applied << "\nInherits=" << base << "\nDirectories=";
        for (size_t i = 0; i < overlayDirs.size(); ++i) {
            if (i > 0) idxOut << ",";
            idxOut << overlayDirs[i];
        }
        idxOut << "\n\n";
        for (const auto& d : overlayDirs) {
            idxOut << "[" << d << "]\nSize=48\nContext=Places\nType=Scalable\n";
        }
    }

    if (const QString gtkCache = QStandardPaths::findExecutable(QStringLiteral("gtk-update-icon-cache"));
        !gtkCache.isEmpty()) {
        QProcess proc;
        proc.start(gtkCache, {QStringLiteral("-f"), QStringLiteral("-q"), QString::fromStdString(overlayDir.string())});
        proc.waitForFinished(5000);
    }

    stateOut = ApplyState{
        .base = base,
        .applied = applied,
        .inputs = inputsHash,
        .dir = overlayDir.string(),
        .icons = std::move(writtenIcons),
        .bare = false,
        .key = {},
    };

    fs::create_directories(statePath.parent_path(), ec);
    const std::string json = serializeApplyStateJson(stateOut);
    std::ofstream stOut(statePath, std::ios::binary | std::ios::trunc);
    stOut.write(json.data(), static_cast<std::streamsize>(json.size()));
    return true;
}

std::string serializeLibraryJson(const std::vector<ThemeInfo>& themes, const std::vector<CursorInfo>& cursors) {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();

    yyjson_mut_val* tArr = doc.newArr();
    for (const auto& t : themes) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addStr(obj, "name", t.name);
        doc.addBool(obj, "removable", t.removable);
        yyjson_mut_val* iArr = doc.newArr();
        for (const auto& ic : t.icons) doc.arrAddStr(iArr, ic);
        doc.addVal(obj, "icons", iArr);
        doc.arrAddVal(tArr, obj);
    }
    doc.addVal(root, "themes", tArr);

    yyjson_mut_val* cArr = doc.newArr();
    for (const auto& c : cursors) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addStr(obj, "name", c.name);
        doc.addBool(obj, "removable", c.removable);
        doc.addStr(obj, "pointer", c.pointer);
        if (!c.cursors.empty()) {
            yyjson_mut_val* pArr = doc.newArr();
            for (const auto& p : c.cursors) doc.arrAddStr(pArr, p);
            doc.addVal(obj, "cursors", pArr);
        }
        if (!c.sizes.empty()) {
            auto* sizes = doc.newArr();
            for (int size : c.sizes) yyjson_mut_arr_add_int(doc.raw(), sizes, size);
            doc.addVal(obj, "sizes", sizes);
        }
        doc.arrAddVal(cArr, obj);
    }
    doc.addVal(root, "cursors", cArr);
    return doc.toNdjson();
}

std::string serializeThemesResultJson(const std::vector<std::string>& themes) {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& t : themes) doc.arrAddStr(arr, t);
    doc.addVal(root, "themes", arr);
    return doc.toNdjson();
}

std::string serializeLibraryErrorJson(const LibraryError& err) {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addStr(root, "code", err.code);
    if (!err.themes.empty()) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& t : err.themes) doc.arrAddStr(arr, t);
        doc.addVal(root, "themes", arr);
    }
    doc.addStr(root, "error", err.reason);
    return doc.toNdjson();
}

std::string serializeProbeJson(const ProbeResult& p) {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addBool(root, "supported", p.supported);
    doc.addStr(root, "code", p.code);
    doc.addStr(root, "reason", p.reason);
    return doc.toNdjson();
}

std::string serializeApplyStateJson(const ApplyState& st) {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addStr(root, "base", st.base);
    doc.addStr(root, "applied", st.applied);
    doc.addStr(root, "inputs", st.inputs);
    doc.addStr(root, "dir", st.dir);
    yyjson_mut_val* icons = doc.newObj();
    for (const auto& [k, v] : st.icons) {
        yyjson_mut_obj_add(icons,
                           yyjson_mut_strcpy(doc.raw(), k.c_str()),
                           yyjson_mut_strncpy(doc.raw(), v.data(), v.size()));
    }
    doc.addVal(root, "icons", icons);
    if (st.bare) doc.addBool(root, "bare", true);
    if (!st.key.empty()) doc.addStr(root, "key", st.key);
    return doc.toNdjson();
}

}  // namespace dms::iconfolders
