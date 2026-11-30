#include "cli/profile_commands.hpp"

#include "ipc/json_codec.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QProcess>
#include <QUuid>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::cli {

namespace {

constexpr size_t kMaxEntries = 64;
constexpr int64_t kMaxProfileBytes = 8LL << 20;
constexpr int64_t kMaxFileBytes = 128LL << 20;
constexpr int64_t kMaxTotalBytes = 512LL << 20;
constexpr const char* kProfileFile = "profile.json";
constexpr const char* kWallpaperPart = "wallpapers/";

std::string xdgConfigHome() {
    if (const char* p = std::getenv("XDG_CONFIG_HOME"); p != nullptr && p[0] != '\0') return p;
    if (const char* h = std::getenv("HOME"); h != nullptr && h[0] != '\0') return std::string(h) + "/.config";
    return "/tmp";
}

std::string xdgDataHome() {
    if (const char* p = std::getenv("XDG_DATA_HOME"); p != nullptr && p[0] != '\0') return p;
    if (const char* h = std::getenv("HOME"); h != nullptr && h[0] != '\0') return std::string(h) + "/.local/share";
    return "/tmp";
}

fs::path profilesDir() {
    return fs::path(xdgConfigHome()) / "dms" / "profiles";
}

fs::path wallpapersDir() {
    return fs::path(xdgDataHome()) / "dms" / "wallpapers";
}

bool isValidId(std::string_view id) {
    if (id.empty()) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '_' || c == '-';
    });
}

bool isPreviewName(std::string_view s) {
    return s == "preview.png" || s == "preview.jpg" || s == "preview.jpeg" || s == "preview.webp";
}

bool isMediaExt(const fs::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static constexpr std::array<const char*, 15> kExts = {
        ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".webp", ".jxl", ".avif",
        ".heif", ".exr", ".svg", ".mp4", ".webm", ".mkv", ".mov"};
    return std::find(kExts.begin(), kExts.end(), ext) != kExts.end();
}

std::string sha256Prefix12(const fs::path& path, std::string& errOut) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        errOut = "file not readable";
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    std::array<char, 65536> buf{};
    while (in.good()) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize n = in.gcount();
        if (n > 0) {
            hash.addData(QByteArrayView(buf.data(), static_cast<qsizetype>(n)));
        }
    }
    return hash.result().toHex().left(12).toStdString();
}

