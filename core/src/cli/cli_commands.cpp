#include "cli/cli_commands.hpp"

#include "brightness/sysfs_backend.hpp"
#include "cli/autostart_commands.hpp"
#include "cli/config_commands.hpp"
#include "cli/profile_commands.hpp"
#include "files/files_manager.hpp"
#include "iconfolders/iconfolders.hpp"
#include "ipc/json_codec.hpp"
#include "launcher/qtbase_runner.hpp"
#include "matugen/browser_themes.hpp"
#include "matugen/matugen_manager.hpp"
#include "plugins/registry_manager.hpp"
#include "screenshot/screenshot_runner.hpp"
#include "wayland/output_power.hpp"

#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDir>
#include <QTemporaryFile>
#include <QEventLoop>
#include <QLocalSocket>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QtGlobal>

#include <qrencode.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::cli {

namespace {

bool isLiveSocket(const std::string& path) {
    QLocalSocket sock;
    sock.connectToServer(QString::fromStdString(path));
    return sock.waitForConnected(200);
}

int callSocket(
    const std::string& sockPath,
    const std::string& method,
    const std::string& paramsJson,
    std::string& responseOut,
    std::string* errOut,
    int timeoutMs = 30000) {
    QLocalSocket sock;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    bool timedOut = false;
    bool failed = false;
    bool gotLine = false;

    std::string req = R"({"id":1,"method":")" + method + "\"";
    if (!paramsJson.empty()) {
        req += R"(,"params":)" + paramsJson;
    }
    req += "}\n";

    QObject::connect(&sock, &QLocalSocket::connected, &loop, [&]() {
        sock.write(req.data(), static_cast<qint64>(req.size()));
        sock.flush();
    });
    QObject::connect(&sock, &QLocalSocket::readyRead, &loop, [&]() {
        if (sock.canReadLine()) {
            const QByteArray resp = sock.readLine();
            responseOut.assign(resp.constData(), static_cast<size_t>(resp.size()));
            gotLine = true;
            loop.quit();
        }
    });
    QObject::connect(&sock, &QLocalSocket::errorOccurred, &loop, [&](QLocalSocket::LocalSocketError) {
        if (!gotLine) {
            failed = true;
            if (errOut != nullptr) {
                *errOut = sock.errorString().toStdString();
            }
            loop.quit();
        }
    });
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        if (errOut != nullptr) {
            *errOut = "timeout waiting for IPC response";
        }
        loop.quit();
    });

    timeout.start(timeoutMs);
    sock.connectToServer(QString::fromStdString(sockPath));
    if (!failed && !gotLine) {
        loop.exec();
    }
    return (!failed && !timedOut && gotLine) ? 0 : 1;
}

bool parseHexRgb(const std::string& hex, double& r, double& g, double& b) {
    std::string s = hex;
    if (!s.empty() && s.front() == '#') {
        s.erase(s.begin());
    }
    if (s.size() != 6) {
        return false;
    }
    unsigned int val = 0;
    std::istringstream iss(s);
    if (!(iss >> std::hex >> val)) {
        return false;
    }
    r = static_cast<double>((val >> 16) & 0xFF) / 255.0;
    g = static_cast<double>((val >> 8) & 0xFF) / 255.0;
    b = static_cast<double>(val & 0xFF) / 255.0;
    return true;
}

void rgbToHsl(double r, double g, double b, double& h, double& s, double& l) {
    const double mx = std::max({r, g, b});
    const double mn = std::min({r, g, b});
    l = (mx + mn) * 0.5;
    if (mx == mn) {
        h = 0.0;
        s = 0.0;
        return;
    }
    const double d = mx - mn;
    s = (l > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
    if (mx == r) {
        h = (g - b) / d + (g < b ? 6.0 : 0.0);
    } else if (mx == g) {
        h = (b - r) / d + 2.0;
    } else {
        h = (r - g) / d + 4.0;
    }
    h *= 60.0;
}

double hue2rgb(double p, double q, double t) {
    if (t < 0.0) t += 1.0;
    if (t > 1.0) t -= 1.0;
    if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    return p;
}

std::string hslToHex(double hDeg, double s, double l) {
    hDeg = std::fmod(std::fmod(hDeg, 360.0) + 360.0, 360.0);
    s = std::clamp(s, 0.0, 1.0);
    l = std::clamp(l, 0.0, 1.0);
    double r = l, g = l, b = l;
    if (s > 0.0) {
        const double q = (l < 0.5) ? l * (1.0 + s) : (l + s - l * s);
        const double p = 2.0 * l - q;
        const double hk = hDeg / 360.0;
        r = hue2rgb(p, q, hk + 1.0 / 3.0);
        g = hue2rgb(p, q, hk);
        b = hue2rgb(p, q, hk - 1.0 / 3.0);
    }
    auto toByte = [](double v) -> unsigned int {
        return static_cast<unsigned int>(std::clamp(std::llround(v * 255.0), 0LL, 255LL));
    };
    std::ostringstream oss;
    oss << '#' << std::hex << std::setfill('0')
        << std::setw(2) << toByte(r)
        << std::setw(2) << toByte(g)
        << std::setw(2) << toByte(b);
    return oss.str();
}

int runBrightnessCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    brightness::SysfsBackend sysfs;
    sysfs.rescan();
    const auto devs = sysfs.getDevices();
    if (args.size() < 2 || args[1] == "list") {
        for (const auto& d : devs) {
            out << d.id << " (" << d.deviceClass << "): " << d.currentPercent << "%\n";
        }
        return 0;
    }
    if (args[1] == "get" && args.size() >= 3) {
        for (const auto& d : devs) {
            if (d.id == args[2]) {
                out << d.currentPercent << "\n";
                return 0;
            }
        }
        err << "device not found: " << args[2] << "\n";
        return 1;
    }
    if ((args[1] == "set" || args[1] == "inc" || args[1] == "dec") && args.size() >= 4) {
        const int val = std::atoi(args[3].c_str());
        for (const auto& d : devs) {
            if (d.id != args[2]) {
                continue;
            }
            int target = val;
            if (args[1] == "inc") target = std::clamp(d.currentPercent + val, 0, 100);
            if (args[1] == "dec") target = std::clamp(d.currentPercent - val, 0, 100);
            std::string berr;
            if (!sysfs.setBrightnessWithExponent(d.id, target, false, 1.2, &berr)) {
                err << berr << "\n";
                return 1;
            }
            return 0;
        }
        err << "device not found: " << args[2] << "\n";
        return 1;
    }
    err << "Usage: dms-backend brightness <list|get <id>|set <id> <pct>|inc <id> <pct>|dec <id> <pct>>\n";
    return 2;
}

