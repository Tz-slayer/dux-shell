#include "screenshot/screenshot_runner.hpp"

#include "cli/cli_commands.hpp"
#include "ipc/json_codec.hpp"
#include "launcher/qtbase_runner.hpp"
#include "screenshot/screenshot_image.hpp"
#include "screenshot/screenshot_state.hpp"
#include "screenshot/screenshot_types.hpp"
#include "screenshot/screenshot_wayland.hpp"

#include <QDir>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryFile>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <vector>

namespace fs = std::filesystem;

namespace dms::screenshot {

namespace {

void printHelp(std::ostream& out) {
    out << "Capture screenshots from Wayland displays.\n\n"
           "Usage:\n"
           "  dms screenshot [region|full|all|output|window|last|scroll|draw|list] [flags]\n\n"
           "Flags:\n"
           "  --cursor <on|off>   Include cursor in screenshot (default: off)\n"
           "  -d, --dir <dir>     Output directory\n"
           "  --filename <name>   Output filename\n"
           "  -f, --format <fmt>  png, jpg/jpeg, ppm (default: png)\n"
           "  -q, --quality <n>   JPEG quality 1-100 (default: 90)\n"
           "  -o, --output <name> Output name for 'output' mode\n"
           "  --no-clipboard      Don't copy to clipboard\n"
           "  --clipboard-file    Copy saved file URI instead of raw image\n"
           "  --no-file           Don't save to file\n"
           "  --no-notify         Don't show desktop notification\n"
           "  --no-confirm        Capture immediately on mouse release\n"
           "  --annotate          Draw on the capture before saving (except scroll)\n"
           "  --reset             Clear saved last region before selecting\n"
           "  --stdout            Write encoded image bytes to stdout\n"
           "  --json              Print capture metadata as JSON\n"
           "  -g, --geometry      Print selected geometry (X,Y WxH) without image capture\n"
           "  --allow-multiple    Skip single-selector lock\n"
           "  --hud <val>         HUD scale (auto, off/0, 1-4)\n"
           "  --interval <ms>     Scroll capture interval\n";
}

const char* transformName(int32_t t) noexcept {
    switch (t) {
        case 0: return "normal";
        case 1: return "90";
        case 2: return "180";
        case 3: return "270";
        case 4: return "flipped";
        case 5: return "flipped-90";
        case 6: return "flipped-180";
        case 7: return "flipped-270";
        default: return "normal";
    }
}

void writeJsonError(std::ostream& out, const std::string& msg) {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addStr(root, "status", "error");
    doc.addStr(root, "error", msg);
    doc.addStr(root, "message", msg);
    out << doc.toNdjson();
}

void writeJsonAborted(std::ostream& out) {
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addStr(root, "status", "aborted");
    doc.addStr(root, "error", "User cancelled selection");
    out << doc.toNdjson();
}

void startSilentDetached(const QString& program, const QStringList& arguments) {
    QProcess proc;
    proc.setProgram(program);
    proc.setArguments(arguments);
    proc.setStandardInputFile(QProcess::nullDevice());
    proc.setStandardOutputFile(QProcess::nullDevice());
    proc.setStandardErrorFile(QProcess::nullDevice());
    proc.startDetached();
}

std::string executableDirectory() {
    std::error_code ec;
    const auto selfExe = fs::read_symlink("/proc/self/exe", ec);
    return (!ec && selfExe.has_parent_path()) ? selfExe.parent_path().string() : ".";
}

std::optional<pid_t> screenshotUiPid() {
    const char* display = std::getenv("WAYLAND_DISPLAY");
    if (display == nullptr || *display == '\0') {
        return std::nullopt;
    }
    const char* shellDir = std::getenv("DMS_SHELL_DIR");
    return cli::discoverQuickshellUiPid(
        runtimeDir(), display, launcher::resolveShellDir(shellDir != nullptr ? shellDir : "", executableDirectory()));
}

bool callShellScreenshotIpc(const QString& fn, const QStringList& extraArgs, bool detached,
                            std::string* stdoutOut, std::string& errOut,
                            std::optional<pid_t> uiPid = std::nullopt) {
    std::error_code ec;
    const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
    const std::string exeDir = (!ec && selfExe.has_parent_path()) ? selfExe.parent_path().string() : ".";
    if (!uiPid.has_value()) {
        uiPid = screenshotUiPid();
    }
    if (!uiPid.has_value()) {
        errOut = "DMS shell is not running";
        return false;
    }

    const std::string qtBaseLib = launcher::findQtBaseLibrary(exeDir);
    const char* envQs = std::getenv("DMS_QS_CHILD");
    const bool useUpstreamQs = (envQs != nullptr && std::string_view(envQs) == "1");

    QString program;
    QStringList args;
    if (!useUpstreamQs && !ec && !selfExe.empty() && fs::exists(qtBaseLib, ec)) {
        program = QString::fromStdString(selfExe.string());
        args << QStringLiteral("qs");
    } else {
        program = QStandardPaths::findExecutable(QStringLiteral("qs"));
        if (program.isEmpty()) {
            errOut = "qs executable not found";
            return false;
        }
    }
    args << QStringLiteral("ipc") << QStringLiteral("--pid") << QString::number(*uiPid)
         << QStringLiteral("call") << QStringLiteral("screenshot") << fn;
    args.append(extraArgs);

    if (detached) {
        startSilentDetached(program, args);
        return true;
    }
    QProcess proc;
    proc.setStandardInputFile(QProcess::nullDevice());
    proc.start(program, args);
    if (!proc.waitForFinished(5000)) {
        errOut = "timed out calling shell screenshot IPC";
        return false;
    }
    if (proc.exitCode() != 0) {
        errOut = proc.readAllStandardError().trimmed().toStdString();
        if (errOut.empty()) {
            errOut = "shell screenshot IPC failed";
        }
        return false;
    }
    if (stdoutOut != nullptr) {
        *stdoutOut = proc.readAllStandardOutput().trimmed().toStdString();
    }
    return true;
}

void notifyShellScreenshotMode(bool begin) {
    std::string ignored;
    callShellScreenshotIpc(begin ? QStringLiteral("begin") : QStringLiteral("end"), {}, true, nullptr, ignored);
}

bool openDrawOverlay(const ScreenshotOptions& opts, std::string& errOut, const QString& image = {},
                     int width = 0, int height = 0, std::optional<pid_t> uiPid = std::nullopt) {
    std::string outputDir = !opts.outputDir.empty() ? opts.outputDir : getDefaultOutputDir();
    std::error_code ec;
    const fs::path absDir = fs::absolute(fs::path(outputDir), ec);
    if (!ec) {
        outputDir = absDir.string();
    }

    auto boolStr = [](bool v) { return v ? "true" : "false"; };
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addBool(root, "cursor", opts.cursor);
    if (!image.isEmpty()) {
        doc.addStr(root, "image", image.toStdString());
    }
    yyjson_mut_val* finish = doc.newArr();
    doc.arrAddStr(finish, "--format=" + formatExtension(opts.format));
    doc.arrAddStr(finish, "--quality=" + std::to_string(opts.quality));
    doc.arrAddStr(finish, "--dir=" + outputDir);
    doc.arrAddStr(finish, "--filename=" + opts.filename);
    doc.arrAddStr(finish, std::string("--no-file=") + boolStr(!opts.saveFile));
    doc.arrAddStr(finish, std::string("--no-clipboard=") + boolStr(!opts.clipboard));
    doc.arrAddStr(finish, std::string("--clipboard-file=") + boolStr(opts.clipboardFile));
    doc.arrAddStr(finish, std::string("--no-notify=") + boolStr(!opts.notify));
    if (!image.isEmpty()) {
        doc.arrAddStr(finish, "--size=" + std::to_string(width) + "," + std::to_string(height));
    }
    doc.addVal(root, "finish", finish);

    std::string res;
    const auto function = image.isEmpty() ? QStringLiteral("draw") : QStringLiteral("drawImage");
    if (!callShellScreenshotIpc(function, {QString::fromStdString(doc.toNdjson())}, false, &res, errOut, uiPid)) {
        return false;
    }
    if (res == "DRAW_OPENED" || (image.isEmpty() && res == "DRAW_BUSY")) {
        return true;
    }
    errOut = "shell could not open the draw overlay: " + res;
    return false;
}

bool wantsEditor(const ScreenshotOptions& opts) {
    return opts.annotate && !opts.toStdout && !opts.geometryOnly && !opts.json && (opts.saveFile || opts.clipboard);
}

void removeOrphanedEditorImages(const QDir& dir) {
    const auto entries = dir.entryList({QStringLiteral("dms-annotate-*-*.ppm")},
                                       QDir::Files | QDir::NoSymLinks);
    for (const auto& name : entries) {
        bool valid = false;
        const int pid = name.section(u'-', 2, 2).toInt(&valid);
        if (valid && pid > 0 && ::kill(pid, 0) == -1 && errno == ESRCH) {
            QFile::remove(dir.filePath(name));
        }
    }
}

bool editCapture(const ScreenshotOptions& opts, const ImageBuffer& image, std::string& error) {
    constexpr int maxSide = 16000;
    constexpr int64_t maxPixels = 64000000;
    if (!image.valid() || std::max(image.width, image.height) > maxSide ||
        static_cast<int64_t>(image.width) * image.height > maxPixels) {
        error = "capture is too large to edit or contains invalid pixels";
        return false;
    }

    const auto uiPid = screenshotUiPid();
    if (!uiPid) {
        error = "DMS shell is not running on this display";
        return false;
    }
    const QDir dir(QString::fromStdString(runtimeDir()));
    removeOrphanedEditorImages(dir);
    QTemporaryFile file(dir.filePath(QStringLiteral("dms-annotate-%1-XXXXXX.ppm").arg(*uiPid)));
    std::vector<uint8_t> encoded;
    if (!encodeImageBytes(image, Format::Ppm, opts.quality, encoded, error)) {
        return false;
    }
    const auto size = static_cast<qint64>(encoded.size());
    if (!file.open() || file.write(reinterpret_cast<const char*>(encoded.data()), size) != size || !file.flush()) {
        error = file.errorString().toStdString();
        return false;
    }
    file.close();
    if (!openDrawOverlay(opts, error, file.fileName(), image.width, image.height, uiPid)) {
        return false;
    }
    file.setAutoRemove(false);
    return true;
}

struct ShellScreenshotGuard {
    bool active = false;
    explicit ShellScreenshotGuard(bool enable) : active(enable) {
        if (active) notifyShellScreenshotMode(true);
    }
    ~ShellScreenshotGuard() {
        if (active) notifyShellScreenshotMode(false);
    }
};

void copyToClipboard(const ImageBuffer& img, Format fmt, int quality, const std::string& filePath, bool clipFile) {
    const QString wlCopy = QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
    if (wlCopy.isEmpty()) {
        return;
    }
    auto runWlCopy = [&](const QString& mime, const char* data, qint64 len) {
        QProcess proc;
        proc.setStandardOutputFile(QProcess::nullDevice());
        proc.setStandardErrorFile(QProcess::nullDevice());
        proc.start(wlCopy, {QStringLiteral("--type"), mime});
        if (proc.waitForStarted(1000)) {
            proc.write(data, len);
            proc.closeWriteChannel();
            proc.waitForFinished(2000);
        }
    };
    if (clipFile && !filePath.empty()) {
        const std::string uriList = "file://" + filePath + "\n";
        runWlCopy(QStringLiteral("text/uri-list"), uriList.data(), static_cast<qint64>(uriList.size()));
        return;
    }
    const Format sendFmt = (fmt == Format::Ppm) ? Format::Png : fmt;
    std::vector<uint8_t> bytes;
    std::string encErr;
    if (!encodeImageBytes(img, sendFmt, quality, bytes, encErr)) {
        return;
    }
    runWlCopy(
        QString::fromStdString(formatMimeType(sendFmt)),
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<qint64>(bytes.size()));
}

void sendScreenshotNotification(const std::string& filePath, int width, int height) {
    const QString ns = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
    if (ns.isEmpty()) {
        return;
    }
    QString body = QStringLiteral("%1x%2").arg(width).arg(height);
    if (!filePath.empty()) {
        body += QStringLiteral("\n") + QString::fromStdString(filePath);
    }
    startSilentDetached(
        ns,
        {QStringLiteral("-a"), QStringLiteral("dms"), QStringLiteral("-i"),
         filePath.empty() ? QStringLiteral("camera-photo") : QString::fromStdString(filePath),
         QStringLiteral("Screenshot Captured"), body});
}

int deliverScreenshot(const ScreenshotOptions& opts, const CapturedFrame& result, std::ostream& out, std::ostream& err) {
    if (opts.geometryOnly) {
        if (opts.json) {
            ipc::JsonMutDoc doc;
            yyjson_mut_val* root = doc.setRootObj();
            doc.addStr(root, "status", "success");
            doc.addInt(root, "x", result.region.x);
            doc.addInt(root, "y", result.region.y);
            doc.addInt(root, "width", result.region.width);
            doc.addInt(root, "height", result.region.height);
            out << doc.toNdjson();
        } else {
            out << result.region.geometryString() << "\n";
        }
        return 0;
    }

    if (opts.toStdout) {
        std::vector<uint8_t> bytes;
        std::string encErr;
        if (!encodeImageBytes(result.image, opts.format, opts.quality, bytes, encErr)) {
            err << "Error encoding stdout image: " << encErr << "\n";
            return 1;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return out.good() ? 0 : 1;
    }

    std::string savedPath;
    if (opts.saveFile) {
        const std::string dir = !opts.outputDir.empty() ? opts.outputDir : getDefaultOutputDir();
        const std::string name = !opts.filename.empty() ? opts.filename : generateFilename(opts.format);
        savedPath = (fs::path(dir) / name).string();
        std::string writeErr;
        if (!writeImageToFile(result.image, savedPath, opts.format, opts.quality, writeErr)) {
            if (opts.json) {
                writeJsonError(out, writeErr);
            } else {
                err << "Error: " << writeErr << "\n";
            }
            return 1;
        }
        if (!opts.json) {
            out << savedPath << "\n";
        }
    }

    if (opts.clipboard) {
        copyToClipboard(result.image, opts.format, opts.quality, savedPath, opts.clipboardFile);
    }
    if (opts.notify) {
        sendScreenshotNotification(savedPath, result.image.width, result.image.height);
    }

    if (opts.json) {
        ipc::JsonMutDoc doc;
        yyjson_mut_val* root = doc.setRootObj();
        doc.addStr(root, "status", "success");
        if (!savedPath.empty()) {
            doc.addStr(root, "path", savedPath);
        }
        doc.addInt(root, "x", result.region.x);
        doc.addInt(root, "y", result.region.y);
        doc.addInt(root, "width", result.image.width);
        doc.addInt(root, "height", result.image.height);
        doc.addDouble(root, "scale", result.scale);
        doc.addStr(root, "mime", formatMimeType(opts.format));
        out << doc.toNdjson();
    }

    return 0;
}

}  // namespace

int runScreenshotCommand(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    ScreenshotOptions opts;
    std::string parseErr;
    if (!parseScreenshotArgs(args, opts, parseErr)) {
        if (opts.json) {
            writeJsonError(out, parseErr);
            return 1;
        }
        err << "Error: " << parseErr << "\n";
        return 2;
    }

    if (opts.showHelp) {
        printHelp(out);
        return 0;
    }

    if (opts.mode == Mode::Finish) {
        if (opts.finishMode == "copy") {
            opts.saveFile = false;
            opts.clipboard = true;
        } else if (opts.finishMode == "save") {
            opts.saveFile = true;
            opts.clipboard = false;
        } else if (opts.finishMode != "confirm") {
            err << "Error: unknown finish mode \"" << opts.finishMode << "\"\n";
            return 1;
        }
        ImageBuffer img;
        std::string ppmErr;
        const bool ok = decodePpmFile(opts.finishPath, img, ppmErr);
        std::error_code ec;
        fs::remove(fs::path(opts.finishPath), ec);
        if (!ok) {
            err << "Error reading the capture: " << ppmErr << "\n";
            return 1;
        }
        if (opts.finishWidth > 0 && (opts.finishWidth < img.width || opts.finishHeight < img.height)) {
            img = cropImage(img, 0, 0, opts.finishWidth, opts.finishHeight);
        }
        const Region bounds{0, 0, img.width, img.height, {}};
        CapturedFrame frame{
            .image = std::move(img),
            .region = bounds,
            .scale = 1.0,
        };
        return deliverScreenshot(opts, frame, out, err);
    }

    if (opts.mode == Mode::Draw || (opts.mode == Mode::Region && wantsEditor(opts))) {
        if (opts.toStdout || opts.geometryOnly || opts.json) {
            err << "Error: draw does not support --stdout, --geometry or --json\n";
            return 1;
        }
        if (!opts.saveFile && !opts.clipboard) {
            err << "Error: draw needs a file or clipboard destination\n";
            return 1;
        }
        std::string drawErr;
        if (openDrawOverlay(opts, drawErr)) {
            return 0;
        }
        err << "Draw overlay unavailable, using region select: " << drawErr << "\n";
        opts.mode = Mode::Region;
    }

    WaylandCaptureSession wl;
    std::string wlErr;
    if (!wl.connect(wlErr)) {
        if (opts.json) {
            writeJsonError(out, wlErr);
        } else {
            err << "Error: " << wlErr << "\n";
        }
        return 1;
    }

    if (opts.mode == Mode::List) {
        if (opts.json) {
            ipc::JsonMutDoc doc;
            yyjson_mut_val* arr = doc.newArr();
            yyjson_mut_doc_set_root(doc.raw(), arr);
            for (const auto& o : wl.outputs()) {
                const Region b = o.logicalBounds();
                yyjson_mut_val* item = doc.newObj();
                doc.arrAddVal(arr, item);
                doc.addStr(item, "name", o.name);
                doc.addInt(item, "x", b.x);
                doc.addInt(item, "y", b.y);
                doc.addInt(item, "width", b.width);
                doc.addInt(item, "height", b.height);
                doc.addDouble(item, "scale", o.effectiveScale());
            }
            out << doc.toNdjson();
        } else {
            for (const auto& o : wl.outputs()) {
                const Region b = o.logicalBounds();
                out << o.name << ": " << b.width << "x" << b.height << "+" << b.x << "+" << b.y
                    << " scale=" << o.effectiveScale() << " transform=" << transformName(o.transform) << "\n";
            }
        }
        return 0;
    }

    const std::string statePath = lastRegionStatePath();
    if (opts.reset) {
        resetLastRegion(statePath);
    }

    std::optional<CapturedFrame> result;
    std::string capErr;

    switch (opts.mode) {
        case Mode::Full: {
            result = wl.captureFullOutput(detectFocusedOutputName(), opts.cursor, capErr);
            break;
        }
        case Mode::All: {
            result = wl.captureAllOutputs(opts.cursor, capErr);
            break;
        }
        case Mode::Output: {
            if (opts.outputName.empty()) {
                capErr = "output mode requires --output <name>";
                break;
            }
            result = wl.captureNamedOutput(opts.outputName, opts.cursor, capErr);
            break;
        }
        case Mode::Window: {
            if (const char* niriSock = std::getenv("NIRI_SOCKET"); niriSock != nullptr && niriSock[0] != '\0') {
                ImageBuffer img;
                if (captureNiriWindowImage(opts.cursor, img, capErr)) {
                    const std::string focusedOut = detectFocusedOutputName();
                    double scale = 1.0;
                    for (const auto& o : wl.outputs()) {
                        if (o.name == focusedOut) {
                            scale = o.effectiveScale();
                            break;
                        }
                    }
                    result = CapturedFrame{
                        .image = std::move(img),
                        .region = Region{0, 0, img.width, img.height, focusedOut},
                        .scale = scale,
                    };
                }
            } else if (auto hyprWin = getHyprlandActiveWindow(); hyprWin.has_value()) {
                result = wl.captureLogicalRegion(hyprWin->region, opts.cursor, capErr);
            } else {
                result = wl.captureFullOutput(detectFocusedOutputName(), opts.cursor, capErr);
            }
            break;
        }
        case Mode::Last: {
            const Region last = loadLastRegion(statePath);
            if (!last.isEmpty()) {
                result = wl.captureLogicalRegion(last, opts.cursor, capErr);
                break;
            }
            [[fallthrough]];
        }
        case Mode::Region:
        case Mode::Scroll: {
            SelectorLock lock;
            if (!opts.allowMultiple) {
                lock = acquireSelectorLock(capErr);
                if (!lock.acquired()) {
                    break;
                }
            }
            std::optional<Region> initialSel;
            if (!opts.reset) {
                const Region prev = loadLastRegion(statePath);
                if (!prev.isEmpty()) {
                    initialSel = prev;
                }
            }
            ShellScreenshotGuard shellGuard(true);
            const InteractiveOutcome io = wl.selectAndCaptureRegion(opts, initialSel, capErr);
            if (io.cancelled) {
                if (opts.json) {
                    writeJsonAborted(out);
                }
                return opts.geometryOnly ? 1 : 0;
            }
            if (io.hasCapture) {
                result = io.capture;
                if (!opts.geometryOnly && !result->region.isEmpty()) {
                    saveLastRegion(statePath, result->region);
                }
            }
            break;
        }
        case Mode::List:
        case Mode::Draw:
        case Mode::Finish:
            break;
    }

    if (!result.has_value()) {
        if (capErr.empty()) capErr = "screenshot capture failed";
        if (opts.json) {
            writeJsonError(out, capErr);
        } else {
            err << "Error: " << capErr << "\n";
        }
        return 1;
    }

    if (opts.mode != Mode::Region && opts.mode != Mode::Scroll && wantsEditor(opts)) {
        std::string editorError;
        if (editCapture(opts, result->image, editorError)) {
            return 0;
        }
        err << "Could not open screenshot editor, saving the plain capture: " << editorError << "\n";
    }
    return deliverScreenshot(opts, *result, out, err);
}

}  // namespace dms::screenshot
