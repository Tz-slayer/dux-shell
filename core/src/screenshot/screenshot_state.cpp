#include "screenshot/screenshot_state.hpp"

#include "ipc/json_codec.hpp"
#include "screenshot/screenshot_image.hpp"

#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace fs = std::filesystem;

namespace dms::screenshot {

namespace {

int connectUnixSocket(const std::string& path, int timeoutMs) {
    if (path.empty() || path.size() >= sizeof(sockaddr_un{}.sun_path)) {
        return -1;
    }
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool writeAll(int fd, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::write(fd, data.data() + sent, data.size() - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool readLineFromFd(int fd, std::string& lineOut) {
    lineOut.clear();
    char ch = '\0';
    while (lineOut.size() < 4 * 1024 * 1024) {
        const ssize_t n = ::read(fd, &ch, 1);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) {
            return !lineOut.empty();
        }
        if (ch == '\n') {
            return true;
        }
        lineOut.push_back(ch);
    }
    return false;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string expandHomePath(std::string p) {
    if (p == "~" || p.rfind("~/", 0) == 0) {
        const char* home = std::getenv("HOME");
        if (home != nullptr && home[0] != '\0') {
            return std::string(home) + p.substr(1);
        }
    }
    return p;
}

std::string settingsJsonPath() {
    const char* xdgCfg = std::getenv("XDG_CONFIG_HOME");
    if (xdgCfg != nullptr && xdgCfg[0] != '\0') {
        return (fs::path(xdgCfg) / "dms" / "settings.json").string();
    }
    const char* home = std::getenv("HOME");
    if (home != nullptr && home[0] != '\0') {
        return (fs::path(home) / ".config" / "dms" / "settings.json").string();
    }
    return {};
}

void applyScreenshotSettings(ScreenshotOptions& opts) {
    const std::string cfgPath = settingsJsonPath();
    if (cfgPath.empty()) {
        return;
    }
    std::ifstream in(cfgPath);
    if (!in.is_open()) {
        return;
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return;
    }
    yyjson_val* root = doc.root();

    if (!opts.explicitFlags.dir) {
        if (auto dir = ipc::json::getStr(root, "screenshotDir"); dir && !dir->empty()) {
            opts.outputDir = expandHomePath(std::string(*dir));
        }
    }
    if (!opts.explicitFlags.format) {
        if (auto fmt = ipc::json::getStr(root, "screenshotFormat"); fmt && !fmt->empty()) {
            const std::string low = toLower(std::string(*fmt));
            if (low == "png") {
                opts.format = Format::Png;
            } else if (low == "jpg" || low == "jpeg") {
                opts.format = Format::Jpeg;
            } else if (low == "ppm") {
                opts.format = Format::Ppm;
            }
        }
    }
    if (!opts.explicitFlags.quality) {
        if (auto q = ipc::json::getInt(root, "screenshotQuality")) {
            opts.quality = std::clamp(static_cast<int>(*q), 1, 100);
        }
    }
    if (!opts.explicitFlags.cursor) {
        if (auto cur = ipc::json::getBool(root, "screenshotCursor"); cur && *cur) {
            opts.cursor = true;
        }
    }
    if (!opts.explicitFlags.hud) {
        if (auto hud = ipc::json::getStr(root, "screenshotHud"); hud && !hud->empty()) {
            opts.hud = std::string(*hud);
        }
    }
    if (!opts.explicitFlags.interval) {
        if (auto iv = ipc::json::getInt(root, "screenshotScrollInterval")) {
            opts.intervalMs = std::clamp(static_cast<int>(*iv), 30, 1000);
        }
    }
    // A bind that turns one output off keeps the other, whatever the settings say.
    const bool explicitNoFile = opts.explicitFlags.noFile && !opts.saveFile;
    const bool explicitNoClip = opts.explicitFlags.noClipboard && !opts.clipboard;
    if (!explicitNoFile && !opts.explicitFlags.noClipboard) {
        if (auto clip = ipc::json::getBool(root, "screenshotClipboard")) {
            opts.clipboard = *clip;
        }
    }
    if (!explicitNoClip && !opts.explicitFlags.noFile) {
        if (auto sf = ipc::json::getBool(root, "screenshotSaveFile")) {
            opts.saveFile = *sf;
        }
    }
    if (!opts.explicitFlags.clipboardFile) {
        if (auto cf = ipc::json::getBool(root, "screenshotClipboardFile")) {
            opts.clipboardFile = *cf;
        }
    }
    if (!opts.explicitFlags.noNotify) {
        if (auto n = ipc::json::getBool(root, "screenshotNotify")) {
            opts.notify = *n;
        }
    }
    if (!opts.explicitFlags.noConfirm) {
        if (auto cr = ipc::json::getBool(root, "screenshotConfirmRegion")) {
            opts.noConfirm = !(*cr);
        }
    }
    if (opts.mode == Mode::Region && !opts.explicitFlags.annotate) {
        if (auto ann = ipc::json::getBool(root, "screenshotAnnotate")) {
            opts.annotate = *ann;
        }
    }
}

}  // namespace

double OutputInfo::effectiveScale() const {
    if (hasLogicalSize && logicalWidth > 0 && modeWidth > 0) {
        const bool swapped = (transform == 1 || transform == 3 || transform == 5 || transform == 7);
        const int32_t physW = swapped ? modeHeight : modeWidth;
        const double s = static_cast<double>(physW) / static_cast<double>(logicalWidth);
        if (s > 0.0) {
            return s;
        }
    }
    return scale > 0 ? static_cast<double>(scale) : 1.0;
}

Region OutputInfo::logicalBounds() const {
    if (hasLogicalSize && logicalWidth > 0 && logicalHeight > 0) {
        return Region{
            .x = hasLogicalPos ? logicalX : rawX,
            .y = hasLogicalPos ? logicalY : rawY,
            .width = logicalWidth,
            .height = logicalHeight,
            .output = name,
        };
    }
    const bool swapped = (transform == 1 || transform == 3 || transform == 5 || transform == 7);
    const int32_t physW = swapped ? modeHeight : modeWidth;
    const int32_t physH = swapped ? modeWidth : modeHeight;
    const double s = effectiveScale();
    return Region{
        .x = hasLogicalPos ? logicalX : rawX,
        .y = hasLogicalPos ? logicalY : rawY,
        .width = static_cast<int32_t>(std::llround(static_cast<double>(physW) / s)),
        .height = static_cast<int32_t>(std::llround(static_cast<double>(physH) / s)),
        .output = name,
    };
}

std::string formatMimeType(Format fmt) {
    switch (fmt) {
        case Format::Jpeg: return "image/jpeg";
        case Format::Ppm: return "image/x-portable-pixmap";
        case Format::Png:
        default: return "image/png";
    }
}

std::string formatExtension(Format fmt) {
    switch (fmt) {
        case Format::Jpeg: return "jpg";
        case Format::Ppm: return "ppm";
        case Format::Png:
        default: return "png";
    }
}

bool parseScreenshotArgs(const std::vector<std::string>& args, ScreenshotOptions& opts, std::string& errOut) {
    bool modeSet = false;
    bool trimRequested = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto needNext = [&](const std::string& flag, std::string& valOut) -> bool {
            const size_t eq = a.find('=');
            if (eq != std::string::npos) {
                valOut = a.substr(eq + 1);
                return true;
            }
            if (i + 1 >= args.size()) {
                errOut = "missing value for flag: " + flag;
                return false;
            }
            valOut = args[++i];
            return true;
        };

        auto matchBoolFlag = [&](const char* name, bool& target, bool invert, bool& explicitOut) -> bool {
            const std::string_view n(name);
            if (a == n) {
                target = !invert;
                explicitOut = true;
                return true;
            }
            if (a.starts_with(n) && a.size() > n.size() && a[n.size()] == '=') {
                const std::string low = toLower(a.substr(n.size() + 1));
                const bool val = (low == "true" || low == "1" || low == "on");
                target = invert ? !val : val;
                explicitOut = true;
                return true;
            }
            return false;
        };

        if (a == "-h" || a == "--help") {
            opts.showHelp = true;
            return true;
        }
        if (a == "--allow-multiple") {
            opts.allowMultiple = true;
            continue;
        }
        if (matchBoolFlag("--no-clipboard", opts.clipboard, true, opts.explicitFlags.noClipboard)) continue;
        if (matchBoolFlag("--no-file", opts.saveFile, true, opts.explicitFlags.noFile)) continue;
        if (matchBoolFlag("--clipboard-file", opts.clipboardFile, false, opts.explicitFlags.clipboardFile)) continue;
        if (matchBoolFlag("--no-notify", opts.notify, true, opts.explicitFlags.noNotify)) continue;
        if (matchBoolFlag("--no-confirm", opts.noConfirm, false, opts.explicitFlags.noConfirm)) continue;
        if (matchBoolFlag("--annotate", opts.annotate, false, opts.explicitFlags.annotate)) continue;
        if (a == "--reset") {
            opts.reset = true;
            continue;
        }
        if (a == "--stdout") {
            opts.toStdout = true;
            continue;
        }
        if (a == "--json") {
            opts.json = true;
            continue;
        }
        if (a == "-g" || a == "--geometry") {
            opts.geometryOnly = true;
            opts.clipboard = false;
            opts.saveFile = false;
            opts.notify = false;
            continue;
        }
        if (a == "--cursor" || a.starts_with("--cursor=")) {
            std::string val;
            if (!needNext("--cursor", val)) return false;
            opts.cursor = (toLower(val) == "on" || val == "1" || toLower(val) == "true");
            opts.explicitFlags.cursor = true;
            continue;
        }
        if (a == "-d" || a == "--dir" || a.starts_with("--dir=") || a.starts_with("-d=")) {
            if (!needNext("--dir", opts.outputDir)) return false;
            opts.explicitFlags.dir = true;
            continue;
        }
        if (a == "--filename" || a.starts_with("--filename=")) {
            if (!needNext("--filename", opts.filename)) return false;
            continue;
        }
        if (a == "-f" || a == "--format" || a.starts_with("--format=") || a.starts_with("-f=")) {
            std::string val;
            if (!needNext("--format", val)) return false;
            const std::string low = toLower(val);
            if (low == "png") {
                opts.format = Format::Png;
            } else if (low == "jpg" || low == "jpeg") {
                opts.format = Format::Jpeg;
            } else if (low == "ppm") {
                opts.format = Format::Ppm;
            } else {
                errOut = "unsupported format: " + val;
                return false;
            }
            opts.explicitFlags.format = true;
            continue;
        }
        if (a == "-q" || a == "--quality" || a.starts_with("--quality=") || a.starts_with("-q=")) {
            std::string val;
            if (!needNext("--quality", val)) return false;
            opts.quality = std::clamp(std::atoi(val.c_str()), 1, 100);
            opts.explicitFlags.quality = true;
            continue;
        }
        if (a == "-o" || a == "--output" || a.starts_with("--output=") || a.starts_with("-o=")) {
            if (!needNext("--output", opts.outputName)) return false;
            continue;
        }
        if (a == "--hud" || a.starts_with("--hud=")) {
            if (!needNext("--hud", opts.hud)) return false;
            opts.explicitFlags.hud = true;
            continue;
        }
        if (a == "--interval" || a.starts_with("--interval=")) {
            std::string val;
            if (!needNext("--interval", val)) return false;
            opts.intervalMs = std::clamp(std::atoi(val.c_str()), 30, 1000);
            opts.explicitFlags.interval = true;
            continue;
        }
        if (a == "--size" || a.starts_with("--size=")) {
            std::string value;
            if (!needNext("--size", value)) return false;
            const auto comma = value.find(',');
            const auto parseDimension = [](std::string_view input, int& dimension) {
                const auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), dimension);
                return error == std::errc{} && end == input.data() + input.size() && dimension > 0;
            };
            if (comma == std::string::npos ||
                !parseDimension(std::string_view(value).substr(0, comma), opts.finishWidth) ||
                !parseDimension(std::string_view(value).substr(comma + 1), opts.finishHeight)) {
                errOut = "--size requires positive width,height";
                return false;
            }
            trimRequested = true;
            continue;
        }
        if (a == "--seat" || a.starts_with("--seat=")) {
            std::string ignored;
            if (!needNext("--seat", ignored)) return false;
            continue;
        }
        if (!a.empty() && a[0] == '-') {
            errOut = "unknown screenshot flag: " + a;
            return false;
        }
        if (!modeSet) {
            modeSet = true;
            const std::string low = toLower(a);
            if (low == "region") {
                opts.mode = Mode::Region;
            } else if (low == "full") {
                opts.mode = Mode::Full;
            } else if (low == "all") {
                opts.mode = Mode::All;
            } else if (low == "output") {
                opts.mode = Mode::Output;
            } else if (low == "window") {
                opts.mode = Mode::Window;
            } else if (low == "last") {
                opts.mode = Mode::Last;
            } else if (low == "scroll") {
                opts.mode = Mode::Scroll;
            } else if (low == "list") {
                opts.mode = Mode::List;
            } else if (low == "draw") {
                opts.mode = Mode::Draw;
            } else if (low == "finish") {
                opts.mode = Mode::Finish;
            } else {
                errOut = "unknown screenshot mode: " + a;
                return false;
            }
            continue;
        }
        if (opts.mode == Mode::Finish) {
            if (opts.finishMode.empty()) {
                opts.finishMode = a;
                continue;
            }
            if (opts.finishPath.empty()) {
                opts.finishPath = a;
                continue;
            }
        }
        errOut = "unexpected screenshot argument: " + a;
        return false;
    }

