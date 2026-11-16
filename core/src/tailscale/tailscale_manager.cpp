#include "tailscale/tailscale_manager.hpp"

#include <QLocalSocket>

#include <algorithm>
#include <filesystem>
#include <mutex>

namespace fs = std::filesystem;

namespace dms::tailscale {

namespace {

Peer parsePeerObj(yyjson_val* obj) {
    Peer p;
    if (obj == nullptr || !yyjson_is_obj(obj)) {
        return p;
    }
    if (auto v = ipc::json::getStr(obj, "ID")) {
        p.id.assign(*v);
    }
    if (auto v = ipc::json::getStr(obj, "HostName")) {
        p.hostname.assign(*v);
    }
    if (auto v = ipc::json::getStr(obj, "DNSName")) {
        p.dnsName.assign(*v);
        while (!p.dnsName.empty() && p.dnsName.back() == '.') {
            p.dnsName.pop_back();
        }
    }
    if (auto v = ipc::json::getStr(obj, "OS")) {
        p.os.assign(*v);
    }
    p.online = ipc::json::getBool(obj, "Online").value_or(false);
    p.exitNode = ipc::json::getBool(obj, "ExitNode").value_or(false);
    p.exitNodeOption = ipc::json::getBool(obj, "ExitNodeOption").value_or(false);
    p.active = ipc::json::getBool(obj, "Active").value_or(false);
    p.rxBytes = ipc::json::getInt(obj, "RxBytes").value_or(0);
    p.txBytes = ipc::json::getInt(obj, "TxBytes").value_or(0);
    if (auto v = ipc::json::getStr(obj, "Relay")) {
        p.relay.assign(*v);
    }
    if (auto v = ipc::json::getStr(obj, "LastSeen")) {
        p.lastSeen.assign(*v);
    }
    if (yyjson_val* ips = yyjson_obj_get(obj, "TailscaleIPs"); ips != nullptr && yyjson_is_arr(ips)) {
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(ips, idx, max, item) {
            if (!yyjson_is_str(item)) {
                continue;
            }
            const std::string_view ip(yyjson_get_str(item), yyjson_get_len(item));
            if (ip.find(':') == std::string_view::npos && p.tailscaleIp.empty()) {
                p.tailscaleIp.assign(ip);
            } else if (ip.find(':') != std::string_view::npos && p.tailscaleIpv6.empty()) {
                p.tailscaleIpv6.assign(ip);
            }
        }
    }
    if (yyjson_val* tags = yyjson_obj_get(obj, "Tags"); tags != nullptr && yyjson_is_arr(tags)) {
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(tags, idx, max, item) {
            if (yyjson_is_str(item)) {
                p.tags.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
            }
        }
    }
    return p;
}

void serializePeer(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Peer& p) {
    doc.addStr(obj, "id", p.id);
    doc.addStr(obj, "hostname", p.hostname);
    doc.addStr(obj, "dnsName", p.dnsName);
    doc.addStr(obj, "tailscaleIp", p.tailscaleIp);
    if (!p.tailscaleIpv6.empty()) {
        doc.addStr(obj, "tailscaleIpv6", p.tailscaleIpv6);
    }
    doc.addStr(obj, "os", p.os);
    doc.addBool(obj, "online", p.online);
    if (!p.lastSeen.empty()) {
        doc.addStr(obj, "lastSeen", p.lastSeen);
    }
    doc.addBool(obj, "exitNode", p.exitNode);
    doc.addBool(obj, "exitNodeOption", p.exitNodeOption);
    if (!p.tags.empty()) {
        yyjson_mut_val* tags = doc.newArr();
        for (const auto& t : p.tags) {
            doc.arrAddStr(tags, t);
        }
        doc.addVal(obj, "tags", tags);
    }
    doc.addStr(obj, "owner", p.owner);
    if (!p.relay.empty()) {
        doc.addStr(obj, "relay", p.relay);
    }
    doc.addBool(obj, "active", p.active);
    doc.addInt(obj, "rxBytes", p.rxBytes);
    doc.addInt(obj, "txBytes", p.txBytes);
}

}  // namespace

UnixHttpTailscaleClient::UnixHttpTailscaleClient(std::string socketPath)
    : socketPath_(std::move(socketPath)) {}

bool UnixHttpTailscaleClient::isAvailable() const {
    std::error_code ec;
    return fs::exists(socketPath_, ec);
}

bool UnixHttpTailscaleClient::requestHttp(
    const char* method,
    const char* path,
    const std::string& body,
    std::string& bodyOut,
    std::string* errOut) {
    QLocalSocket sock;
    sock.connectToServer(QString::fromStdString(socketPath_));
    if (!sock.waitForConnected(1500)) {
        if (errOut != nullptr) {
            *errOut = sock.errorString().toStdString();
        }
        return false;
    }

    std::string req;
    req.reserve(256 + body.size());
    req += method;
    req += " ";
    req += path;
    req += " HTTP/1.1\r\nHost: local-tailscaled.sock\r\nConnection: close\r\n";
    if (!body.empty()) {
        req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    }
    req += "\r\n";
    req += body;

    sock.write(req.data(), static_cast<qint64>(req.size()));
    sock.flush();

    QByteArray raw;
    while (sock.waitForReadyRead(2000)) {
        raw.append(sock.readAll());
    }
    raw.append(sock.readAll());

    const int hdrEnd = raw.indexOf("\r\n\r\n");
    if (hdrEnd < 0) {
        if (errOut != nullptr) {
            *errOut = "invalid HTTP response from tailscaled";
        }
        return false;
    }

    const QByteArray statusLine = raw.left(raw.indexOf("\r\n"));
    if (!statusLine.contains(" 200 ") && !statusLine.contains(" 204 ")) {
        if (errOut != nullptr) {
            *errOut = "tailscaled HTTP error: " + statusLine.toStdString();
        }
        return false;
    }

    bodyOut.assign(raw.constData() + hdrEnd + 4, static_cast<size_t>(raw.size() - hdrEnd - 4));
    return true;
}

bool UnixHttpTailscaleClient::fetchStatusJson(std::string& jsonOut, std::string* errOut) {
    return requestHttp("GET", "/localapi/v0/status", {}, jsonOut, errOut);
}

bool UnixHttpTailscaleClient::fetchPrefsJson(std::string& jsonOut, std::string* errOut) {
    return requestHttp("GET", "/localapi/v0/prefs", {}, jsonOut, errOut);
}

bool UnixHttpTailscaleClient::patchPrefs(const std::string& patchJson, std::string* errOut) {
    std::string ignored;
    return requestHttp("PATCH", "/localapi/v0/prefs", patchJson, ignored, errOut);
}

TailscaleManager::TailscaleManager(std::unique_ptr<ITailscaleClient> client, QObject* parent)
    : QObject(parent), client_(std::move(client)) {
    if (client_ != nullptr && client_->isAvailable()) {
        available_ = true;
        refreshState();
    }
}

bool TailscaleManager::parseLocalApiStatus(std::string_view statusJson, TailscaleState& out) {
    auto doc = ipc::JsonDoc::parse(statusJson);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return false;
    }