std::string sanitizeFilename(std::string_view base) {
    std::string out;
    out.reserve(base.size());
    for (unsigned char c : base) {
        if (std::isalnum(c) != 0 || c == '_' || c == '.' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.size() > 242) {
        const size_t dot = out.rfind('.');
        const std::string ext = (dot != std::string::npos && out.size() - dot < 32) ? out.substr(dot) : std::string{};
        out = out.substr(0, 242 - ext.size()) + ext;
    }
    return out;
}

bool hasControlChar(std::string_view s) {
    return std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

bool checkNoControlChars(yyjson_mut_val* val, const std::string& path, std::string& errOut) {
    if (val == nullptr) return true;
    if (yyjson_mut_is_str(val)) {
        const std::string_view s(yyjson_mut_get_str(val), yyjson_mut_get_len(val));
        if (hasControlChar(s)) {
            errOut = path + " contains a control character";
            return false;
        }
    } else if (yyjson_mut_is_obj(val)) {
        yyjson_mut_obj_iter it = yyjson_mut_obj_iter_with(val);
        yyjson_mut_val* k = nullptr;
        while ((k = yyjson_mut_obj_iter_next(&it)) != nullptr) {
            const std::string_view ks(yyjson_mut_get_str(k), yyjson_mut_get_len(k));
            if (hasControlChar(ks)) {
                errOut = path + " has a key with a control character";
                return false;
            }
            if (!checkNoControlChars(yyjson_mut_obj_iter_get_val(k), path + "." + std::string(ks), errOut)) {
                return false;
            }
        }
    } else if (yyjson_mut_is_arr(val)) {
        size_t idx = 0, max = 0;
        yyjson_mut_val* item = nullptr;
        yyjson_mut_arr_foreach(val, idx, max, item) {
            if (!checkNoControlChars(item, path + "." + std::to_string(idx), errOut)) {
                return false;
            }
        }
    }
    return true;
}

void blankKeyRecursive(yyjson_mut_val* val, std::string_view key, yyjson_mut_doc* doc) {
    if (val == nullptr) return;
    if (yyjson_mut_is_obj(val)) {
        yyjson_mut_obj_iter it = yyjson_mut_obj_iter_with(val);
        yyjson_mut_val* k = nullptr;
        while ((k = yyjson_mut_obj_iter_next(&it)) != nullptr) {
            yyjson_mut_val* v = yyjson_mut_obj_iter_get_val(k);
            if (std::string_view(yyjson_mut_get_str(k), yyjson_mut_get_len(k)) == key) {
                yyjson_mut_obj_replace(val, k, yyjson_mut_str(doc, ""));
            } else {
                blankKeyRecursive(v, key, doc);
            }
        }
    } else if (yyjson_mut_is_arr(val)) {
        size_t idx = 0, max = 0;
        yyjson_mut_val* item = nullptr;
        yyjson_mut_arr_foreach(val, idx, max, item) {
            blankKeyRecursive(item, key, doc);
        }
    }
}

bool isBuiltinWidget(std::string_view t) {
    static constexpr std::array<const char*, 8> kBuiltin = {
        "desktopClock", "systemMonitor", "lockDate", "lockAuth",
        "lockNotifications", "lockStatus", "lockPower", "greeterSession"};
    return std::find(kBuiltin.begin(), kBuiltin.end(), t) != kBuiltin.end();
}

void stripUnshared(yyjson_mut_val* root, yyjson_mut_doc* doc) {
    yyjson_mut_obj_remove_str(root, "pluginSettings");
    if (yyjson_mut_val* settings = yyjson_mut_obj_get(root, "settings"); settings && yyjson_mut_is_obj(settings)) {
        yyjson_mut_obj_remove_str(settings, "builtInPluginSettings");
        for (const char* wk : {"desktopWidgetInstances", "lockScreenWidgetInstances"}) {
            yyjson_mut_val* arr = yyjson_mut_obj_get(settings, wk);
            if (arr != nullptr && yyjson_mut_is_arr(arr)) {
                yyjson_mut_val* filtered = yyjson_mut_arr(doc);
                size_t idx = 0, max = 0;
                yyjson_mut_val* w = nullptr;
                yyjson_mut_arr_foreach(arr, idx, max, w) {
                    yyjson_mut_val* wt = yyjson_mut_is_obj(w) ? yyjson_mut_obj_get(w, "widgetType") : nullptr;
                    if (wt != nullptr && yyjson_mut_is_str(wt) &&
                        isBuiltinWidget(std::string_view(yyjson_mut_get_str(wt), yyjson_mut_get_len(wt)))) {
                        yyjson_mut_arr_append(filtered, w);
                    }
                }
                yyjson_mut_obj_replace(settings, yyjson_mut_str(doc, wk), filtered);
            }
        }
        blankKeyRecursive(settings, "trashCustomCommand", doc);
        blankKeyRecursive(settings, "launcherLogoCustomPath", doc);
    }
    if (yyjson_mut_val* groups = yyjson_mut_obj_get(root, "groups"); groups && yyjson_mut_is_arr(groups)) {
        yyjson_mut_val* filtered = yyjson_mut_arr(doc);
        size_t idx = 0, max = 0;
        yyjson_mut_val* g = nullptr;
        yyjson_mut_arr_foreach(groups, idx, max, g) {
            if (yyjson_mut_is_str(g) &&
                std::string_view(yyjson_mut_get_str(g), yyjson_mut_get_len(g)) != "plugins") {
                yyjson_mut_arr_append(filtered, g);
            }
        }
        yyjson_mut_obj_replace(root, yyjson_mut_str(doc, "groups"), filtered);
    }
}

bool validateParsedProfile(yyjson_mut_val* root, std::string& errOut) {
    if (root == nullptr || !yyjson_mut_is_obj(root)) {
        errOut = "profile.json is not an object";
        return false;
    }
    if (yyjson_mut_val* ver = yyjson_mut_obj_get(root, "version")) {
        if (!yyjson_mut_is_num(ver) || yyjson_mut_get_num(ver) > 1.0) {
            errOut = "unsupported profile version";
            return false;
        }
    }
    yyjson_mut_val* name = yyjson_mut_obj_get(root, "name");
    if (name == nullptr || !yyjson_mut_is_str(name) || yyjson_mut_get_len(name) == 0) {
        errOut = "profile has no name";
        return false;
    }
    yyjson_mut_val* groups = yyjson_mut_obj_get(root, "groups");
    if (groups == nullptr || !yyjson_mut_is_arr(groups)) {
        errOut = "profile groups are not a list";
        return false;
    }
    for (const auto& [sec, verKey] : std::array<std::pair<const char*, const char*>, 2>{
             {{"settings", "configVersion"}, {"session", "sessionConfigVersion"}}}) {
        yyjson_mut_val* s = yyjson_mut_obj_get(root, sec);
        if (s != nullptr && yyjson_mut_is_obj(s) && yyjson_mut_obj_size(s) > 0) {
            yyjson_mut_val* v = yyjson_mut_obj_get(root, verKey);
            if (v == nullptr || !yyjson_mut_is_num(v) || yyjson_mut_get_num(v) <= 0.0) {
                errOut = std::string("profile has ") + sec + " but no " + verKey;
                return false;
            }
        }
    }
    return checkNoControlChars(root, "profile", errOut);
}

struct FileKeyDef {
    const char* section;
    const char* key;
    bool isMap;
};

constexpr std::array<FileKeyDef, 7> kFileKeys = {{
    {"settings", "lockScreenWallpaperPath", false},
    {"session", "wallpaperPath", false},
    {"session", "wallpaperPathLight", false},
    {"session", "wallpaperPathDark", false},
    {"session", "monitorWallpapers", true},
    {"session", "monitorWallpapersLight", true},
    {"session", "monitorWallpapersDark", true},
}};

template <typename Fn>
bool rewriteFileKeys(yyjson_mut_val* root, yyjson_mut_doc* doc, Fn&& fn, std::string& errOut) {
    for (const auto& fk : kFileKeys) {
        yyjson_mut_val* sec = yyjson_mut_obj_get(root, fk.section);
        if (sec == nullptr || !yyjson_mut_is_obj(sec)) continue;
        yyjson_mut_val* val = yyjson_mut_obj_get(sec, fk.key);
        if (val == nullptr) continue;
        if (!fk.isMap) {
            if (yyjson_mut_is_str(val)) {
                const std::string s(yyjson_mut_get_str(val), yyjson_mut_get_len(val));
                if (!s.empty()) {
                    std::string next = fn(fk.key, s, errOut);
                    if (!errOut.empty()) return false;
                    yyjson_mut_obj_replace(sec, yyjson_mut_str(doc, fk.key), yyjson_mut_strcpy(doc, next.c_str()));
                }
            }
        } else if (yyjson_mut_is_obj(val)) {
            yyjson_mut_obj_iter it = yyjson_mut_obj_iter_with(val);
            yyjson_mut_val* k = nullptr;
            while ((k = yyjson_mut_obj_iter_next(&it)) != nullptr) {
                yyjson_mut_val* mv = yyjson_mut_obj_iter_get_val(k);
                if (yyjson_mut_is_str(mv)) {
                    const std::string s(yyjson_mut_get_str(mv), yyjson_mut_get_len(mv));
                    if (!s.empty()) {
                        std::string next = fn(fk.key, s, errOut);
                        if (!errOut.empty()) return false;
                        yyjson_mut_obj_replace(val, k, yyjson_mut_strcpy(doc, next.c_str()));
                    }
                }
            }
        }
    }
    return true;
}

int cmdList(std::ostream& out, std::ostream& err) {
    const fs::path dir = profilesDir();
    std::error_code ec;
    if (!fs::exists(dir, ec)) return 0;

    struct Item {
        std::string id;
        std::string name;
        double created = 0.0;
    };
    std::vector<Item> items;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_directory(ec)) continue;
        const std::string id = entry.path().filename().string();
        if (!isValidId(id)) continue;
        std::ifstream in(entry.path() / kProfileFile);
        if (!in.is_open()) continue;
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto doc = ipc::JsonDoc::parse(raw);
        if (!doc.valid() || !yyjson_is_obj(doc.root())) continue;
        Item it;
        it.id = id;
        if (auto n = ipc::json::getStr(doc.root(), "name")) it.name.assign(*n);
        if (yyjson_val* cr = yyjson_obj_get(doc.root(), "created"); cr && yyjson_is_num(cr)) {
            it.created = yyjson_get_num(cr);
        }
        items.push_back(std::move(it));
    }
    if (ec) {
        err << "failed to read profiles: " << ec.message() << "\n";
        return 1;
    }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.created != b.created) return a.created < b.created;
        return a.id < b.id;
    });
    for (const auto& it : items) {
        out << it.id << "\t" << it.name << "\n";
    }
    return 0;
}