int runNotifyCli(const std::string& sock, const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    std::string appName = "DMS";
    std::string appIcon;
    std::string icon;
    std::string filePath;
    std::string urgency;
    std::string category;
    bool transient = false;
    bool printId = false;
    uint32_t replaceId = 0;
    int timeoutMs = -1;
    std::vector<std::string> hintSpecs;
    std::vector<std::string> actionSpecs;
    std::vector<std::string> pos;

    bool afterDash = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (afterDash) {
            pos.push_back(a);
            continue;
        }
        if (a == "--") {
            afterDash = true;
            continue;
        }
        auto takeVal = [&](std::string_view flag, std::string& dst) -> bool {
            if (a == flag) {
                if (i + 1 >= args.size()) {
                    err << "missing value for " << flag << "\n";
                    return false;
                }
                dst = args[++i];
                return true;
            }
            if (a.size() > flag.size() + 1 && a.starts_with(flag) && a[flag.size()] == '=') {
                dst = a.substr(flag.size() + 1);
                return true;
            }
            return false;
        };

        std::string tmp;
        if (a == "--help") {
            out << "Usage: dms notify [-a|--app name] [-i|--icon icon] [-n|--app-icon icon] "
                   "[-t|--timeout ms] [-u|--urgency level] [--file path] [-p] <summary> [body]\n";
            return 0;
        }
        if (a == "-a" || a == "--app-name" || a == "--app" ||
            a.starts_with("--app-name=") || a.starts_with("--app=")) {
            if (!takeVal(a.starts_with("--app-name") ? "--app-name" : (a.starts_with("--app") ? "--app" : "-a"), tmp)) {
                return 2;
            }
            appName = tmp;
        } else if (a == "-i" || a == "--icon" || a.starts_with("--icon=")) {
            if (!takeVal(a.starts_with("--icon") ? "--icon" : "-i", tmp)) return 2;
            icon = tmp;
        } else if (a == "-n" || a == "--app-icon" || a.starts_with("--app-icon=")) {
            if (!takeVal(a.starts_with("--app-icon") ? "--app-icon" : "-n", tmp)) return 2;
            appIcon = tmp;
        } else if (a == "--file" || a.starts_with("--file=")) {
            if (!takeVal("--file", tmp)) return 2;
            filePath = tmp;
        } else if (a == "-t" || a == "--expire-time" || a == "--timeout" ||
                   a.starts_with("--expire-time=") || a.starts_with("--timeout=")) {
            const std::string_view f = a.starts_with("--expire-time") ? std::string_view("--expire-time")
                                     : (a.starts_with("--timeout") ? std::string_view("--timeout")
                                                                   : std::string_view("-t"));
            if (!takeVal(f, tmp)) return 2;
            timeoutMs = std::atoi(tmp.c_str());
        } else if (a == "-u" || a == "--urgency" || a.starts_with("--urgency=")) {
            if (!takeVal(a.starts_with("--urgency") ? "--urgency" : "-u", tmp)) return 2;
            urgency = tmp;
        } else if (a == "--category" || a.starts_with("--category=")) {
            if (!takeVal("--category", tmp)) return 2;
            category = tmp;
        } else if (a == "-r" || a == "--replace-id" || a.starts_with("--replace-id=")) {
            if (!takeVal(a.starts_with("--replace-id") ? "--replace-id" : "-r", tmp)) return 2;
            replaceId = static_cast<uint32_t>(std::strtoul(tmp.c_str(), nullptr, 10));
        } else if (a == "-h" || a == "--hint" || a.starts_with("--hint=")) {
            if (!takeVal(a.starts_with("--hint") ? "--hint" : "-h", tmp)) return 2;
            hintSpecs.push_back(tmp);
        } else if (a == "-A" || a == "--action" || a.starts_with("--action=")) {
            if (!takeVal(a.starts_with("--action") ? "--action" : "-A", tmp)) return 2;
            actionSpecs.push_back(tmp);
        } else if (a == "-e" || a == "--transient") {
            transient = true;
        } else if (a == "-p" || a == "--print-id") {
            printId = true;
        } else if (!a.empty() && a[0] == '-') {
            err << "unknown notify flag: " << a << "\n";
            return 2;
        } else {
            pos.push_back(a);
        }
    }
    if (pos.empty()) {
        err << "Usage: dms notify [-a|--app app] [-i icon] [-t|--timeout ms] [--file path] <summary> [body]\n";
        return 2;
    }
    if (!filePath.empty() && !actionSpecs.empty()) {
        err << "--file and --action cannot be combined\n";
        return 2;
    }

    const std::string summary = pos[0];
    const std::string body = pos.size() > 1 ? pos[1] : "";
    if (icon.empty() && appName == "DMS") {
        icon = "dev.duxlabs.shell";
    }

    QStringList actions;
    if (!filePath.empty()) {
        actions << QStringLiteral("open") << QStringLiteral("Open")
                << QStringLiteral("folder") << QStringLiteral("Open Folder");
    } else {
        for (size_t idx = 0; idx < actionSpecs.size(); ++idx) {
            const std::string& spec = actionSpecs[idx];
            const size_t eq = spec.find('=');
            if (eq == std::string::npos) {
                actions << QString::number(idx) << QString::fromStdString(spec);
            } else {
                actions << QString::fromStdString(spec.substr(0, eq)) << QString::fromStdString(spec.substr(eq + 1));
            }
        }
    }

    QVariantMap hints;
    if (appName == "DMS") {
        hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("dev.duxlabs.shell"));
    }
    std::string resolvedFilePath;
    if (!filePath.empty()) {
        std::error_code ec;
        const fs::path abs = fs::absolute(fs::path(filePath), ec);
        resolvedFilePath = ec ? filePath : abs.string();
        const QString fileUri = QUrl::fromLocalFile(QString::fromStdString(resolvedFilePath)).toString(QUrl::FullyEncoded);
        hints.insert(QStringLiteral("image_path"), fileUri);
        hints.insert(QStringLiteral("image-path"), fileUri);
    }
    QString effectiveIcon = QString::fromStdString(icon);
    if (!appIcon.empty()) {
        effectiveIcon = QString::fromStdString(appIcon);
        if (!icon.empty()) {
            hints.insert(QStringLiteral("image-path"), QString::fromStdString(icon));
        }
    }
    if (!urgency.empty()) {
        uchar lvl = 1;
        if (urgency == "low" || urgency == "0") {
            lvl = 0;
        } else if (urgency == "normal" || urgency == "1") {
            lvl = 1;
        } else if (urgency == "critical" || urgency == "2") {
            lvl = 2;
        } else {
            err << "invalid urgency: " << urgency << "\n";
            return 2;
        }
        hints.insert(QStringLiteral("urgency"), QVariant::fromValue(lvl));
    }
    if (!category.empty()) {
        hints.insert(QStringLiteral("category"), QString::fromStdString(category));
    }
    if (transient) {
        hints.insert(QStringLiteral("transient"), true);
    }
    for (const auto& spec : hintSpecs) {
        const size_t c1 = spec.find(':');
        const size_t c2 = (c1 == std::string::npos) ? std::string::npos : spec.find(':', c1 + 1);
        if (c1 == std::string::npos || c2 == std::string::npos || c2 == c1 + 1) {
            err << "invalid hint: " << spec << "\n";
            return 2;
        }
        const std::string typ = spec.substr(0, c1);
        const QString name = QString::fromStdString(spec.substr(c1 + 1, c2 - c1 - 1));
        const std::string val = spec.substr(c2 + 1);
        if (typ == "string") {
            hints.insert(name, QString::fromStdString(val));
        } else if (typ == "int") {
            hints.insert(name, static_cast<qint32>(std::atoi(val.c_str())));
        } else if (typ == "double") {
            hints.insert(name, std::strtod(val.c_str(), nullptr));
        } else if (typ == "byte") {
            hints.insert(name, static_cast<uchar>(std::strtoul(val.c_str(), nullptr, 0)));
        } else if (typ == "boolean") {
            hints.insert(name, val == "true" || val == "1");
        } else {
            err << "invalid hint type: " << typ << "\n";
            return 2;
        }
    }

    QDBusInterface iface(
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"));
    const QDBusMessage reply = iface.call(
        QStringLiteral("Notify"),
        QString::fromStdString(appName),
        static_cast<uint>(replaceId),
        effectiveIcon,
        QString::fromStdString(summary),
        QString::fromStdString(body),
        actions,
        hints,
        timeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        err << reply.errorMessage().toStdString() << "\n";
        return 1;
    }
    uint notifId = 0;
    if (!reply.arguments().isEmpty()) {
        notifId = reply.arguments().first().toUInt();
        if (printId || actionSpecs.empty()) {
            out << notifId << "\n";
        }
    }
    if (!resolvedFilePath.empty() && notifId > 0) {
        ipc::JsonMutDoc doc;
        yyjson_mut_val* root = doc.setRootObj();
        doc.addUInt(root, "id", notifId);
        doc.addStr(root, "path", resolvedFilePath);
        std::string params = doc.toNdjson();
        if (!params.empty() && params.back() == '\n') {
            params.pop_back();
        }
        std::string resp, watchErr;
        (void)callSocket(sock, "notify.watchAction", params, resp, &watchErr);
    }
    return 0;
}