    if (trimRequested && opts.mode != Mode::Finish) {
        errOut = "--size is only supported by screenshot finish";
        return false;
    }
    if (opts.mode == Mode::Finish && (opts.finishMode.empty() || opts.finishPath.empty())) {
        errOut = "finish requires <confirm|copy|save> <capture.ppm>";
        return false;
    }
    if (opts.json && opts.toStdout) {
        errOut = "--json cannot be combined with --stdout";
        return false;
    }
    applyScreenshotSettings(opts);
    return true;
}

SelectorLock::~SelectorLock() {
    if (fd_ >= 0) {
        ::flock(fd_, LOCK_UN);
        ::close(fd_);
        fd_ = -1;
    }
}

SelectorLock::SelectorLock(SelectorLock&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

SelectorLock& SelectorLock::operator=(SelectorLock&& other) noexcept {
    if (this != &other) {
        if (fd_ >= 0) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
        fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}

SelectorLock acquireSelectorLock(std::string& errOut) {
    const fs::path lockPath = fs::path(runtimeDir()) / "dms-screenshot-selector.lock";
    const int fd = ::open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        errOut = "failed to open selector lock";
        return {};
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        errOut = "another screenshot selector is already running";
        return {};
    }
    return SelectorLock(fd);
}

std::string runtimeDir() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    return (rt != nullptr && rt[0] != '\0') ? rt : "/tmp";
}

std::string getDefaultOutputDir() {
    QString pics = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (pics.isEmpty()) {
        const char* home = std::getenv("HOME");
        pics = QString::fromStdString((home && home[0]) ? (std::string(home) + "/Pictures") : "/tmp");
    }
    return (fs::path(pics.toStdString()) / "Screenshots").string();
}

std::string generateFilename(Format fmt) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&tt, &tm);
    std::ostringstream oss;
    oss << "dms-screenshot-" << std::put_time(&tm, "%Y-%m-%d_%H-%M-%S") << "." << formatExtension(fmt);
    return oss.str();
}