int cmdExport(const std::string& id, const std::string& outFile, std::ostream& out) {
    if (!isValidId(id)) {
        out << "invalid profile id \"" << id << "\"\n";
        return 1;
    }
    const fs::path profDir = profilesDir() / id;
    std::ifstream in(profDir / kProfileFile);
    if (!in.is_open()) {
        out << "failed to read profile\n";
        return 1;
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    yyjson_doc* imm = yyjson_read(raw.data(), raw.size(), 0);
    if (imm == nullptr) {
        out << "profile.json is not valid JSON\n";
        return 1;
    }
    yyjson_mut_doc* mdoc = yyjson_doc_mut_copy(imm, nullptr);
    yyjson_doc_free(imm);
    yyjson_mut_val* root = yyjson_mut_doc_get_root(mdoc);

    std::string errStr;
    if (!validateParsedProfile(root, errStr)) {
        yyjson_mut_doc_free(mdoc);
        out << errStr << "\n";
        return 1;
    }
    stripUnshared(root, mdoc);

    std::vector<std::string> warnings;
    std::string preview;
    int64_t budget = kMaxTotalBytes - kMaxProfileBytes;
    if (yyjson_mut_val* th = yyjson_mut_obj_get(root, "thumbnail"); th && yyjson_mut_is_str(th)) {
        const std::string ts(yyjson_mut_get_str(th), yyjson_mut_get_len(th));
        std::error_code ec;
        if (isPreviewName(ts) && fs::is_regular_file(profDir / ts, ec)) {
            preview = ts;
            budget -= static_cast<int64_t>(fs::file_size(profDir / ts, ec));
        }
    }

    std::map<std::string, fs::path> bundled;
    rewriteFileKeys(
        root, mdoc,
        [&](const char*, const std::string& value, std::string&) -> std::string {
            std::string file = value;
            if (file.rfind("file://", 0) == 0) file = file.substr(7);
            const fs::path fp(file);
            std::error_code ec;
            std::string reason;
            if (!fp.is_absolute()) {
                reason = "not an absolute path";
            } else if (!fs::exists(fp, ec)) {
                reason = "file not found";
            } else if (!fs::is_regular_file(fp, ec)) {
                reason = "not a regular file";
            } else if (!isMediaExt(fp)) {
                reason = "not an image or video";
            } else {
                const int64_t sz = static_cast<int64_t>(fs::file_size(fp, ec));
                if (sz > kMaxFileBytes) {
                    reason = "file too large";
                } else {
                    const std::string sum = sha256Prefix12(fp, reason);
                    if (reason.empty()) {
                        const std::string name =
                            std::string(kWallpaperPart) + sum + "-" + sanitizeFilename(fp.filename().string());
                        if (bundled.find(name) == bundled.end()) {
                            if (bundled.size() + 2 > kMaxEntries) {
                                reason = "too many files";
                            } else if (sz > budget) {
                                reason = "archive size limit reached";
                            } else {
                                budget -= sz;
                                bundled.emplace(name, fp);
                            }
                        }
                        if (reason.empty()) return name;
                    }
                }
            }
            warnings.push_back(value + " not bundled: " + reason);
            return value;
        },
        errStr);

    if (!preview.empty()) {
        yyjson_mut_obj_replace(root, yyjson_mut_str(mdoc, "thumbnail"), yyjson_mut_strcpy(mdoc, preview.c_str()));
    }

    size_t jsonLen = 0;
    char* jsonStr = yyjson_mut_write(mdoc, 0, &jsonLen);
    yyjson_mut_doc_free(mdoc);
    if (jsonStr == nullptr || static_cast<int64_t>(jsonLen) > kMaxProfileBytes) {
        if (jsonStr) std::free(jsonStr);
        out << "profile is too large to export\n";
        return 1;
    }

    std::error_code ec;
    const fs::path staging = fs::temp_directory_path(ec) / ("dms-export-" + std::to_string(::getpid()));
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);
    {
        std::ofstream pOut(staging / kProfileFile, std::ios::binary);
        pOut.write(jsonStr, static_cast<std::streamsize>(jsonLen));
    }
    std::free(jsonStr);

    if (!preview.empty()) {
        fs::copy_file(profDir / preview, staging / preview, fs::copy_options::overwrite_existing, ec);
    }
    if (!bundled.empty()) {
        fs::create_directories(staging / "wallpapers", ec);
        for (const auto& [name, src] : bundled) {
            fs::copy_file(src, staging / name, fs::copy_options::overwrite_existing, ec);
        }
    }

    const fs::path outPath = fs::absolute(fs::path(outFile), ec);
    QProcess tarProc;
    tarProc.setWorkingDirectory(QString::fromStdString(staging.string()));
    tarProc.start(QStringLiteral("tar"),
                  {QStringLiteral("-czf"), QString::fromStdString(outPath.string()), QStringLiteral(".")});
    const bool ok = tarProc.waitForFinished(60000) && tarProc.exitCode() == 0;
    fs::remove_all(staging, ec);
    if (!ok) {
        out << "failed to write archive: " << tarProc.readAllStandardError().trimmed().toStdString() << "\n";
        return 1;
    }
    for (const auto& w : warnings) {
        out << w << "\n";
    }
    return 0;
}