int runClipboardCli(const std::string& sock, const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    const std::string sub = args.size() >= 2 ? args[1] : "list";
    if (sub == "paste") {
        const QString wlPaste = QStandardPaths::findExecutable(QStringLiteral("wl-paste"));
        if (wlPaste.isEmpty()) {
            err << "wl-paste not found\n";
            return 1;
        }
        QStringList pasteArgs{QStringLiteral("--no-newline")};
        for (size_t i = 2; i < args.size(); ++i) {
            if ((args[i] == "-t" || args[i] == "--type") && i + 1 < args.size()) {
                pasteArgs << QStringLiteral("--type") << QString::fromStdString(args[++i]);
            } else if (args[i] == "-p" || args[i] == "--primary") {
                pasteArgs << QStringLiteral("--primary");
            }
        }
        QProcess proc;
        proc.start(wlPaste, pasteArgs);
        if (!proc.waitForFinished(3000) || proc.exitCode() != 0) {
            const QByteArray stderrBytes = proc.readAllStandardError();
            if (!stderrBytes.isEmpty()) {
                err.write(stderrBytes.constData(), stderrBytes.size());
            }
            return proc.exitCode() != 0 ? proc.exitCode() : 1;
        }
        const QByteArray data = proc.readAllStandardOutput();
        out.write(data.constData(), data.size());
        return out.good() ? 0 : 1;
    }

    if (sub == "copy") {
        std::string mimeType;
        std::vector<std::string> pos;
        bool afterDash = false;
        for (size_t i = 2; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (afterDash) {
                pos.push_back(a);
                continue;
            }
            if (a == "--") {
                afterDash = true;
                continue;
            }
            if ((a == "-t" || a == "--type") && i + 1 < args.size()) {
                mimeType = args[++i];
            } else if (a == "-f" || a == "--foreground" || a == "-o" || a == "--paste-once") {
                // Accepted for CLI compatibility; wl-copy handles background selection persistence.
            } else if (!a.empty() && a[0] == '-') {
                err << "unknown clipboard copy flag: " << a << "\n";
                return 2;
            } else {
                pos.push_back(a);
            }
        }
        std::string payload;
        if (!pos.empty()) {
            payload = pos[0];
        } else {
            payload.assign((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        }
        const QString wlCopy = QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
        if (wlCopy.isEmpty()) {
            err << "wl-copy not found\n";
            return 1;
        }
        QStringList copyArgs;
        if (!mimeType.empty()) {
            copyArgs << QStringLiteral("--type") << QString::fromStdString(mimeType);
        }
        QProcess proc;
        proc.start(wlCopy, copyArgs);
        if (!proc.waitForStarted(1500)) {
            err << "wl-copy failed to start\n";
            return 1;
        }
        if (!payload.empty()) {
            proc.write(payload.data(), static_cast<qint64>(payload.size()));
        }
        proc.closeWriteChannel();
        if (!proc.waitForFinished(3000) || proc.exitCode() != 0) {
            err << "wl-copy failed\n";
            return 1;
        }
        return 0;
    }

    std::string method = "clipboard.getHistory";
    std::string params;
    if (sub == "clear") {
        method = "clipboard.clearHistory";
    } else if (sub == "get" && args.size() >= 3) {
        method = "clipboard.getEntry";
        params = R"({"id":)" + std::to_string(std::strtoull(args[2].c_str(), nullptr, 10)) + "}";
    } else if (sub == "delete" && args.size() >= 3) {
        method = "clipboard.deleteEntry";
        params = R"({"id":)" + std::to_string(std::strtoull(args[2].c_str(), nullptr, 10)) + "}";
    }
    std::string resp, e;
    const int rc = callSocket(sock, method, params, resp, &e);
    if (rc != 0) {
        err << "dms-backend: " << e << "\n";
        return rc;
    }
    out << resp;
    return 0;
}

std::vector<std::string> readNullDelimitedTokens(const fs::path& filePath) {
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        return {};
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> tokens;
    size_t start = 0;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\0') {
            if (i > start) {
                tokens.emplace_back(raw.substr(start, i - start));
            }
            start = i + 1;
        }
    }
    if (start < raw.size()) {
        tokens.emplace_back(raw.substr(start));
    }
    return tokens;
}

std::string readProcEnvValue(const fs::path& procDir, std::string_view key) {
    for (const auto& entry : readNullDelimitedTokens(procDir / "environ")) {
        if (entry.size() > key.size() && entry.compare(0, key.size(), key) == 0 && entry[key.size()] == '=') {
            return entry.substr(key.size() + 1);
        }
    }
    return {};
}

pid_t readProcPPid(const fs::path& procDir) {
    std::ifstream in(procDir / "status");
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("PPid:")) {
            const char* p = line.c_str() + 5;
            while (*p == ' ' || *p == '\t') {
                ++p;
            }
            const long val = std::strtol(p, nullptr, 10);
            return val > 0 ? static_cast<pid_t>(val) : -1;
        }
    }
    return -1;
}

std::string normalizePath(const std::string& p) {
    if (p.empty()) {
        return {};
    }
    std::error_code ec;
    const fs::path can = fs::weakly_canonical(p, ec);
    return (!ec && !can.empty()) ? can.string() : fs::path(p).lexically_normal().string();
}

}  // namespace

std::string discoverSocketPath(const std::string& explicitSocket) {
    if (!explicitSocket.empty()) {
        return explicitSocket;
    }
    if (const char* envSock = std::getenv("DMS_SOCKET");
        envSock != nullptr && envSock[0] != '\0' && isLiveSocket(envSock)) {
        return envSock;
    }
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    const fs::path rtDir = (rt != nullptr && rt[0] != '\0') ? fs::path(rt) : fs::path("/tmp");
    std::error_code ec;
    if (fs::exists(rtDir, ec)) {
        std::string bestSock;
        long bestPid = -1;
        for (const auto& ent : fs::directory_iterator(rtDir, ec)) {
            const std::string fn = ent.path().filename().string();
            if (!fn.starts_with("dms-") || !fn.ends_with(".sock")) {
                continue;
            }
            const std::string mid = fn.substr(4, fn.size() - 9);
            const bool isNumericPid = !mid.empty() && std::all_of(mid.begin(), mid.end(), [](unsigned char c) {
                return std::isdigit(c) != 0;
            });
            long pid = -1;
            if (isNumericPid) {
                pid = std::strtol(mid.c_str(), nullptr, 10);
                if (pid <= 0 || ::kill(static_cast<pid_t>(pid), 0) != 0) {
                    continue;
                }
            }
            if (isLiveSocket(ent.path().string())) {
                if (bestSock.empty() || pid > bestPid) {
                    bestSock = ent.path().string();
                    bestPid = pid;
                }
            }
        }
        if (!bestSock.empty()) {
            return bestSock;
        }
    }
    return (rtDir / ("dms-cpp-" + std::to_string(::getpid()) + ".sock")).string();
}

bool hasQuickshellTargetArg(const std::vector<std::string>& args) {
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string_view a(args[i]);
        if (a == "-i" || a == "--id" || a.starts_with("--id=") || a == "--pid" || a.starts_with("--pid=") ||
            a == "-p" || a == "--path" || a.starts_with("--path=") || a.starts_with("-p=") || a == "-c" ||
            a == "--config" || a.starts_with("--config=") || a.starts_with("-c=") || a == "-m" ||
            a == "--manifest" || a.starts_with("--manifest=") || a == "-h" || a == "--help") {
            return true;
        }
    }
    return false;
}

bool isDmsUiProcess(
    pid_t /*pid*/, const std::string& procDir, const std::string& expectedShellDir, const std::string& procRoot) {
    const auto tokens = readNullDelimitedTokens(fs::path(procDir) / "cmdline");
    if (tokens.empty()) {
        return false;
    }
    const std::string exeBase = fs::path(tokens[0]).filename().string();
    if (exeBase == "dms" && tokens.size() >= 2 && tokens[1] == "qs") {
        return true;
    }

    if (!expectedShellDir.empty()) {
        const std::string normExpected = normalizePath(expectedShellDir);
        for (size_t i = 1; i < tokens.size(); ++i) {
            const std::string_view a(tokens[i]);
            std::string candidate;
            if ((a == "-p" || a == "--path") && i + 1 < tokens.size()) {
                candidate = tokens[i + 1];
            } else if (a.starts_with("--path=")) {
                candidate = std::string(a.substr(7));
            }
            if (!candidate.empty() && normalizePath(candidate) == normExpected) {
                return true;
            }
        }
    }

    if (exeBase == "qs" || exeBase == "quickshell" || exeBase == "dms") {
        const pid_t ppid = readProcPPid(procDir);
        if (ppid > 0) {
            std::ifstream commIn(fs::path(procRoot) / std::to_string(ppid) / "comm");
            std::string comm;
            std::getline(commIn, comm);
            if (!comm.empty() && comm.back() == '\n') {
                comm.pop_back();
            }
            if (comm == "dms") {
                return true;
            }
        }
    }
    return false;
}

std::optional<pid_t> discoverQuickshellUiPid(
    const std::string& runtimeDir,
    const std::string& callerDisplay,
    const std::string& expectedShellDir,
    const std::string& procRoot) {
    if (runtimeDir.empty()) {
        return std::nullopt;
    }
    const fs::path byPidDir = fs::path(runtimeDir) / "quickshell" / "by-pid";
    std::error_code ec;
    if (!fs::exists(byPidDir, ec) || !fs::is_directory(byPidDir, ec)) {
        return std::nullopt;
    }

    std::optional<pid_t> bestPid;
    for (const auto& ent : fs::directory_iterator(byPidDir, ec)) {
        const std::string pidStr = ent.path().filename().string();
        if (pidStr.empty() || !std::all_of(pidStr.begin(), pidStr.end(), [](unsigned char ch) {
                return std::isdigit(ch) != 0;
            })) {
            continue;
        }
        const long parsed = std::strtol(pidStr.c_str(), nullptr, 10);
        if (parsed <= 0) {
            continue;
        }
        const pid_t pid = static_cast<pid_t>(parsed);
        const fs::path ipcSock = ent.path() / "ipc.sock";
        if (!fs::is_socket(ipcSock, ec)) {
            continue;
        }
        const fs::path procDir = fs::path(procRoot) / pidStr;
        if (!fs::exists(procDir, ec)) {
            continue;
        }
        if (procRoot == "/proc" && ::kill(pid, 0) != 0) {
            continue;
        }
        if (!isDmsUiProcess(pid, procDir.string(), expectedShellDir, procRoot)) {
            continue;
        }
        if (!callerDisplay.empty()) {
            const std::string procDisplay = readProcEnvValue(procDir, "WAYLAND_DISPLAY");
            if (procDisplay != callerDisplay) {
                continue;
            }
        }
        if (!bestPid.has_value() || pid > *bestPid) {
            bestPid = pid;
        }
    }
    return bestPid;
}