    TailscaleState st;
    if (auto v = ipc::json::getStr(doc.root(), "BackendState")) {
        st.backendState.assign(*v);
    }
    st.connected = (st.backendState == "Running");
    if (auto v = ipc::json::getStr(doc.root(), "Version")) {
        st.version.assign(*v);
    }
    if (yyjson_val* tailnet = yyjson_obj_get(doc.root(), "CurrentTailnet"); tailnet && yyjson_is_obj(tailnet)) {
        if (auto v = ipc::json::getStr(tailnet, "Name")) {
            st.tailnetName.assign(*v);
        }
        if (auto v = ipc::json::getStr(tailnet, "MagicDNSSuffix")) {
            st.magicDnsSuffix.assign(*v);
        }
    }

    if (st.connected) {
        if (yyjson_val* selfVal = yyjson_obj_get(doc.root(), "Self"); selfVal && yyjson_is_obj(selfVal)) {
            st.self = parsePeerObj(selfVal);
        }
        if (yyjson_val* peersVal = yyjson_obj_get(doc.root(), "Peer"); peersVal && yyjson_is_obj(peersVal)) {
            yyjson_obj_iter it = yyjson_obj_iter_with(peersVal);
            yyjson_val* k = nullptr;
            while ((k = yyjson_obj_iter_next(&it)) != nullptr) {
                yyjson_val* pObj = yyjson_obj_iter_get_val(k);
                st.peers.push_back(parsePeerObj(pObj));
            }
        }
        std::sort(st.peers.begin(), st.peers.end(), [](const Peer& a, const Peer& b) {
            if (a.online != b.online) {
                return a.online > b.online;
            }
            return a.hostname < b.hostname;
        });
    }

    out = std::move(st);
    return true;
}