int cmdImport(const std::string& archiveFile, std::ostream& out) {
    std::error_code ec;
    const fs::path dir = profilesDir();
    fs::create_directories(dir, ec);
    const fs::path staging = dir / (".import-" + std::to_string(::getpid()));
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);

    auto fail = [&](const std::string& msg) -> int {
        fs::remove_all(staging, ec);
        out << msg << "\n";
        return 1;
    };

    // Validate archive entries before extracting.
    QProcess listProc;
    listProc.start(QStringLiteral("tar"), {QStringLiteral("-tzf"), QString::fromStdString(archiveFile)});
    if (!listProc.waitForFinished(30000) || listProc.exitCode() != 0) {
        return fail("invalid profile archive: cannot read tar.gz");
    }
    const QStringList entries = QString::fromUtf8(listProc.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
    if (static_cast<size_t>(entries.size()) > kMaxEntries) {
        return fail("invalid profile archive: too many entries");
    }
    for (const QString& rawEntry : entries) {
        std::string e = rawEntry.toStdString();
        if (e.rfind("./", 0) == 0) e = e.substr(2);
        if (e.empty() || e == "." || e == "wallpapers" || e == "wallpapers/") continue;
        if (e.find("..") != std::string::npos || e.front() == '/') {
            return fail("invalid profile archive: unsafe path " + e);
        }
        if (e != kProfileFile && !isPreviewName(e) && e.rfind(kWallpaperPart, 0) != 0) {
            return fail("invalid profile archive: unexpected entry " + e);
        }
    }

    QProcess extractProc;
    extractProc.start(QStringLiteral("tar"),
                      {QStringLiteral("-xzf"), QString::fromStdString(archiveFile),
                       QStringLiteral("--no-same-owner"), QStringLiteral("-C"),
                       QString::fromStdString(staging.string())});
    if (!extractProc.waitForFinished(60000) || extractProc.exitCode() != 0) {
        return fail("invalid profile archive: extract failed");
    }

    const fs::path profJsonPath = staging / kProfileFile;
    if (!fs::is_regular_file(profJsonPath, ec) ||
        static_cast<int64_t>(fs::file_size(profJsonPath, ec)) > kMaxProfileBytes) {
        return fail("invalid profile archive: profile.json missing or too large");
    }
    std::ifstream in(profJsonPath);
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    yyjson_doc* imm = yyjson_read(raw.data(), raw.size(), 0);
    if (imm == nullptr) {
        return fail("invalid profile archive: profile.json is not valid JSON");
    }
    yyjson_mut_doc* mdoc = yyjson_doc_mut_copy(imm, nullptr);
    yyjson_doc_free(imm);
    yyjson_mut_val* root = yyjson_mut_doc_get_root(mdoc);

    std::string errStr;
    if (!validateParsedProfile(root, errStr)) {
        yyjson_mut_doc_free(mdoc);
        return fail("invalid profile archive: " + errStr);
    }

    const fs::path wpDir = wallpapersDir();
    std::map<std::string, std::string> installed;
    if (!rewriteFileKeys(
            root, mdoc,
            [&](const char* key, const std::string& value, std::string& errOut) -> std::string {
                if (value.rfind(kWallpaperPart, 0) != 0) return value;
                const fs::path src = staging / value;
                std::error_code lec;
                if (!fs::is_regular_file(src, lec)) {
                    errOut = std::string("invalid profile archive: ") + key + " points to missing " + value;
                    return {};
                }
                const std::string sum = sha256Prefix12(src, errOut);
                if (!errOut.empty()) return {};
                std::string fname = src.filename().string();
                if (fname.size() > 13 && fname[12] == '-') fname = fname.substr(13);
                const std::string dstName = sum + "-" + sanitizeFilename(fname);
                installed[value] = dstName;
                return (wpDir / dstName).string();
            },
            errStr)) {
        yyjson_mut_doc_free(mdoc);
        return fail(errStr);
    }

    stripUnshared(root, mdoc);
    yyjson_mut_obj_replace(root, yyjson_mut_str(mdoc, "created"),
                           yyjson_mut_int(mdoc, QDateTime::currentMSecsSinceEpoch()));

    size_t jsonLen = 0;
    char* jsonStr = yyjson_mut_write(mdoc, 0, &jsonLen);
    yyjson_mut_doc_free(mdoc);
    if (jsonStr == nullptr) {
        return fail("failed to serialize profile");
    }
    {
        std::ofstream pOut(profJsonPath, std::ios::binary | std::ios::trunc);
        pOut.write(jsonStr, static_cast<std::streamsize>(jsonLen));
    }
    std::free(jsonStr);

    if (!installed.empty()) {
        fs::create_directories(wpDir, ec);
        for (const auto& [srcRel, dstName] : installed) {
            const fs::path dst = wpDir / dstName;
            if (!fs::exists(dst, ec)) {
                fs::copy_file(staging / srcRel, dst, fs::copy_options::overwrite_existing, ec);
            }
        }
        fs::remove_all(staging / "wallpapers", ec);
    }

    const std::string newId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12).toStdString();
    fs::rename(staging, dir / newId, ec);
    if (ec) {
        return fail("failed to add profile: " + ec.message());
    }
    out << newId << "\n";
    return 0;
}

}  // namespace

int runProfileCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    const std::string sub = args.size() >= 2 ? args[1] : "";
    if (sub == "list") {
        return cmdList(out, err);
    }
    if (sub == "export" && args.size() == 4) {
        return cmdExport(args[2], args[3], out);
    }
    if (sub == "import" && args.size() == 3) {
        return cmdImport(args[2], out);
    }
    err << "Usage: dms profile <list|export <id> <file>|import <file>>\n";
    return 2;
}

}  // namespace dms::cli