std::vector<std::string> buildQuickshellIpcArgs(
    const std::vector<std::string>& args,
    std::optional<pid_t> uiPid,
    const std::string& fallbackShellDir) {
    std::vector<std::string> outArgs;
    outArgs.emplace_back("ipc");
    if (args.size() > 1 && !hasQuickshellTargetArg(args)) {
        if (uiPid.has_value()) {
            outArgs.emplace_back("--pid");
            outArgs.emplace_back(std::to_string(*uiPid));
        } else if (!fallbackShellDir.empty()) {
            outArgs.emplace_back("-p");
            outArgs.emplace_back(fallbackShellDir);
        }
    }
    for (size_t i = 1; i < args.size(); ++i) {
        outArgs.push_back(args[i]);
    }
    return outArgs;
}

bool renderQrTerminal(
    const std::string& text, char eccLevel, bool invert, std::ostream& out, std::string* errOut) {
    QRecLevel lvl = QR_ECLEVEL_M;
    switch (eccLevel) {
        case 'L':
        case 'l': lvl = QR_ECLEVEL_L; break;
        case 'Q':
        case 'q': lvl = QR_ECLEVEL_Q; break;
        case 'H':
        case 'h': lvl = QR_ECLEVEL_H; break;
        default: break;
    }
    QRcode* qr = QRcode_encodeString(text.c_str(), 0, lvl, QR_MODE_8, 1);
    if (qr == nullptr) {
        if (errOut != nullptr) {
            *errOut = "QRcode_encodeString failed";
        }
        return false;
    }
    const int w = qr->width;
    auto bitAt = [&](int x, int y) -> bool {
        if (x < 0 || y < 0 || x >= w || y >= w) {
            return invert;
        }
        const bool dark = (qr->data[y * w + x] & 1) != 0;
        return invert ? !dark : dark;
    };
    const int pad = 1;
    for (int y = -pad; y < w + pad; y += 2) {
        for (int x = -pad; x < w + pad; ++x) {
            const bool top = bitAt(x, y);
            const bool bot = bitAt(x, y + 1);
            if (top && bot) {
                out << "\xE2\x96\x88";      // █
            } else if (top && !bot) {
                out << "\xE2\x96\x80";      // ▀
            } else if (!top && bot) {
                out << "\xE2\x96\x84";      // ▄
            } else {
                out << ' ';
            }
        }
        out << '\n';
    }
    QRcode_free(qr);
    return true;
}

Palette16 generateDank16(const std::string& primaryHex, bool lightTheme) {
    double r = 0.25, g = 0.5, b = 0.9;
    parseHexRgb(primaryHex, r, g, b);
    double h = 210.0, s = 0.7, l = 0.5;
    rgbToHsl(r, g, b, h, s, l);

    Palette16 p;
    if (lightTheme) {
        p.colors[0] = hslToHex(h, 0.14, 0.96);
        p.colors[8] = hslToHex(h, 0.10, 0.58);
        p.colors[7] = hslToHex(h, 0.12, 0.22);
        p.colors[15] = hslToHex(h, 0.14, 0.10);
    } else {
        p.colors[0] = hslToHex(h, 0.16, 0.08);
        p.colors[8] = hslToHex(h, 0.12, 0.36);
        p.colors[7] = hslToHex(h, 0.12, 0.80);
        p.colors[15] = hslToHex(h, 0.10, 0.94);
    }
    const double baseL = lightTheme ? 0.42 : 0.62;
    const double brightL = lightTheme ? 0.34 : 0.74;
    const double sat = std::max(0.55, s);
    constexpr double kAnsiHues[6] = {0.0, 120.0, 45.0, 215.0, 290.0, 180.0};
    for (int i = 0; i < 6; ++i) {
        const double hue = 0.85 * kAnsiHues[i] + 0.15 * h;
        p.colors[1 + i] = hslToHex(hue, sat, baseL);
        p.colors[9 + i] = hslToHex(hue, std::min(1.0, sat + 0.08), brightL);
    }
    return p;
}

std::string secretServiceStatus() {
    const auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return "unable to verify";
    const QString service = QStringLiteral("org.freedesktop.secrets");
    auto query = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("NameHasOwner"));
    query.setArguments({service});
    const QDBusReply<bool> owner = bus.call(query, QDBus::Block, 1500);
    if (!owner.isValid()) return "unavailable";
    if (!owner.value()) {
        query = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
            QStringLiteral("org.freedesktop.DBus"), QStringLiteral("ListActivatableNames"));
        const QDBusReply<QStringList> available = bus.call(query, QDBus::Block, 1500);
        if (!available.isValid()) return "unavailable";
        return available.value().contains(service) ? "installed, not running" : "no Secret Service";
    }
    query = QDBusMessage::createMethodCall(
        service, QStringLiteral("/org/freedesktop/secrets"), QStringLiteral("org.freedesktop.Secret.Service"),
        QStringLiteral("ReadAlias"));
    query.setArguments({QStringLiteral("default")});
    query.setAutoStartService(false);
    const QDBusReply<QDBusObjectPath> collection = bus.call(query, QDBus::Block, 1500);
    if (!collection.isValid()) return "unavailable";
    return collection.value().path() == QStringLiteral("/") ? "no default keyring" : "available";
}

int runDoctor(bool jsonOutput, std::ostream& out) {
    const bool hasWayland = std::getenv("WAYLAND_DISPLAY") != nullptr && std::getenv("WAYLAND_DISPLAY")[0] != '\0';
    const bool hasDbus = std::getenv("DBUS_SESSION_BUS_ADDRESS") != nullptr;
    const bool hasQs = !QStandardPaths::findExecutable(QStringLiteral("qs")).isEmpty();
    const bool hasQtBase = launcher::qtBaseLibraryAvailable({});
    const std::string sock = discoverSocketPath();
    const bool sockAlive = isLiveSocket(sock);
    const auto keyring = secretServiceStatus();

    if (jsonOutput) {
        ipc::JsonMutDoc doc;
        yyjson_mut_val* root = doc.setRootObj();
        doc.addStr(root, "qtVersion", qVersion());
        doc.addBool(root, "wayland", hasWayland);
        doc.addBool(root, "dbusSession", hasDbus);
        doc.addBool(root, "quickshellInPath", hasQs);
        doc.addStr(root, "secretService", keyring);
        doc.addBool(root, "libduxQtRuntime", hasQtBase);
        doc.addBool(root, "daemonConnected", sockAlive);
        doc.addStr(root, "socketPath", sock);
        out << doc.toNdjson();
    } else {
        out << "DMS C++20 Doctor\n"
            << "  Qt6 Runtime:      " << qVersion() << "\n"
            << "  WAYLAND_DISPLAY:  " << (hasWayland ? "ok" : "unset") << "\n"
            << "  DBUS Session:     " << (hasDbus ? "ok" : "unset") << "\n"
            << "  Keyring:          " << keyring << "\n"
            << "  Quickshell (qs):  " << (hasQs ? "found" : "missing") << "\n"
            << "  dux-qt-runtime:   " << (hasQtBase ? "found" : "missing") << "\n"
            << "  DMS Socket:       " << (sockAlive ? sock : "offline") << "\n";
    }
    return 0;
}

