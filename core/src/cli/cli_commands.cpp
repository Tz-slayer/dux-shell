#include "cli/cli_commands.hpp"

#include "brightness/sysfs_backend.hpp"
#include "files/files_manager.hpp"
#include "ipc/json_codec.hpp"
#include "launcher/qtbase_runner.hpp"
#include "plugins/registry_manager.hpp"
#include "wlroutput/wlroutput_manager.hpp"

#include <QDBusInterface>
#include <QDBusMessage>
#include <QEventLoop>
#include <QLocalSocket>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QtGlobal>

#include <qrencode.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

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
    std::string* errOut) {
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

    timeout.start(5000);
    sock.connectToServer(QString::fromStdString(sockPath));
    loop.exec();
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

int runNotifyCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    std::string appName = "dms";
    std::string icon;
    int timeoutMs = -1;
    std::vector<std::string> pos;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        if ((a == "-a" || a == "--app-name") && i + 1 < args.size()) {
            appName = args[++i];
        } else if ((a == "-i" || a == "--icon") && i + 1 < args.size()) {
            icon = args[++i];
        } else if ((a == "-t" || a == "--expire-time") && i + 1 < args.size()) {
            timeoutMs = std::atoi(args[++i].c_str());
        } else {
            pos.push_back(a);
        }
    }
    if (pos.empty()) {
        err << "Usage: dms-backend notify [-a app] [-i icon] [-t ms] <summary> [body]\n";
        return 2;
    }
    const std::string summary = pos[0];
    const std::string body = pos.size() > 1 ? pos[1] : "";

    QDBusInterface iface(
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"));
    const QDBusMessage reply = iface.call(
        QStringLiteral("Notify"),
        QString::fromStdString(appName),
        static_cast<uint>(0),
        QString::fromStdString(icon),
        QString::fromStdString(summary),
        QString::fromStdString(body),
        QStringList{},
        QVariantMap{},
        timeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        err << reply.errorMessage().toStdString() << "\n";
        return 1;
    }
    if (!reply.arguments().isEmpty()) {
        out << reply.arguments().first().toUInt() << "\n";
    }
    return 0;
}

}  // namespace

