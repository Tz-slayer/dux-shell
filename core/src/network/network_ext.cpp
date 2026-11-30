#include "network/network_ext.hpp"

#include "network/network_manager.hpp"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#include <QProcess>
#include <QStandardPaths>
#include <QXmlStreamReader>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace dms::network {

namespace {

constexpr const char* kNmService = "org.freedesktop.NetworkManager";
constexpr const char* kNmPath = "/org/freedesktop/NetworkManager";
constexpr const char* kNmIface = "org.freedesktop.NetworkManager";

bool runCmd(const QString& program, const QStringList& args, const QByteArray& stdinData,
            std::string& stdoutOut, std::string& errOut, int timeoutMs = 15000) {
    if (QStandardPaths::findExecutable(program).isEmpty()) {
        errOut = program.toStdString() + " not found";
        return false;
    }
    QProcess proc;
    proc.start(program, args);
    if (!proc.waitForStarted(2000)) {
        errOut = "failed to start " + program.toStdString();
        return false;
    }
    if (!stdinData.isEmpty()) {
        proc.write(stdinData);
    }
    proc.closeWriteChannel();
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        errOut = program.toStdString() + " timed out";
        return false;
    }
    stdoutOut = proc.readAllStandardOutput().toStdString();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        errOut = proc.readAllStandardError().trimmed().toStdString();
        if (errOut.empty()) errOut = stdoutOut;
        if (errOut.empty()) errOut = program.toStdString() + " failed";
        return false;
    }
    return true;
}

const char* connectivityName(uint32_t v) {
    switch (v) {
        case 1: return "none";
        case 2: return "portal";
        case 3: return "limited";
        case 4: return "full";
        default: return "unknown";
    }
}

std::vector<std::string> splitNmcliTerse(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size() && (line[i + 1] == ':' || line[i + 1] == '\\')) {
            cur.push_back(line[++i]);
        } else if (line[i] == ':') {
            out.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(line[i]);
        }
    }
    out.push_back(std::move(cur));
    return out;
}

std::string findHotspotConnectionId() {
    std::string out, err;
    if (!runCmd(QStringLiteral("nmcli"),
                {QStringLiteral("-t"), QStringLiteral("-f"), QStringLiteral("NAME,UUID,TYPE"),
                 QStringLiteral("connection"), QStringLiteral("show")},
                {}, out, err)) {
        return {};
    }
    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        auto cols = splitNmcliTerse(line);
        if (cols.size() >= 3 && (cols[0] == "DMS-Hotspot" || cols[0] == "Hotspot" || cols[0] == "dms-hotspot")) {
            return cols[1];
        }
    }
    return {};
}

std::map<std::string, std::string> parseNmcliKeyValues(const std::string& out) {
    std::map<std::string, std::string> kv;
    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        const size_t pos = line.find(':');
        if (pos == std::string::npos) continue;
        std::string k = line.substr(0, pos);
        std::string v = line.substr(pos + 1);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
        kv[std::move(k)] = std::move(v);
    }
    return kv;
}

void respondKvObj(ipc::ConnWriter& conn, const ipc::RequestId& id,
                  const std::map<std::string, std::string>& kv) {
    conn.respondWith(id, [&kv](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        for (const auto& [k, v] : kv) {
            yyjson_mut_obj_add(obj,
                               yyjson_mut_strcpy(doc.raw(), k.c_str()),
                               yyjson_mut_strncpy(doc.raw(), v.data(), v.size()));
        }
        return obj;
    });
}

}  // namespace