int runMatugenCli(const std::string& sock, const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    if (args.size() < 2) {
        err << "Usage: dms matugen <queue|generate|check|preview|qtengine> [flags]\n";
        return 2;
    }
    const std::string& sub = args[1];

    if (sub == "check") {
        out << matugen::MatugenManager::checkTemplatesJson() << "\n";
        return 0;
    }

    auto parseFlags = [&](size_t startIdx, auto&& onFlag) {
        for (size_t i = startIdx; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (!a.starts_with("--")) continue;
            std::string_view key(a);
            key.remove_prefix(2);
            std::string val;
            bool hasEq = false;
            if (const size_t eq = key.find('='); eq != std::string_view::npos) {
                val = std::string(key.substr(eq + 1));
                key = key.substr(0, eq);
                hasEq = true;
            }
            auto nextVal = [&]() -> std::string {
                if (hasEq) return val;
                if (i + 1 < args.size()) return args[++i];
                return {};
            };
            auto boolVal = [&]() -> bool {
                if (!hasEq) return true;
                return val != "false" && val != "0" && val != "no";
            };
            onFlag(key, hasEq, val, nextVal, boolVal);
        }
    };

    if (sub == "preview") {
        std::string sourceColor, imagePath, spec;
        double contrast = 0.0;
        parseFlags(2, [&](std::string_view key, bool, const std::string&, auto nextVal, auto) {
            if (key == "source-color") sourceColor = nextVal();
            else if (key == "image") imagePath = nextVal();
            else if (key == "spec") spec = nextVal();
            else if (key == "contrast") {
                try { contrast = std::stod(nextVal()); } catch (...) {}
            }
        });
        std::string perr;
        auto res = matugen::MatugenManager::previewSchemesJson(sourceColor, contrast, imagePath, spec, &perr);
        if (!res.has_value()) {
            err << "Failed to generate Matugen previews: " << perr << "\n";
            return 1;
        }
        out << *res << "\n";
        return 0;
    }

    if (sub == "qtengine") {
        std::string cfgDir, iconTheme;
        parseFlags(2, [&](std::string_view key, bool, const std::string&, auto nextVal, auto) {
            if (key == "config-dir") cfgDir = nextVal();
            else if (key == "icon-theme") iconTheme = nextVal();
        });
        std::string qerr;
        if (!matugen::MatugenManager::syncQtengineConfig(cfgDir, iconTheme, &qerr)) {
            err << "Failed to sync qtengine config: " << qerr << "\n";
            return 1;
        }
        return 0;
    }

    if (sub == "icon-folders") {
        iconfolders::Options ifOpts;
        bool clearAll = false;
        bool probe = false;
        parseFlags(2, [&](std::string_view key, bool, const std::string&, auto nextVal, auto boolVal) {
            if (key == "icon-theme") ifOpts.iconTheme = nextVal();
            else if (key == "mode") ifOpts.mode = nextVal();
            else if (key == "state-dir") ifOpts.stateDir = nextVal();
            else if (key == "clear") clearAll = boolVal();
            else if (key == "probe") probe = boolVal();
            else if (key == "app-style") ifOpts.appStyle = nextVal();
            else if (key == "shape") ifOpts.shape = nextVal();
            else if (key == "gradient") ifOpts.gradient = boolVal();
            else if (key == "tile-color") ifOpts.tileColor = nextVal();
            else if (key == "color-source") ifOpts.colorSource = nextVal();
            else if (key == "tile-style") ifOpts.tileStyle = nextVal();
            else if (key == "tile-tone") { try { ifOpts.tileTone = std::stoi(nextVal()); } catch (...) {} }
            else if (key == "own-tone") { try { ifOpts.ownTone = std::stoi(nextVal()); } catch (...) {} }
            else if (key == "file-style") ifOpts.fileStyle = nextVal();
            else if (key == "no-highlight") ifOpts.noHighlight = boolVal();
            else if (key == "own-tile") ifOpts.ownTile = nextVal();
            else if (key == "no-initials") ifOpts.noInitials = boolVal();
            else if (key == "shadow") ifOpts.shadow = boolVal();
            else if (key == "finish-strength") { try { ifOpts.finishStrength = std::stoi(nextVal()); } catch (...) {} }
        });
        std::string verr;
        if (!iconfolders::validateFileStyle(ifOpts.fileStyle, verr) ||
            !iconfolders::validateAppStyle(ifOpts.appStyle, verr)) {
            err << verr << "\n";
            return 1;
        }
        if (ifOpts.stateDir.empty()) {
            const char* xdgCache = std::getenv("XDG_CACHE_HOME");
            const char* home = std::getenv("HOME");
            const fs::path base = (xdgCache && xdgCache[0]) ? fs::path(xdgCache)
                                                           : (fs::path(home ? home : "/tmp") / ".cache");
            ifOpts.stateDir = (base / "dms").string();
        }
        if (probe) {
            out << iconfolders::serializeProbeJson(iconfolders::probeTheme(ifOpts)) << "\n";
            return 0;
        }
        iconfolders::ApplyState st;
        std::string aerr;
        if (!iconfolders::runIconFolders(ifOpts, clearAll, st, aerr)) {
            err << "Failed to update folder icons: " << aerr << "\n";
            return 1;
        }
        out << iconfolders::serializeApplyStateJson(st) << "\n";
        return 0;
    }

    if (sub == "generate" || sub == "queue") {
        matugen::Options opts;
        bool wait = true;
        int timeoutMs = 90000;
        parseFlags(2, [&](std::string_view key, bool, const std::string&, auto nextVal, auto boolVal) {
            if (key == "state-dir") opts.stateDir = nextVal();
            else if (key == "shell-dir") opts.shellDir = nextVal();
            else if (key == "config-dir") opts.configDir = nextVal();
            else if (key == "kind") opts.kind = nextVal();
            else if (key == "value") opts.value = nextVal();
            else if (key == "mode") opts.mode = nextVal();
            else if (key == "icon-theme") opts.iconTheme = nextVal();
            else if (key == "matugen-type") opts.matugenType = nextVal();
            else if (key == "run-user-templates") opts.runUserTemplates = boolVal();
            else if (key == "stock-colors") opts.stockColors = nextVal();
            else if (key == "sync-mode-with-portal") opts.syncModeWithPortal = boolVal();
            else if (key == "chromium-policy") opts.chromiumPolicy = boolVal();
            else if (key == "browser-profiles") opts.browserProfiles = boolVal();
            else if (key == "surface-tint") opts.surfaceTint = nextVal();
            else if (key == "terminals-always-dark") opts.terminalsAlwaysDark = boolVal();
            else if (key == "terminal-opacity") {
                try { opts.terminalOpacity = std::stoi(nextVal()); } catch (...) {}
            } else if (key == "terminal-palette") opts.terminalPalette = nextVal();
            else if (key == "skip-templates") opts.skipTemplates = nextVal();
            else if (key == "contrast") {
                try { opts.contrast = std::stod(nextVal()); } catch (...) {}
            } else if (key == "source-mode") opts.sourceMode = nextVal();
            else if (key == "seed-color") opts.seedColor = nextVal();
            else if (key == "spec") opts.spec = nextVal();
            else if (key == "icon-folders") opts.iconFolders = boolVal();
            else if (key == "icon-app-style") opts.iconAppStyle = nextVal();
            else if (key == "icon-shape") opts.iconShape = nextVal();
            else if (key == "icon-gradient") opts.iconGradient = boolVal();
            else if (key == "icon-tile-color") opts.iconTileColor = nextVal();
            else if (key == "icon-color-source") opts.iconColorSource = nextVal();
            else if (key == "icon-tile-style") opts.iconTileStyle = nextVal();
            else if (key == "icon-tile-tone") { try { opts.iconTileTone = std::stoi(nextVal()); } catch (...) {} }
            else if (key == "icon-own-tone") { try { opts.iconOwnTone = std::stoi(nextVal()); } catch (...) {} }
            else if (key == "icon-file-style") opts.iconFileStyle = nextVal();
            else if (key == "icon-no-highlight") opts.iconNoHighlight = boolVal();
            else if (key == "icon-own-tile") opts.iconOwnTile = nextVal();
            else if (key == "icon-no-initials") opts.iconNoInitials = boolVal();
            else if (key == "icon-shadow") opts.iconShadow = boolVal();
            else if (key == "icon-finish-strength") { try { opts.iconFinishStrength = std::stoi(nextVal()); } catch (...) {} }
            else if (key == "wait") wait = boolVal();
            else if (key == "timeout") {
                const std::string tv = nextVal();
                if (!tv.empty()) {
                    try {
                        timeoutMs = std::max(1000, std::stoi(tv) * (tv.back() == 's' ? 1000 : 1));
                    } catch (...) {}
                }
            }
        });

        if (sub == "queue" && !sock.empty() && isLiveSocket(sock)) {
            ipc::JsonMutDoc pdoc;
            yyjson_mut_val* obj = pdoc.setRootObj();
            pdoc.addStr(obj, "stateDir", opts.stateDir);
            pdoc.addStr(obj, "shellDir", opts.shellDir);
            pdoc.addStr(obj, "configDir", opts.configDir);
            pdoc.addStr(obj, "kind", opts.kind);
            pdoc.addStr(obj, "value", opts.value);
            pdoc.addStr(obj, "mode", opts.mode);
            pdoc.addStr(obj, "iconTheme", opts.iconTheme);
            pdoc.addStr(obj, "matugenType", opts.matugenType);
            pdoc.addDouble(obj, "contrast", opts.contrast);
            pdoc.addStr(obj, "sourceMode", opts.sourceMode);
            pdoc.addStr(obj, "seedColor", opts.seedColor);
            pdoc.addStr(obj, "spec", opts.spec);
            pdoc.addStr(obj, "stockColors", opts.stockColors);
            pdoc.addStr(obj, "skipTemplates", opts.skipTemplates);
            pdoc.addStr(obj, "terminalPalette", opts.terminalPalette);
            pdoc.addInt(obj, "terminalOpacity", opts.terminalOpacity);
            pdoc.addBool(obj, "runUserTemplates", opts.runUserTemplates);
            pdoc.addBool(obj, "colorsOnly", opts.colorsOnly);
            pdoc.addBool(obj, "syncModeWithPortal", opts.syncModeWithPortal);
            pdoc.addBool(obj, "chromiumPolicy", opts.chromiumPolicy);
            pdoc.addBool(obj, "browserProfiles", opts.browserProfiles);
            pdoc.addStr(obj, "surfaceTint", opts.surfaceTint);
            pdoc.addBool(obj, "terminalsAlwaysDark", opts.terminalsAlwaysDark);
            pdoc.addBool(obj, "iconFolders", opts.iconFolders);
            pdoc.addStr(obj, "iconAppStyle", opts.iconAppStyle);
            if (!opts.iconShape.empty()) pdoc.addStr(obj, "iconShape", opts.iconShape);
            pdoc.addBool(obj, "iconGradient", opts.iconGradient);
            pdoc.addStr(obj, "iconTileColor", opts.iconTileColor);
            pdoc.addStr(obj, "iconColorSource", opts.iconColorSource);
            pdoc.addStr(obj, "iconTileStyle", opts.iconTileStyle);
            pdoc.addInt(obj, "iconTileTone", opts.iconTileTone);
            pdoc.addInt(obj, "iconOwnTone", opts.iconOwnTone);
            pdoc.addStr(obj, "iconFileStyle", opts.iconFileStyle);
            pdoc.addBool(obj, "iconNoHighlight", opts.iconNoHighlight);
            pdoc.addStr(obj, "iconOwnTile", opts.iconOwnTile);
            pdoc.addBool(obj, "iconNoInitials", opts.iconNoInitials);
            pdoc.addBool(obj, "iconShadow", opts.iconShadow);
            pdoc.addInt(obj, "iconFinishStrength", opts.iconFinishStrength);
            pdoc.addBool(obj, "wait", wait);

            size_t len = 0;
            char* rawParams = yyjson_mut_write(pdoc.raw(), YYJSON_WRITE_NOFLAG, &len);
            if (rawParams != nullptr) {
                const std::string paramsStr(rawParams, len);
                std::free(rawParams);
                std::string resp, ipcErr;
                if (callSocket(sock, "matugen.queue", paramsStr, resp, &ipcErr, timeoutMs) == 0) {
                    auto rdoc = ipc::JsonDoc::parse(resp);
                    if (rdoc.valid()) {
                        if (auto rerr = ipc::json::getStr(rdoc.root(), "error")) {
                            err << "Theme generation failed: " << *rerr << "\n";
                            return 1;
                        }
                        yyjson_val* resObj = yyjson_obj_get(rdoc.root(), "result");
                        const bool noChanges = ipc::json::getBool(resObj, "noChanges").value_or(false);
                        const std::string msg(ipc::json::getStr(resObj, "message").value_or(""));
                        if (noChanges || msg == "cancelled") {
                            return 2;
                        }
                        out << (wait ? "Theme generation completed\n" : "Theme generation queued\n");
                        return 0;
                    }
                }
            }
        }

        matugen::BuildResult res;
        std::string berr;
        if (!matugen::MatugenManager::runBuild(opts, &res, &berr)) {
            err << "Theme generation failed: " << berr << "\n";
            return 1;
        }
        if (!res.changed) {
            return 2;
        }
        out << "Theme generation completed\n";
        return 0;
    }

    err << "Unknown matugen subcommand: " << sub << "\n";
    return 2;
}