std::string lastRegionStatePath() {
    const char* xdgState = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    const fs::path base =
        (xdgState && xdgState[0]) ? fs::path(xdgState) : (fs::path(home && home[0] ? home : "/tmp") / ".local" / "state");
    return (base / "dms" / "screenshot_last_region.json").string();
}

Region loadLastRegion(const std::string& statePath) {
    std::ifstream in(statePath);
    if (!in.is_open()) {
        return {};
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return {};
    }
    Region reg;
    reg.x = static_cast<int32_t>(ipc::json::getInt(doc.root(), "x").value_or(0));
    reg.y = static_cast<int32_t>(ipc::json::getInt(doc.root(), "y").value_or(0));
    reg.width = static_cast<int32_t>(ipc::json::getInt(doc.root(), "width").value_or(0));
    reg.height = static_cast<int32_t>(ipc::json::getInt(doc.root(), "height").value_or(0));
    reg.output = std::string(ipc::json::getStr(doc.root(), "output").value_or(""));
    return reg;
}

bool saveLastRegion(const std::string& statePath, const Region& reg) {
    std::error_code ec;
    const fs::path p(statePath);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addInt(root, "x", reg.x);
    doc.addInt(root, "y", reg.y);
    doc.addInt(root, "width", reg.width);
    doc.addInt(root, "height", reg.height);
    doc.addStr(root, "output", reg.output);

    std::ofstream out(statePath, std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out << doc.toNdjson();
    return out.good();
}

bool resetLastRegion(const std::string& statePath) {
    std::error_code ec;
    fs::remove(statePath, ec);
    return !ec || ec == std::errc::no_such_file_or_directory;
}

std::string detectFocusedOutputName() {
    if (const char* niriSock = std::getenv("NIRI_SOCKET"); niriSock != nullptr && niriSock[0] != '\0') {
        const int fd = connectUnixSocket(niriSock, 1500);
        if (fd >= 0) {
            std::string line;
            const bool ok = writeAll(fd, "\"FocusedOutput\"\n") && readLineFromFd(fd, line);
            ::close(fd);
            if (ok) {
                auto doc = ipc::JsonDoc::parse(line);
                if (doc.valid()) {
                    yyjson_val* okObj = yyjson_obj_get(doc.root(), "Ok");
                    yyjson_val* fo = okObj != nullptr ? yyjson_obj_get(okObj, "FocusedOutput") : nullptr;
                    const std::string name(ipc::json::getStr(fo, "name").value_or(""));
                    if (!name.empty()) {
                        return name;
                    }
                }
            }
        }
    }

    if (const char* hyprSig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE"); hyprSig != nullptr && hyprSig[0] != '\0') {
        QProcess proc;
        proc.start(QStringLiteral("hyprctl"), {QStringLiteral("-j"), QStringLiteral("monitors")});
        if (proc.waitForFinished(1500) && proc.exitCode() == 0) {
            const std::string raw = proc.readAllStandardOutput().toStdString();
            auto doc = ipc::JsonDoc::parse(raw);
            if (doc.valid() && yyjson_is_arr(doc.root())) {
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(doc.root(), idx, max, item) {
                    if (ipc::json::getBool(item, "focused").value_or(false)) {
                        const std::string name(ipc::json::getStr(item, "name").value_or(""));
                        if (!name.empty()) {
                            return name;
                        }
                    }
                }
            }
        }
    }
    return {};
}

bool captureNiriWindowImage(bool showPointer, ImageBuffer& out, std::string& errOut) {
    const char* niriSock = std::getenv("NIRI_SOCKET");
    if (niriSock == nullptr || niriSock[0] == '\0') {
        errOut = "NIRI_SOCKET not set";
        return false;
    }

    const QTemporaryDir scratch(QString::fromStdString(runtimeDir()) + QStringLiteral("/dms-window-XXXXXX"));
    if (!scratch.isValid()) {
        errOut = scratch.errorString().toStdString();
        return false;
    }
    const std::string tempPath = scratch.filePath(QStringLiteral("capture.png")).toStdString();

    const int evFd = connectUnixSocket(niriSock, 5000);
    if (evFd < 0) {
        errOut = "failed to connect to NIRI_SOCKET";
        return false;
    }
    if (!writeAll(evFd, "\"EventStream\"\n")) {
        ::close(evFd);
        errOut = "failed to subscribe to niri EventStream";
        return false;
    }

    const int reqFd = connectUnixSocket(niriSock, 3000);
    if (reqFd < 0) {
        ::close(evFd);
        errOut = "failed to open niri request connection";
        return false;
    }

    ipc::JsonMutDoc reqDoc;
    yyjson_mut_val* root = reqDoc.setRootObj();
    yyjson_mut_val* actionObj = yyjson_mut_obj_add_obj(reqDoc.raw(), root, "Action");
    yyjson_mut_val* swObj = yyjson_mut_obj_add_obj(reqDoc.raw(), actionObj, "ScreenshotWindow");
    yyjson_mut_obj_add_null(reqDoc.raw(), swObj, "id");
    reqDoc.addBool(swObj, "write_to_disk", true);
    reqDoc.addBool(swObj, "show_pointer", showPointer);
    reqDoc.addStr(swObj, "path", tempPath);

    std::string replyLine;
    const bool sentOk = writeAll(reqFd, reqDoc.toNdjson()) && readLineFromFd(reqFd, replyLine);
    ::close(reqFd);
    if (!sentOk) {
        ::close(evFd);
        errOut = "niri ScreenshotWindow request failed";
        return false;
    }

    if (auto replyDoc = ipc::JsonDoc::parse(replyLine); replyDoc.valid()) {
        if (yyjson_val* errVal = yyjson_obj_get(replyDoc.root(), "Err"); errVal != nullptr) {
            ::close(evFd);
            const char* msg = yyjson_get_str(errVal);
            errOut = std::string("niri screenshot error: ") + (msg ? msg : "unknown");
            return false;
        }
    }

    bool captured = false;
    std::string evLine;
    while (readLineFromFd(evFd, evLine)) {
        auto evDoc = ipc::JsonDoc::parse(evLine);
        if (!evDoc.valid()) {
            continue;
        }
        yyjson_val* sc = yyjson_obj_get(evDoc.root(), "ScreenshotCaptured");
        if (sc != nullptr && ipc::json::getStr(sc, "path").value_or("") == tempPath) {
            captured = true;
            break;
        }
    }
    ::close(evFd);

    if (!captured) {
        errOut = "niri event stream closed before ScreenshotCaptured";
        return false;
    }

    return decodePngFile(tempPath, out, errOut);
}

std::optional<HyprWindowGeom> getHyprlandActiveWindow() {
    const char* hyprSig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (hyprSig == nullptr || hyprSig[0] == '\0') {
        return std::nullopt;
    }
    QProcess proc;
    proc.start(QStringLiteral("hyprctl"), {QStringLiteral("-j"), QStringLiteral("activewindow")});
    if (!proc.waitForFinished(1500) || proc.exitCode() != 0) {
        return std::nullopt;
    }
    const std::string raw = proc.readAllStandardOutput().toStdString();
    auto doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return std::nullopt;
    }
    yyjson_val* atArr = yyjson_obj_get(doc.root(), "at");
    yyjson_val* szArr = yyjson_obj_get(doc.root(), "size");
    if (atArr == nullptr || szArr == nullptr || yyjson_arr_size(atArr) < 2 || yyjson_arr_size(szArr) < 2) {
        return std::nullopt;
    }
    HyprWindowGeom geom;
    geom.region.x = static_cast<int32_t>(yyjson_get_sint(yyjson_arr_get(atArr, 0)));
    geom.region.y = static_cast<int32_t>(yyjson_get_sint(yyjson_arr_get(atArr, 1)));
    geom.region.width = static_cast<int32_t>(yyjson_get_sint(yyjson_arr_get(szArr, 0)));
    geom.region.height = static_cast<int32_t>(yyjson_get_sint(yyjson_arr_get(szArr, 1)));
    geom.output = std::string(ipc::json::getStr(doc.root(), "monitor").value_or(""));
    if (geom.region.isEmpty()) {
        return std::nullopt;
    }
    return geom;
}

}  // namespace dms::screenshot