std::string discoverSocketPath(const std::string& explicitSocket) {
    if (!explicitSocket.empty()) {
        return explicitSocket;
    }
    if (const char* envSock = std::getenv("DMS_SOCKET"); envSock != nullptr && envSock[0] != '\0') {
        return envSock;
    }
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    const fs::path rtDir = (rt != nullptr && rt[0] != '\0') ? fs::path(rt) : fs::path("/tmp");
    std::error_code ec;
    if (fs::exists(rtDir, ec)) {
        for (const auto& ent : fs::directory_iterator(rtDir, ec)) {
            const std::string fn = ent.path().filename().string();
            if (fn.starts_with("dms-") && fn.ends_with(".sock") && isLiveSocket(ent.path().string())) {
                return ent.path().string();
            }
        }
    }
    return (rtDir / ("dms-cpp-" + std::to_string(::getpid()) + ".sock")).string();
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

int runDoctor(bool jsonOutput, std::ostream& out) {
    const bool hasWayland = std::getenv("WAYLAND_DISPLAY") != nullptr && std::getenv("WAYLAND_DISPLAY")[0] != '\0';
    const bool hasDbus = std::getenv("DBUS_SESSION_BUS_ADDRESS") != nullptr;
    const bool hasQs = !QStandardPaths::findExecutable(QStringLiteral("qs")).isEmpty();
    const bool hasQtBase = !launcher::findQtBaseLibrary({}).empty();
    const std::string sock = discoverSocketPath();
    const bool sockAlive = isLiveSocket(sock);

    if (jsonOutput) {
        ipc::JsonMutDoc doc;
        yyjson_mut_val* root = doc.setRootObj();
        doc.addStr(root, "qtVersion", qVersion());
        doc.addBool(root, "wayland", hasWayland);
        doc.addBool(root, "dbusSession", hasDbus);
        doc.addBool(root, "quickshellInPath", hasQs);
        doc.addBool(root, "libduxQtBase", hasQtBase);
        doc.addBool(root, "daemonConnected", sockAlive);
        doc.addStr(root, "socketPath", sock);
        out << doc.toNdjson();
    } else {
        out << "DMS C++20 Doctor\n"
            << "  Qt6 Runtime:      " << qVersion() << "\n"
            << "  WAYLAND_DISPLAY:  " << (hasWayland ? "ok" : "unset") << "\n"
            << "  DBUS Session:     " << (hasDbus ? "ok" : "unset") << "\n"
            << "  Quickshell (qs):  " << (hasQs ? "found" : "missing") << "\n"
            << "  libdux-qt-base:   " << (hasQtBase ? "found" : "missing") << "\n"
            << "  DMS Socket:       " << (sockAlive ? sock : "offline") << "\n";
    }
    return 0;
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
                   "  local cmds=\"serve run version ping call brightness clipboard notify qr dank16 randr dpms doctor ipc backup kill restart open trash plugins themes color screenshot keybinds windowrules systemd greeter update completion\"\n"
                   "  COMPREPLY=($(compgen -W \"$cmds\" -- \"${COMP_WORDS[1]}\"))\n"
                   "}\ncomplete -F _dms_complete dms\n";
            return 0;
        }
        if (shell == "zsh") {
            out << "#compdef dms\n_dms() {\n"
                   "  local -a cmds=(serve run version ping call brightness clipboard notify qr dank16 randr dpms doctor ipc backup kill restart open trash plugins themes color screenshot keybinds windowrules systemd greeter update completion)\n"
                   "  _describe 'command' cmds\n"
                   "}\n_dms \"$@\"\n";
            return 0;
        }
        if (shell == "fish") {
            out << "complete -c dms -f -a 'serve run version ping call brightness clipboard notify qr dank16 randr dpms doctor ipc backup kill restart open trash plugins themes color screenshot keybinds windowrules systemd greeter update completion'\n";
            return 0;
        }
        err << "Unsupported shell: " << shell << "\n";
        return 2;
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
        return runNotifyCli(args, out, err);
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

    if (cmd == "doctor") {
        const bool jsonOut = std::find(args.begin(), args.end(), "--json") != args.end();
        return runDoctor(jsonOut, out);
    }

    if (cmd == "clipboard" || cmd == "cl") {
        const std::string sub = args.size() >= 2 ? args[1] : "list";
        std::string method = "clipboard.getHistory";
        std::string params;
        if (sub == "clear") {
            method = "clipboard.clearHistory";
        } else if (sub == "copy" && args.size() >= 3) {
            QProcess wlCopy;
            wlCopy.start(QStringLiteral("wl-copy"), {QString::fromStdString(args[2])});
            if (!wlCopy.waitForFinished(3000) || wlCopy.exitCode() != 0) {
                err << "wl-copy failed\n";
                return 1;
            }
            return 0;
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
        const std::string sub = args.size() >= 2 ? args[1] : "list";
        if (sub == "list") {
            std::string resp, e;
            const int rc = callSocket(sock, "wlroutput.getState", {}, resp, &e);
            if (rc != 0) {
                err << "dms-backend: " << e << "\n";
                return rc;
            }
            out << resp;
            return 0;
        }
        if ((sub == "on" || sub == "off") && args.size() >= 3) {
            const bool enabled = (sub == "on");
            std::string resp, e;
            const std::string params = std::string(R"({"output":")") + args[2] + R"(","enabled":)" +
                                       (enabled ? "true" : "false") + "}";
            const int rc = callSocket(sock, "wlroutput.apply", params, resp, &e);
            if (rc != 0) {
                err << "dms-backend: " << e << "\n";
                return rc;
            }
            out << resp;
            return 0;
        }
        err << "Usage: dms-backend dpms <list|on <output>|off <output>>\n";
        return 2;
    }

    if (cmd == "ipc") {
        QProcess qs;
        QStringList qArgs;
        qArgs << QStringLiteral("ipc");
        for (size_t i = 1; i < args.size(); ++i) {
            qArgs << QString::fromStdString(args[i]);
        }
        qs.start(QStringLiteral("qs"), qArgs);
        qs.waitForFinished(5000);
        out << qs.readAllStandardOutput().toStdString();
        err << qs.readAllStandardError().toStdString();
        return qs.exitCode();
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
        const std::string mode = args.size() >= 2 ? args[1] : "full";
        if (!QStandardPaths::findExecutable(QStringLiteral("niri")).isEmpty() && mode == "full") {
            return QProcess::execute(QStringLiteral("niri"), {QStringLiteral("msg"), QStringLiteral("action"), QStringLiteral("screenshot-screen")});
        }
        if (!QStandardPaths::findExecutable(QStringLiteral("grim")).isEmpty()) {
            const std::string outPath = "/tmp/dms-screenshot.png";
            const int rc = QProcess::execute(QStringLiteral("grim"), {QString::fromStdString(outPath)});
            if (rc == 0) out << outPath << "\n";
            return rc;
        }
        err << "No supported screenshot tool found (grim / niri)\n";
        return 1;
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
        const char* cfg = std::getenv("XDG_CONFIG_HOME");
        const char* home = std::getenv("HOME");
        const std::string cfgDir = (cfg && cfg[0]) ? std::string(cfg) + "/dms"
                                                  : (std::string(home ? home : "/tmp") + "/.config/dms");
        const std::string dest = args.size() >= 3 ? args[2] : "/tmp/dms-backup.tar.gz";
        QProcess tar;
        tar.start(QStringLiteral("tar"),
                  {QStringLiteral("-czf"), QString::fromStdString(dest),
                   QStringLiteral("-C"), QString::fromStdString(cfgDir), QStringLiteral(".")});
        if (!tar.waitForFinished(10000) || tar.exitCode() != 0) {
            err << "backup failed: " << tar.readAllStandardError().toStdString() << "\n";
            return 1;
        }
        out << dest << "\n";
        return 0;
    }

    err << "Unknown command: " << cmd << "\n";
    return 2;
}

}  // namespace dms::cli