bool handleExtendedNetworkRequest(ipc::ConnWriter& conn, const ipc::Request& req, NetworkManager& manager) {
    if (req.method == "network.connectivity.check") {
        QDBusInterface nm(QString::fromLatin1(kNmService), QString::fromLatin1(kNmPath),
                          QString::fromLatin1(kNmIface), QDBusConnection::systemBus());
        if (!nm.isValid()) {
            conn.respondError(req.id, "NetworkManager D-Bus unavailable");
            return true;
        }
        QDBusReply<uint32_t> reply = nm.call(QStringLiteral("CheckConnectivity"));
        if (!reply.isValid()) {
            conn.respondError(req.id, reply.error().message().toStdString());
            return true;
        }
        const std::string cstr = connectivityName(reply.value());
        conn.respondWith(req.id, [&cstr](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addStr(obj, "connectivity", cstr);
            return obj;
        });
        return true;
    }

    if (req.method == "network.connectivity.setCheckEnabled") {
        const auto en = ipc::json::getBool(req.params, "enabled");
        if (!en.has_value()) {
            conn.respondError(req.id, "missing or invalid 'enabled' parameter");
            return true;
        }
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QString::fromLatin1(kNmService), QString::fromLatin1(kNmPath),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Set"));
        msg << QString::fromLatin1(kNmIface) << QStringLiteral("ConnectivityCheckEnabled")
            << QVariant::fromValue(QDBusVariant(*en));
        QDBusMessage reply = QDBusConnection::systemBus().call(msg);
        if (reply.type() == QDBusMessage::ErrorMessage) {
            conn.respondError(req.id, reply.errorMessage().toStdString());
            return true;
        }
        conn.respondSuccess(req.id, "connectivity checking updated");
        return true;
    }

    if (req.method == "network.wireguard.keys") {
        std::string priv(ipc::json::getStr(req.params, "privateKey").value_or(""));
        std::string pub, err;
        if (priv.empty()) {
            if (!runCmd(QStringLiteral("wg"), {QStringLiteral("genkey")}, {}, priv, err)) {
                conn.respondError(req.id, err);
                return true;
            }
            while (!priv.empty() && (priv.back() == '\n' || priv.back() == '\r')) priv.pop_back();
        }
        if (!runCmd(QStringLiteral("wg"), {QStringLiteral("pubkey")}, QByteArray::fromStdString(priv + "\n"), pub, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        while (!pub.empty() && (pub.back() == '\n' || pub.back() == '\r')) pub.pop_back();
        conn.respondWith(req.id, [&priv, &pub](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addStr(obj, "privateKey", priv);
            doc.addStr(obj, "publicKey", pub);
            return obj;
        });
        return true;
    }

    if (req.method == "network.hotspot.configure") {
        const auto ssid = ipc::json::getStr(req.params, "ssid");
        if (!ssid.has_value() || ssid->empty()) {
            conn.respondError(req.id, "ssid is required");
            return true;
        }
        const std::string pw(ipc::json::getStr(req.params, "password").value_or(""));
        const std::string dev(ipc::json::getStr(req.params, "device").value_or(""));
        const std::string band(ipc::json::getStr(req.params, "band").value_or(""));
        const int64_t channel = ipc::json::getInt(req.params, "channel").value_or(0);
        const std::string address(ipc::json::getStr(req.params, "address").value_or(""));
        const std::string sec(ipc::json::getStr(req.params, "security").value_or(""));
        const bool hidden = ipc::json::getBool(req.params, "hidden").value_or(false);
        const bool autoconnect = ipc::json::getBool(req.params, "autoconnect").value_or(false);

        if (channel != 0 && band.empty()) {
            conn.respondError(req.id, "channel requires band");
            return true;
        }

        std::string existingUuid = findHotspotConnectionId();
        QStringList args;
        if (existingUuid.empty()) {
            args << QStringLiteral("connection") << QStringLiteral("add")
                 << QStringLiteral("type") << QStringLiteral("wifi")
                 << QStringLiteral("con-name") << QStringLiteral("DMS-Hotspot");
            if (!dev.empty()) args << QStringLiteral("ifname") << QString::fromStdString(dev);
            args << QStringLiteral("ssid") << QString::fromStdString(std::string(*ssid));
        } else {
            args << QStringLiteral("connection") << QStringLiteral("modify")
                 << QString::fromStdString(existingUuid)
                 << QStringLiteral("802-11-wireless.ssid") << QString::fromStdString(std::string(*ssid));
            if (!dev.empty()) args << QStringLiteral("connection.interface-name") << QString::fromStdString(dev);
        }
        args << QStringLiteral("802-11-wireless.mode") << QStringLiteral("ap")
             << QStringLiteral("802-11-wireless.hidden") << (hidden ? QStringLiteral("yes") : QStringLiteral("no"))
             << QStringLiteral("connection.autoconnect") << (autoconnect ? QStringLiteral("yes") : QStringLiteral("no"))
             << QStringLiteral("ipv4.method") << QStringLiteral("shared")
             << QStringLiteral("ipv6.method") << QStringLiteral("ignore");
        if (!band.empty()) args << QStringLiteral("802-11-wireless.band") << QString::fromStdString(band);
        if (channel > 0) args << QStringLiteral("802-11-wireless.channel") << QString::number(channel);
        if (!address.empty()) args << QStringLiteral("ipv4.addresses") << QString::fromStdString(address);
        if (!pw.empty() || sec == "wpa-psk" || sec == "sae") {
            args << QStringLiteral("802-11-wireless-security.key-mgmt")
                 << (sec == "sae" ? QStringLiteral("sae") : QStringLiteral("wpa-psk"))
                 << QStringLiteral("802-11-wireless-security.psk") << QString::fromStdString(pw);
        } else {
            args << QStringLiteral("802-11-wireless-security.key-mgmt") << QStringLiteral("none");
        }
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"), args, {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id, "hotspot configured");
        return true;
    }

    if (req.method == "network.hotspot.getSecrets") {
        const std::string uuid = findHotspotConnectionId();
        if (uuid.empty()) {
            conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "password", "");
                return obj;
            });
            return true;
        }
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("-s"), QStringLiteral("-g"), QStringLiteral("802-11-wireless-security.psk"),
                     QStringLiteral("connection"), QStringLiteral("show"), QString::fromStdString(uuid)},
                    {}, out, err)) {
            conn.respondError(req.id, "failed to get hotspot secrets: " + err);
            return true;
        }
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        conn.respondWith(req.id, [&out](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addStr(obj, "password", out);
            return obj;
        });
        return true;
    }

    if (req.method == "network.connection.firewallZones") {
        std::vector<std::string> zones;
        std::string out, err;
        if (runCmd(QStringLiteral("firewall-cmd"), {QStringLiteral("--get-zones")}, {}, out, err)) {
            std::istringstream iss(out);
            std::string z;
            while (iss >> z) zones.push_back(std::move(z));
        }
        conn.respondWith(req.id, [&zones](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            yyjson_mut_val* arr = doc.newArr();
            for (const auto& z : zones) doc.arrAddStr(arr, z);
            doc.addVal(obj, "zones", arr);
            return obj;
        });
        return true;
    }

    if (req.method == "network.connection.list") {
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("-t"), QStringLiteral("-f"),
                     QStringLiteral("NAME,UUID,TYPE,DEVICE,AUTOCONNECT,TIMESTAMP"),
                     QStringLiteral("connection"), QStringLiteral("show")},
                    {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        struct Entry {
            std::string id;
            std::string uuid;
            std::string type;
            std::string device;
            bool autoconnect = false;
            int64_t timestamp = 0;
        };
        std::vector<Entry> list;
        std::istringstream iss(out);
        std::string line;
        while (std::getline(iss, line)) {
            auto cols = splitNmcliTerse(line);
            if (cols.size() < 6) continue;
            Entry e;
            e.id = cols[0];
            e.uuid = cols[1];
            e.type = cols[2];
            e.device = (cols[3] == "--") ? std::string{} : cols[3];
            e.autoconnect = (cols[4] == "yes" || cols[4] == "true");
            e.timestamp = std::atoll(cols[5].c_str());
            list.push_back(std::move(e));
        }
        conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            yyjson_mut_val* arr = doc.newArr();
            for (const auto& e : list) {
                yyjson_mut_val* item = doc.newObj();
                doc.addStr(item, "id", e.id);
                doc.addStr(item, "uuid", e.uuid);
                doc.addStr(item, "type", e.type);
                doc.addStr(item, "device", e.device);
                doc.addBool(item, "autoconnect", e.autoconnect);
                doc.addInt(item, "timestamp", e.timestamp);
                doc.arrAddVal(arr, item);
            }
            doc.addVal(obj, "connections", arr);
            return obj;
        });
        return true;
    }

    if (req.method == "network.connection.get" || req.method == "network.connection.getEnterprise" ||
        req.method == "network.vpn.getConfig") {
        const std::string uuid(ipc::json::getStr(req.params, "uuid")
                                   .value_or(ipc::json::getStr(req.params, "ssid").value_or("")));
        if (uuid.empty()) {
            conn.respondError(req.id, "uuid is required");
            return true;
        }
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("-s"), QStringLiteral("connection"), QStringLiteral("show"),
                     QString::fromStdString(uuid)},
                    {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        respondKvObj(conn, req.id, parseNmcliKeyValues(out));
        return true;
    }

    if (req.method == "network.connection.activate") {
        const std::string uuid(ipc::json::getStr(req.params, "uuid").value_or(""));
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("connection"), QStringLiteral("up"), QStringLiteral("uuid"),
                     QString::fromStdString(uuid)},
                    {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.connection.deactivate") {
        const std::string uuid(ipc::json::getStr(req.params, "uuid").value_or(""));
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("connection"), QStringLiteral("down"), QStringLiteral("uuid"),
                     QString::fromStdString(uuid)},
                    {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.connection.delete") {
        const std::string uuid(ipc::json::getStr(req.params, "uuid").value_or(""));
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("connection"), QStringLiteral("delete"), QStringLiteral("uuid"),
                     QString::fromStdString(uuid)},
                    {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.connection.duplicate") {
        const std::string uuid(ipc::json::getStr(req.params, "uuid").value_or(""));
        const std::string name(ipc::json::getStr(req.params, "name").value_or(""));
        QStringList args{QStringLiteral("connection"), QStringLiteral("clone"), QString::fromStdString(uuid)};
        if (!name.empty()) args << QString::fromStdString(name);
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"), args, {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.connection.export") {
        const std::string uuid(ipc::json::getStr(req.params, "uuid").value_or(""));
        const std::string path(ipc::json::getStr(req.params, "file").value_or(
            ipc::json::getStr(req.params, "path").value_or("")));
        if (uuid.empty() || path.empty()) {
            conn.respondError(req.id, "uuid and file are required");
            return true;
        }
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("connection"), QStringLiteral("export"),
                     QString::fromStdString(uuid), QString::fromStdString(path)},
                    {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.connection.add" || req.method == "network.connection.update" ||
        req.method == "network.vpn.updateConfig" || req.method == "network.vpn.setCredentials") {
        const bool isAdd = (req.method == "network.connection.add");
        const std::string uuid(ipc::json::getStr(req.params, "uuid").value_or(""));
        const std::string type(ipc::json::getStr(req.params, "type").value_or("802-3-ethernet"));
        const std::string name(ipc::json::getStr(req.params, "id").value_or(
            ipc::json::getStr(req.params, "name").value_or("")));
        QStringList args{QStringLiteral("connection"), isAdd ? QStringLiteral("add") : QStringLiteral("modify")};
        if (isAdd) {
            args << QStringLiteral("type") << QString::fromStdString(type);
            if (!name.empty()) args << QStringLiteral("con-name") << QString::fromStdString(name);
        } else {
            if (uuid.empty()) {
                conn.respondError(req.id, "uuid is required");
                return true;
            }
            args << QString::fromStdString(uuid);
        }
        if (yyjson_val* settings = yyjson_obj_get(req.params, "settings"); settings && yyjson_is_obj(settings)) {
            yyjson_obj_iter sit = yyjson_obj_iter_with(settings);
            yyjson_val* sk = nullptr;
            while ((sk = yyjson_obj_iter_next(&sit)) != nullptr) {
                const std::string sec(yyjson_get_str(sk), yyjson_get_len(sk));
                yyjson_val* sv = yyjson_obj_iter_get_val(sk);
                if (!yyjson_is_obj(sv)) continue;
                yyjson_obj_iter kit = yyjson_obj_iter_with(sv);
                yyjson_val* kk = nullptr;
                while ((kk = yyjson_obj_iter_next(&kit)) != nullptr) {
                    const std::string k(yyjson_get_str(kk), yyjson_get_len(kk));
                    yyjson_val* kv = yyjson_obj_iter_get_val(kk);
                    if (yyjson_is_str(kv)) {
                        args << QString::fromStdString(sec + "." + k)
                             << QString::fromUtf8(yyjson_get_str(kv), static_cast<qsizetype>(yyjson_get_len(kv)));
                    } else if (yyjson_is_bool(kv)) {
                        args << QString::fromStdString(sec + "." + k)
                             << (yyjson_get_bool(kv) ? QStringLiteral("yes") : QStringLiteral("no"));
                    } else if (yyjson_is_int(kv)) {
                        args << QString::fromStdString(sec + "." + k)
                             << QString::number(yyjson_get_sint(kv));
                    }
                }
            }
        }
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"), args, {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.vpn.import") {
        const std::string file(ipc::json::getStr(req.params, "file").value_or(""));
        std::string type(ipc::json::getStr(req.params, "type").value_or(""));
        if (file.empty()) {
            conn.respondError(req.id, "file is required");
            return true;
        }
        if (type.empty()) {
            const std::string ext = fs::path(file).extension().string();
            type = (ext == ".conf") ? "wireguard" : "openvpn";
        }
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"),
                    {QStringLiteral("connection"), QStringLiteral("import"),
                     QStringLiteral("type"), QString::fromStdString(type),
                     QStringLiteral("file"), QString::fromStdString(file)},
                    {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.vpn.clearCredentials") {
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.ethernet.info" || req.method == "network.info") {
        const std::string dev(ipc::json::getStr(req.params, "device")
                                  .value_or(manager.getState().ethernetDevice));
        QStringList args{QStringLiteral("-t"), QStringLiteral("device"), QStringLiteral("show")};
        if (!dev.empty()) args << QString::fromStdString(dev);
        std::string out, err;
        if (!runCmd(QStringLiteral("nmcli"), args, {}, out, err)) {
            conn.respondError(req.id, err);
            return true;
        }
        respondKvObj(conn, req.id, parseNmcliKeyValues(out));
        return true;
    }

    if (req.method == "network.ethernet.connect.config") {
        const std::string dev(ipc::json::getStr(req.params, "device").value_or(""));
        std::string err;
        if (!manager.getState().ethernetDevice.empty() || !dev.empty()) {
            std::string out;
            if (!runCmd(QStringLiteral("nmcli"),
                        {QStringLiteral("device"), QStringLiteral("connect"),
                         QString::fromStdString(dev.empty() ? manager.getState().ethernetDevice : dev)},
                        {}, out, err)) {
                conn.respondError(req.id, err);
                return true;
            }
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.cellular.connect" || req.method == "network.cellular.connect.config" ||
        req.method == "network.cellular.disconnect" || req.method == "network.cellular.toggle" ||
        req.method == "network.cellular.enable" || req.method == "network.cellular.disable") {
        std::string out, err;
        bool ok = false;
        if (req.method == "network.cellular.enable") {
            ok = runCmd(QStringLiteral("nmcli"), {QStringLiteral("radio"), QStringLiteral("wwan"), QStringLiteral("on")}, {}, out, err);
        } else if (req.method == "network.cellular.disable") {
            ok = runCmd(QStringLiteral("nmcli"), {QStringLiteral("radio"), QStringLiteral("wwan"), QStringLiteral("off")}, {}, out, err);
        } else {
            const std::string dev(ipc::json::getStr(req.params, "device").value_or(""));
            const char* action = (req.method == "network.cellular.disconnect") ? "disconnect" : "connect";
            QStringList args{QStringLiteral("device"), QString::fromLatin1(action)};
            if (!dev.empty()) args << QString::fromStdString(dev);
            ok = runCmd(QStringLiteral("nmcli"), args, {}, out, err);
        }
        if (!ok) {
            conn.respondError(req.id, err);
            return true;
        }
        conn.respondSuccess(req.id);
        return true;
    }

    if (req.method == "network.eapconfig.parse") {
        const std::string file(ipc::json::getStr(req.params, "file").value_or(""));
        std::ifstream in(file);
        if (!in.is_open()) {
            conn.respondError(req.id, "failed to open EAP config file");
            return true;
        }
        std::string xmlData((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        QXmlStreamReader xml(QByteArray::fromStdString(xmlData));
        std::map<std::string, std::string> parsed;
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement()) {
                const QString name = xml.name().toString();
                if (name == QLatin1String("SSID") || name == QLatin1String("EAPType") ||
                    name == QLatin1String("InnerAuthenticationMethod") ||
                    name == QLatin1String("ServerID") || name == QLatin1String("CA") ||
                    name == QLatin1String("ClientSideCredential") ||
                    name == QLatin1String("OuterIdentity") || name == QLatin1String("UserName")) {
                    parsed[name.toStdString()] = xml.readElementText().trimmed().toStdString();
                }
            }
        }
        respondKvObj(conn, req.id, parsed);
        return true;
    }

    return false;
}

}  // namespace dms::network