void TailscaleManager::refreshState() {
    if (client_ == nullptr || !client_->isAvailable()) {
        return;
    }
    std::string statusJson;
    if (!client_->fetchStatusJson(statusJson)) {
        return;
    }
    TailscaleState next;
    if (!parseLocalApiStatus(statusJson, next)) {
        return;
    }

    std::string prefsJson;
    if (client_->fetchPrefsJson(prefsJson)) {
        auto pdoc = ipc::JsonDoc::parse(prefsJson);
        if (pdoc.valid()) {
            next.exitNodeAllowLanAccess =
                ipc::json::getBool(pdoc.root(), "ExitNodeAllowLANAccess").value_or(false);
        }
    }

    {
        std::unique_lock lock(mu_);
        state_ = next;
    }
    if (ipcServer_ != nullptr) {
        ipcServer_->publishEvent("tailscale", [&next](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, next);
            return obj;
        });
    }
}

TailscaleState TailscaleManager::getState() const {
    std::shared_lock lock(mu_);
    return state_;
}

bool TailscaleManager::connectTailscale(std::string* errOut) {
    if (!available_) {
        return false;
    }
    if (!client_->patchPrefs(R"({"WantRunning":true,"WantRunningSet":true})", errOut)) {
        return false;
    }
    refreshState();
    return true;
}

bool TailscaleManager::disconnectTailscale(std::string* errOut) {
    if (!available_) {
        return false;
    }
    if (!client_->patchPrefs(R"({"WantRunning":false,"WantRunningSet":true})", errOut)) {
        return false;
    }
    refreshState();
    return true;
}

bool TailscaleManager::setExitNode(const std::string& id, std::string* errOut) {
    if (!available_) {
        return false;
    }
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addStr(root, "ExitNodeID", id);
    doc.addBool(root, "ExitNodeIDSet", true);
    doc.addBool(root, "ExitNodeIPSet", true);
    if (!client_->patchPrefs(doc.toNdjson(), errOut)) {
        return false;
    }
    refreshState();
    return true;
}

bool TailscaleManager::setAllowLanAccess(bool enabled, std::string* errOut) {
    if (!available_) {
        return false;
    }
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    doc.addBool(root, "ExitNodeAllowLANAccess", enabled);
    doc.addBool(root, "ExitNodeAllowLANAccessSet", true);
    if (!client_->patchPrefs(doc.toNdjson(), errOut)) {
        return false;
    }
    refreshState();
    return true;
}

void TailscaleManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const TailscaleState& st) {
    doc.addBool(obj, "connected", st.connected);
    doc.addStr(obj, "version", st.version);
    doc.addStr(obj, "backendState", st.backendState);
    doc.addStr(obj, "magicDnsSuffix", st.magicDnsSuffix);
    doc.addStr(obj, "tailnetName", st.tailnetName);
    doc.addBool(obj, "exitNodeAllowLanAccess", st.exitNodeAllowLanAccess);

    yyjson_mut_val* selfObj = doc.newObj();
    serializePeer(doc, selfObj, st.self);
    doc.addVal(obj, "self", selfObj);

    yyjson_mut_val* peers = doc.newArr();
    for (const auto& p : st.peers) {
        yyjson_mut_val* po = doc.newObj();
        serializePeer(doc, po, p);
        doc.arrAddVal(peers, po);
    }
    doc.addVal(obj, "peers", peers);
}

void TailscaleManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (!available_) {
        return;
    }
    server.addCapability("tailscale");
    server.registerSubscriptionService("tailscale", [this](ipc::JsonMutDoc& doc) {
        const TailscaleState st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("tailscale.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "tailscale.getStatus") {
            const TailscaleState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "tailscale.refresh") {
            refreshState();
            conn.respondSuccess(req.id, "refreshed");
            return;
        }

        std::string err;
        bool ok = false;
        std::string msg;
        if (req.method == "tailscale.connect") {
            ok = connectTailscale(&err);
            msg = "connected";
        } else if (req.method == "tailscale.disconnect") {
            ok = disconnectTailscale(&err);
            msg = "disconnected";
        } else if (req.method == "tailscale.setExitNode") {
            const std::string id(ipc::json::getStr(req.params, "id").value_or(""));
            ok = setExitNode(id, &err);
            msg = "exit node updated";
        } else if (req.method == "tailscale.setAllowLanAccess") {
            const bool en = ipc::json::getBool(req.params, "enabled").value_or(false);
            ok = setAllowLanAccess(en, &err);
            msg = "lan access updated";
        } else {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }

        if (!ok) {
            conn.respondError(req.id, err);
            return;
        }
        conn.respondSuccess(req.id, msg);
    });
}

}  // namespace dms::tailscale