std::optional<int> dispatchSubcommand(
    const std::vector<std::string>& args,
    const std::string& socketOverride,
    std::ostream& out,
    std::ostream& err) {
    const std::string cmd = args.empty() ? "serve" : args[0];
    if (cmd == "serve" || cmd == "debug-srv" || cmd == "run") {
        return std::nullopt;
    }

    if (cmd == "version") {
        out << "dms 0.5.0-cpp (Qt " << qVersion() << ")\n";
        return 0;
    }

    if (cmd == "completion") {
        const std::string shell = args.size() >= 2 ? args[1] : "bash";
        if (shell == "bash") {
            out << "_dms_complete() {\n"
                   "  local cmds=\"serve run version ping call config autostart brightness clipboard notify qr dank16 matugen randr dpms doctor ipc backup kill restart open trash plugins themes color screenshot keybinds windowrules systemd greeter update completion\"\n"
                   "  COMPREPLY=($(compgen -W \"$cmds\" -- \"${COMP_WORDS[1]}\"))\n"
                   "}\ncomplete -F _dms_complete dms\n";
            return 0;
        }
        if (shell == "zsh") {
            out << "#compdef dms\n_dms() {\n"
                   "  local -a cmds=(serve run version ping call config autostart brightness clipboard notify qr dank16 matugen randr dpms doctor ipc backup kill restart open trash plugins themes color screenshot keybinds windowrules systemd greeter update completion)\n"
                   "  _describe 'command' cmds\n"
                   "}\n_dms \"$@\"\n";
            return 0;
        }
        if (shell == "fish") {
            out << "complete -c dms -f -a 'serve run version ping call config autostart brightness clipboard notify qr dank16 matugen randr dpms doctor ipc backup kill restart open trash plugins themes color screenshot keybinds windowrules systemd greeter update completion'\n";
            return 0;
        }
        err << "Unsupported shell: " << shell << "\n";
        return 2;
    }

    if (cmd == "config") {
        return runConfigCli(args, out, err);
    }

    const std::string sock = discoverSocketPath(socketOverride);

    if (cmd == "ping") {
        std::string resp, e;
        const int rc = callSocket(sock, "ping", {}, resp, &e);
        if (rc != 0) {
            err << "dms-backend: " << e << "\n";
            return rc;
        }
        out << resp;
        return 0;
    }

    if (cmd == "call") {
        if (args.size() < 2) {
            err << "Usage: dms-backend call <method> [json_params]\n";
            return 2;
        }
        std::string resp, e;
        const std::string params = (args.size() >= 3) ? args[2] : std::string{};
        const int rc = callSocket(sock, args[1], params, resp, &e);
        if (rc != 0) {
            err << "dms-backend: " << e << "\n";
            return rc;
        }
        out << resp;
        return 0;
    }

    if (cmd == "brightness") {
        return runBrightnessCli(args, out, err);
    }

    if (cmd == "notify") {
        return runNotifyCli(sock, args, out, err);
    }

    if (cmd == "qr") {
        if (args.size() < 2) {
            err << "Usage: dms-backend qr <text> [--invert] [--ecc L|M|Q|H]\n";
            return 2;
        }
        bool invert = false;
        char ecc = 'M';
        std::string text = args[1];
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--invert") {
                invert = true;
            } else if (args[i] == "--ecc" && i + 1 < args.size()) {
                ecc = args[++i][0];
            }
        }
        std::string qerr;
        if (!renderQrTerminal(text, ecc, invert, out, &qerr)) {
            err << qerr << "\n";
            return 1;
        }
        return 0;
    }

    if (cmd == "dank16") {
        std::string seed = (args.size() >= 2 && !args[1].starts_with('-')) ? args[1] : "#7aa2f7";
        bool light = false;
        bool jsonOut = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--light") light = true;
            if (args[i] == "--json") jsonOut = true;
        }
        const Palette16 pal = generateDank16(seed, light);
        if (jsonOut) {
            ipc::JsonMutDoc doc;
            yyjson_mut_val* root = doc.setRootObj();
            for (int i = 0; i < 16; ++i) {
                const std::string key = "color" + std::to_string(i);
                yyjson_mut_val* cobj = doc.newObj();
                doc.addStr(cobj, "hex", pal.colors[i]);
                yyjson_mut_obj_add(root, yyjson_mut_strncpy(doc.raw(), key.data(), key.size()), cobj);
            }
            out << doc.toNdjson();
        } else {
            for (int i = 0; i < 16; ++i) {
                out << "color" << i << "=" << pal.colors[i] << "\n";
            }
        }
        return 0;
    }

    if (cmd == "browser-policy") {
        std::string error;
        if (!matugen::runBrowserPolicyCommand({args.begin() + 1, args.end()}, &error)) {
            err << error << '\n';
            return 1;
        }
        return 0;
    }

    if (cmd == "matugen") {
        return runMatugenCli(sock, args, out, err);
    }

    if (cmd == "autostart") {
        return runAutostartCommand(args, out, err);
    }

    if (cmd == "doctor") {
        const bool jsonOut = std::find(args.begin(), args.end(), "--json") != args.end();
        return runDoctor(jsonOut, out);
    }

    if (cmd == "clipboard" || cmd == "cl") {
        return runClipboardCli(sock, args, out, err);
    }

    if (cmd == "randr") {
        std::string resp, e;
        const int rc = callSocket(sock, "wlroutput.getState", {}, resp, &e);
        if (rc != 0) {
            err << "dms-backend: " << e << "\n";
            return rc;
        }
        out << resp;
        return 0;
    }

    if (cmd == "dpms") {
        return wayland::runOutputPowerCommand(args, out, err);
    }

    if (cmd == "ipc") {
        std::error_code ec;
        const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
        const std::string exeDir = (!ec && selfExe.has_parent_path()) ? selfExe.parent_path().string() : ".";

        const char* envShellDir = std::getenv("DMS_SHELL_DIR");
        const std::string expectedShellDir =
            launcher::resolveShellDir(envShellDir != nullptr ? envShellDir : "", exeDir);

        const char* rt = std::getenv("XDG_RUNTIME_DIR");
        const std::string runtimeDir = (rt != nullptr && rt[0] != '\0') ? rt : "/tmp";
        const char* disp = std::getenv("WAYLAND_DISPLAY");
        const std::string callerDisplay = (disp != nullptr) ? disp : "";

        const char* qsCfgPath = std::getenv("QS_CONFIG_PATH");
        const char* qsCfgName = std::getenv("QS_CONFIG_NAME");
        const bool hasEnvConfig =
            (qsCfgPath != nullptr && qsCfgPath[0] != '\0') || (qsCfgName != nullptr && qsCfgName[0] != '\0');
        const std::optional<pid_t> uiPid = (!hasEnvConfig && !hasQuickshellTargetArg(args))
                                               ? discoverQuickshellUiPid(runtimeDir, callerDisplay, expectedShellDir)
                                               : std::nullopt;
        const std::vector<std::string> ipcArgs = buildQuickshellIpcArgs(args, uiPid, expectedShellDir);

        const char* envQs = std::getenv("DMS_QS_CHILD");
        const bool useUpstreamQs = (envQs != nullptr && std::string_view(envQs) == "1");
        const std::string qtBaseLib = launcher::findQtBaseLibrary(exeDir);
        const bool canUseSelfQs = !useUpstreamQs && !ec && !selfExe.empty() && fs::exists(qtBaseLib, ec);

        QString runnerExe;
        QStringList qArgs;
        if (canUseSelfQs) {
            runnerExe = QString::fromStdString(selfExe.string());
            qArgs << QStringLiteral("qs");
        } else {
            runnerExe = QStandardPaths::findExecutable(QStringLiteral("qs"));
            if (runnerExe.isEmpty()) {
                err << "dms: upstream 'qs' binary not found in PATH\n";
                return 1;
            }
        }
        for (const auto& a : ipcArgs) {
            qArgs << QString::fromStdString(a);
        }

        QProcess qs;
        qs.start(runnerExe, qArgs);
        if (!qs.waitForStarted(2000)) {
            err << "dms: failed to start " << runnerExe.toStdString() << " ipc: "
                << qs.errorString().toStdString() << "\n";
            return 1;
        }
        if (!qs.waitForFinished(5000)) {
            err << "dms: timed out waiting for ipc response\n";
            qs.kill();
            qs.waitForFinished(1000);
            return 1;
        }
        out << qs.readAllStandardOutput().toStdString();
        err << qs.readAllStandardError().toStdString();
        return (qs.exitStatus() == QProcess::NormalExit) ? qs.exitCode() : 1;
    }

    if (cmd == "kill") {
        std::error_code ec;
        const pid_t selfPid = ::getpid();
        int killed = 0;
        for (const auto& ent : fs::directory_iterator("/proc", ec)) {
            const std::string pidStr = ent.path().filename().string();
            if (pidStr.empty() || pidStr[0] < '1' || pidStr[0] > '9') {
                continue;
            }
            const pid_t pid = static_cast<pid_t>(std::atoi(pidStr.c_str()));
            if (pid == selfPid) {
                continue;
            }
            std::ifstream commIn(ent.path() / "comm");
            std::string comm;
            std::getline(commIn, comm);
            if (comm == "dms" || comm == "dms-backend") {
                if (::kill(pid, SIGTERM) == 0) {
                    ++killed;
                }
            }
        }
        out << "signaled " << killed << " dms process(es)\n";
        return 0;
    }

    if (cmd == "restart") {
        return QProcess::execute(QStringLiteral("systemctl"),
                                 {QStringLiteral("--user"), QStringLiteral("restart"), QStringLiteral("dms.service")});
    }

    if (cmd == "systemd") {
        const std::string sub = args.size() >= 2 ? args[1] : "status";
        if (sub == "enable") {
            return QProcess::execute(QStringLiteral("systemctl"),
                                     {QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("--now"), QStringLiteral("dms.service")});
        }
        if (sub == "disable") {
            return QProcess::execute(QStringLiteral("systemctl"),
                                     {QStringLiteral("--user"), QStringLiteral("disable"), QStringLiteral("--now"), QStringLiteral("dms.service")});
        }
        return QProcess::execute(QStringLiteral("systemctl"),
                                 {QStringLiteral("--user"), QStringLiteral("status"), QStringLiteral("--no-pager"), QStringLiteral("dms.service")});
    }

    if (cmd == "open") {
        if (args.size() < 2) {
            err << "Usage: dms open <path-or-url>\n";
            return 2;
        }
        return QProcess::startDetached(QStringLiteral("xdg-open"), {QString::fromStdString(args[1])}) ? 0 : 1;
    }

    if (cmd == "trash") {
        if (args.size() < 2) {
            err << "Usage: dms trash <path...>\n";
            return 2;
        }
        std::vector<std::string> targets(args.begin() + 1, args.end());
        files::FilesManager fm;
        std::string code, terr;
        if (!fm.trashPaths(targets, &code, &terr)) {
            err << terr << "\n";
            return 1;
        }
        return 0;
    }

    if (cmd == "plugins" || cmd == "themes") {
        plugins::RegistryManager reg;
        const std::string sub = args.size() >= 2 ? args[1] : "list";
        std::string perr;
        if (cmd == "plugins") {
            if (sub == "list-installed" || sub == "installed") {
                for (const auto& p : reg.listInstalledPlugins()) {
                    out << p.id << " (" << p.version << ")\n";
                }
                return 0;
            }
            if (sub == "browse" || sub == "list") {
                for (const auto& p : reg.listAvailablePlugins()) {
                    out << p.id << (p.installed ? " [installed]" : "") << " - " << p.name << "\n";
                }
                return 0;
            }
            if (sub == "install" && args.size() >= 3) {
                if (!reg.installPlugin(args[2], &perr)) { err << perr << "\n"; return 1; }
                return 0;
            }
            if (sub == "uninstall" && args.size() >= 3) {
                if (!reg.uninstallPlugin(args[2], &perr)) { err << perr << "\n"; return 1; }
                return 0;
            }
        } else {
            if (sub == "list-installed" || sub == "installed") {
                for (const auto& t : reg.listInstalledThemes()) {
                    out << t.id << " (" << t.version << ")\n";
                }
                return 0;
            }
            if (sub == "browse" || sub == "list") {
                for (const auto& t : reg.listAvailableThemes()) {
                    out << t.id << (t.installed ? " [installed]" : "") << " - " << t.name << "\n";
                }
                return 0;
            }
            if (sub == "install" && args.size() >= 3) {
                if (!reg.installTheme(args[2], &perr)) { err << perr << "\n"; return 1; }
                return 0;
            }
            if (sub == "uninstall" && args.size() >= 3) {
                if (!reg.uninstallTheme(args[2], &perr)) { err << perr << "\n"; return 1; }
                return 0;
            }
        }
        err << "Usage: dms " << cmd << " <list|list-installed|install <id>|uninstall <id>>\n";
        return 2;
    }

    if (cmd == "color") {
        std::string hex = "#7aa2f7";
        bool asJson = false;
        bool asRgb = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--json") asJson = true;
            else if (args[i] == "--rgb") asRgb = true;
            else if (args[i].starts_with('#') || args[i].size() == 6) hex = args[i];
        }
        double r = 0.0, g = 0.0, b = 0.0;
        if (!parseHexRgb(hex, r, g, b)) {
            if (QStandardPaths::findExecutable(QStringLiteral("hyprpicker")).isEmpty()) {
                err << "Provide hex color or install hyprpicker for screen pick\n";
                return 1;
            }
            return QProcess::execute(QStringLiteral("hyprpicker"), {QStringLiteral("-a")});
        }
        const int ri = static_cast<int>(std::llround(r * 255.0));
        const int gi = static_cast<int>(std::llround(g * 255.0));
        const int bi = static_cast<int>(std::llround(b * 255.0));
        if (asJson) {
            ipc::JsonMutDoc doc;
            yyjson_mut_val* root = doc.setRootObj();
            doc.addStr(root, "hex", hex.front() == '#' ? hex : ("#" + hex));
            doc.addStr(root, "rgb", std::to_string(ri) + " " + std::to_string(gi) + " " + std::to_string(bi));
            out << doc.toNdjson();
        } else if (asRgb) {
            out << ri << " " << gi << " " << bi << "\n";
        } else {
            out << (hex.front() == '#' ? hex : ("#" + hex)) << "\n";
        }
        return 0;
    }

    if (cmd == "screenshot") {
        return dms::screenshot::runScreenshotCommand(args, out, err);
    }

    if (cmd == "profile") {
        return runProfileCli(args, out, err);
    }

    if (cmd == "icon-theme" || cmd == "cursor-theme") {
        const bool isCursor = (cmd == "cursor-theme");
        const std::string sub = args.size() >= 2 ? args[1] : "";
        iconfolders::Options ifOpts;
        bool replace = false;
        std::vector<std::string> inUse;
        std::vector<std::string> pos;
        for (size_t i = 2; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (a == "--replace") {
                replace = true;
            } else if (a == "--state-dir" && i + 1 < args.size()) {
                ifOpts.stateDir = args[++i];
            } else if (a.rfind("--state-dir=", 0) == 0) {
                ifOpts.stateDir = a.substr(12);
            } else if (a == "--in-use" && i + 1 < args.size()) {
                inUse.push_back(args[++i]);
            } else if (a.rfind("--in-use=", 0) == 0) {
                inUse.push_back(a.substr(9));
            } else {
                pos.push_back(a);
            }
        }
        if (!isCursor && sub == "list") {
            out << iconfolders::serializeLibraryJson(
                       iconfolders::listThemes(ifOpts), iconfolders::listCursors(ifOpts))
                << "\n";
            return 0;
        }
        if (sub == "install" && pos.size() == 1) {
            std::vector<std::string> installed;
            iconfolders::LibraryError lerr;
            const bool ok = isCursor
                                ? iconfolders::installCursor(ifOpts, pos[0], replace, installed, lerr)
                                : iconfolders::installTheme(ifOpts, pos[0], replace, installed, lerr);
            out << (ok ? iconfolders::serializeThemesResultJson(installed)
                       : iconfolders::serializeLibraryErrorJson(lerr))
                << "\n";
            return ok ? 0 : 1;
        }
        if (sub == "remove" && pos.size() == 1) {
            iconfolders::LibraryError lerr;
            const bool ok = isCursor
                                ? iconfolders::removeCursor(ifOpts, pos[0], inUse, lerr)
                                : iconfolders::removeTheme(ifOpts, pos[0], inUse, lerr);
            out << (ok ? iconfolders::serializeThemesResultJson({pos[0]})
                       : iconfolders::serializeLibraryErrorJson(lerr))
                << "\n";
            return ok ? 0 : 1;
        }
        err << "Usage: dms " << cmd << " <" << (isCursor ? "install|remove" : "list|install|remove") << "> [flags]\n";
        return 2;
    }

    if (cmd == "niri-write-config") {
        if (args.size() != 2) {
            err << "Usage: dms niri-write-config <path>\n";
            return 2;
        }
        std::ostringstream ss;
        ss << std::cin.rdbuf();
        const std::string content = ss.str();

        std::error_code ec;
        fs::path target(args[1]);
        if (fs::is_symlink(target, ec)) {
            fs::path link = fs::read_symlink(target, ec);
            if (!ec) {
                target = link.is_absolute() ? link : (target.parent_path() / link);
            }
        }
        if (target.has_parent_path()) {
            fs::create_directories(target.parent_path(), ec);
            if (ec) {
                err << "mkdir " << target.parent_path().string() << ": " << ec.message() << "\n";
                return 1;
            }
        }

        const fs::path tmpPath =
            target.parent_path() / (target.filename().string() + "." + std::to_string(::getpid()) + ".tmp");
        {
            std::ofstream tmpOut(tmpPath, std::ios::binary | std::ios::trunc);
            if (!tmpOut.is_open()) {
                err << "failed to create temp file: " << tmpPath.string() << "\n";
                return 1;
            }
            tmpOut.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!tmpOut.good()) {
                fs::remove(tmpPath, ec);
                err << "failed to write temp file: " << tmpPath.string() << "\n";
                return 1;
            }
        }
        fs::permissions(tmpPath,
                        fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read |
                            fs::perms::others_read,
                        fs::perm_options::replace, ec);

        bool same = false;
        if (std::ifstream cur(target, std::ios::binary); cur.is_open()) {
            std::string existing((std::istreambuf_iterator<char>(cur)), std::istreambuf_iterator<char>());
            same = (existing == content);
        }
        if (!same) {
            QProcess niriProc;
            niriProc.start(QStringLiteral("niri"),
                           {QStringLiteral("validate"), QStringLiteral("-c"),
                            QString::fromStdString(tmpPath.string())});
            if (!niriProc.waitForFinished(10000) || niriProc.exitStatus() != QProcess::NormalExit ||
                niriProc.exitCode() != 0) {
                const QByteArray combined = niriProc.readAllStandardError() + niriProc.readAllStandardOutput();
                fs::remove(tmpPath, ec);
                err << "niri validate failed: " << combined.trimmed().toStdString() << "\n";
                return 1;
            }
        }

        fs::rename(tmpPath, target, ec);
        if (ec) {
            fs::remove(tmpPath, ec);
            err << "rename failed: " << ec.message() << "\n";
            return 1;
        }
        return 0;
    }

    if (cmd == "keybinds" || cmd == "cheatsheet" || cmd == "chsht") {
        const std::string sub = args.size() >= 2 ? args[1] : "list";
        if (sub == "list") {
            out << "niri\nhyprland\nmango\n";
            return 0;
        }
        if (sub == "show" && args.size() >= 3) {
            const char* cfg = std::getenv("XDG_CONFIG_HOME");
            const char* home = std::getenv("HOME");
            const fs::path base = (cfg && cfg[0]) ? fs::path(cfg) : (fs::path(home ? home : "/tmp") / ".config");
            const fs::path target = (args[2] == "niri")
                                        ? (base / "niri" / "config.kdl")
                                        : (args[2] == "hyprland" ? (base / "hypr" / "hyprland.conf")
                                                                 : (base / "mango" / "config.conf"));
            std::ifstream in(target);
            if (!in.is_open()) {
                err << "config not found: " << target.string() << "\n";
                return 1;
            }
            out << in.rdbuf();
            return 0;
        }
        err << "Usage: dms keybinds <list|show <niri|hyprland|mango>>\n";
        return 2;
    }

    if (cmd == "windowrules") {
        const std::string sub = args.size() >= 2 ? args[1] : "list";
        if (sub == "list") {
            const char* cfg = std::getenv("XDG_CONFIG_HOME");
            const char* home = std::getenv("HOME");
            const fs::path base = (cfg && cfg[0]) ? fs::path(cfg) : (fs::path(home ? home : "/tmp") / ".config");
            const std::string wm = args.size() >= 3 ? args[2] : "niri";
            const fs::path rulesFile = (wm == "niri")
                                           ? (base / "niri" / "dms" / "windowrules.kdl")
                                           : (base / "hypr" / "dms" / "windowrules.conf");
            ipc::JsonMutDoc doc;
            yyjson_mut_val* root = doc.setRootObj();
            doc.addStr(root, "compositor", wm);
            doc.addStr(root, "path", rulesFile.string());
            std::error_code ec;
            doc.addBool(root, "exists", fs::exists(rulesFile, ec));
            out << doc.toNdjson();
            return 0;
        }
        err << "Usage: dms windowrules list [niri|hyprland|mango]\n";
        return 2;
    }

    if (cmd == "greeter") {
        const QString gBin = QStandardPaths::findExecutable(QStringLiteral("dms-greeter"));
        if (gBin.isEmpty()) {
            err << "'dms greeter' moved to standalone package 'dux-greeter'\n";
            return 1;
        }
        QStringList gArgs;
        for (size_t i = 1; i < args.size(); ++i) gArgs << QString::fromStdString(args[i]);
        return QProcess::execute(gBin, gArgs);
    }

    if (cmd == "update" || cmd == "system") {
        const bool doRefresh = (args.size() >= 2 && (args[1] == "check" || args[1] == "update"));
        std::string resp, e;
        const int rc = callSocket(sock, doRefresh ? "sysupdate.refresh" : "sysupdate.getState", "{}", resp, &e);
        if (rc != 0) {
            err << "dms: " << e << "\n";
            return rc;
        }
        out << resp;
        return 0;
    }

    if (cmd == "backup") {
        const auto cfgHome = qEnvironmentVariable("XDG_CONFIG_HOME", QDir::home().filePath(".config"));
        const auto source = QDir(cfgHome).filePath("dms");
        const auto explicitPath = args.size() >= 3 ? QString::fromStdString(args[2]) : QString{};
        const QDir directory(explicitPath.isEmpty() ? QDir::tempPath() : QFileInfo(explicitPath).absolutePath());
        QTemporaryFile archive(directory.filePath("dms-backup-XXXXXX.tar.gz"));
        if (!archive.open()) {
            err << "backup failed: " << archive.errorString().toStdString() << '\n';
            return 1;
        }
        archive.close();
        QProcess tar;
        tar.start("tar", {"-czf", archive.fileName(), "-C", source, "."});
        if (!tar.waitForFinished(10000) || tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0) {
            err << "backup failed: " << tar.readAllStandardError().toStdString() << '\n';
            return 1;
        }
        if (explicitPath.isEmpty()) {
            archive.setAutoRemove(false);
            out << archive.fileName().toStdString() << '\n';
            return 0;
        }
        std::error_code renameError;
        fs::rename(archive.fileName().toStdString(), explicitPath.toStdString(), renameError);
        if (renameError) {
            err << "backup failed: " << renameError.message() << '\n';
            return 1;
        }
        out << explicitPath.toStdString() << '\n';
        return 0;
    }

    err << "Unknown command: " << cmd << "\n";
    return 2;
}

}  // namespace dms::cli
