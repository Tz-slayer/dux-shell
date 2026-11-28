#include "tailscale/tailscale_manager.hpp"

#include <QLocalSocket>
#include <QTimer>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <unordered_map>

namespace fs = std::filesystem;

namespace dms::tailscale {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
        s.remove_suffix(1);
    }
    return std::string(s);
}

bool decodeChunkedBody(std::string_view in, std::string& out) {
    out.clear();
    size_t pos = 0;
    while (pos < in.size()) {
        const size_t lineEnd = in.find("\r\n", pos);
        if (lineEnd == std::string_view::npos) {
            return false;
        }
        std::string_view sizeTok = in.substr(pos, lineEnd - pos);
        if (const size_t semi = sizeTok.find(';'); semi != std::string_view::npos) {
            sizeTok = sizeTok.substr(0, semi);
        }
        sizeTok = trimAscii(sizeTok);
        if (sizeTok.empty()) {
            return false;
        }
        size_t chunkLen = 0;
        for (char c : sizeTok) {
            const unsigned char uc = static_cast<unsigned char>(c);
            if (std::isxdigit(uc) == 0) {
                return false;
            }
            chunkLen = chunkLen * 16U +
                       static_cast<size_t>(std::isdigit(uc) ? (c - '0') : (10 + std::tolower(uc) - 'a'));
        }
        pos = lineEnd + 2;
        if (chunkLen == 0) {
            return true;
        }
        if (pos + chunkLen + 2 > in.size()) {
            return false;
        }
        out.append(in.substr(pos, chunkLen));
        pos += chunkLen;
        if (in.substr(pos, 2) != "\r\n") {
            return false;
        }
        pos += 2;
    }
    return false;
}

std::string extractErrorMessage(std::string_view body) {
    auto doc = ipc::JsonDoc::parse(body);
    if (doc.valid() && yyjson_is_obj(doc.root())) {
        if (auto v = ipc::json::getStr(doc.root(), "error"); v.has_value() && !v->empty()) {
            return std::string(*v);
        }
        if (auto v = ipc::json::getStr(doc.root(), "Error"); v.has_value() && !v->empty()) {
            return std::string(*v);
        }
    }
    return trimAscii(body);
}

Peer parsePeerObj(yyjson_val* obj, const std::unordered_map<int64_t, std::string>& users) {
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
        if (!p.dnsName.empty()) {
            const size_t dot = p.dnsName.find('.');
            const std::string label = (dot == std::string::npos) ? p.dnsName : p.dnsName.substr(0, dot);
            if (!label.empty()) {
                p.hostname = label;
            }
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
    if (auto uid = ipc::json::getInt(obj, "UserID"); uid.has_value() && *uid > 0) {
        if (const auto it = users.find(*uid); it != users.end()) {
            p.owner = it->second;
        }
    }
    if (auto v = ipc::json::getStr(obj, "Relay")) {
        p.relay.assign(*v);
    }
    if (auto v = ipc::json::getStr(obj, "LastSeen")) {
        if (*v != "0001-01-01T00:00:00Z") {
            p.lastSeen.assign(*v);
        }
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

bool UnixHttpTailscaleClient::decodeHttpResponse(
    const QByteArray& raw, std::string& bodyOut, std::string* errOut) {
    const int hdrEnd = raw.indexOf("\r\n\r\n");
    if (hdrEnd < 0) {
        if (errOut != nullptr) {
            *errOut = "invalid HTTP response from tailscaled";
        }
        return false;
    }

    const int statusEnd = raw.indexOf("\r\n");
    const std::string_view statusLine(raw.constData(), static_cast<size_t>(statusEnd));
    const std::string headersLower = toLowerAscii(std::string_view(
        raw.constData() + statusEnd + 2, static_cast<size_t>(hdrEnd - statusEnd - 2)));
    const std::string_view rawBody(
        raw.constData() + hdrEnd + 4, static_cast<size_t>(raw.size() - hdrEnd - 4));

    std::string decodedBody;
    if (headersLower.find("transfer-encoding: chunked") != std::string::npos) {
        if (!decodeChunkedBody(rawBody, decodedBody)) {
            if (errOut != nullptr) {
                *errOut = "invalid chunked HTTP body from tailscaled";
            }
            return false;
        }
    } else {
        decodedBody.assign(rawBody);
    }

    if (statusLine.find(" 200 ") == std::string_view::npos &&
        statusLine.find(" 204 ") == std::string_view::npos) {
        const std::string bodyMsg = extractErrorMessage(decodedBody);
        std::string statusSummary(statusLine);
        if (statusSummary.starts_with("HTTP/1.1 ") || statusSummary.starts_with("HTTP/1.0 ")) {
            statusSummary = statusSummary.substr(9);
        }
        if (errOut != nullptr) {
            *errOut = bodyMsg.empty() ? ("tailscaled HTTP error: " + statusSummary)
                                      : (statusSummary + ": " + bodyMsg);
            if (statusSummary.starts_with("403") && toLowerAscii(bodyMsg).find("access denied") != std::string::npos) {
                const char* user = std::getenv("USER");
                *errOut += std::string(" (run: sudo tailscale set --operator=") +
                           (user != nullptr && user[0] != '\0' ? user : "$USER") + ")";
            }
        }
        return false;
    }

    bodyOut = std::move(decodedBody);
    return true;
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
    req += " HTTP/1.1\r\nHost: local-tailscaled.sock\r\nSec-Tailscale: localapi\r\nConnection: close\r\n";
    if (!body.empty()) {
        req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    }
    req += "\r\n";
    req += body;

    sock.write(req.data(), static_cast<qint64>(req.size()));
    sock.flush();

    QByteArray raw;
    auto isCompleteHttp = [&raw]() -> bool {
        const int hdrEnd = raw.indexOf("\r\n\r\n");
        if (hdrEnd < 0) {
            return false;
        }
        const std::string hdrs = toLowerAscii(std::string_view(raw.constData(), static_cast<size_t>(hdrEnd)));
        const std::string_view rawBody(raw.constData() + hdrEnd + 4, static_cast<size_t>(raw.size() - hdrEnd - 4));
        if (hdrs.find("transfer-encoding: chunked") != std::string::npos) {
            std::string tmp;
            return decodeChunkedBody(rawBody, tmp);
        }
        const size_t clPos = hdrs.find("content-length:");
        if (clPos != std::string::npos) {
            size_t vStart = clPos + 15;
            while (vStart < hdrs.size() && (hdrs[vStart] == ' ' || hdrs[vStart] == '\t')) ++vStart;
            const size_t clVal = std::strtoull(hdrs.c_str() + vStart, nullptr, 10);
            return rawBody.size() >= clVal;
        }
        return false;
    };

    raw.append(sock.readAll());
    while (!isCompleteHttp() && sock.state() == QLocalSocket::ConnectedState && sock.waitForReadyRead(2000)) {
        raw.append(sock.readAll());
    }
    raw.append(sock.readAll());

    return decodeHttpResponse(raw, bodyOut, errOut);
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
    debounceTimer_ = new QTimer(this);
    debounceTimer_->setSingleShot(true);
    debounceTimer_->setInterval(150);
    connect(debounceTimer_, &QTimer::timeout, this, &TailscaleManager::refreshState);

    reconnectTimer_ = new QTimer(this);
    reconnectTimer_->setSingleShot(true);
    connect(reconnectTimer_, &QTimer::timeout, this, &TailscaleManager::startIpnWatch);

    if (client_ != nullptr && client_->isAvailable()) {
        available_ = true;
        refreshState();
        if (!client_->socketPath().empty()) {
            startIpnWatch();
        }
    }
}

TailscaleManager::~TailscaleManager() {
    if (debounceTimer_ != nullptr) {
        debounceTimer_->stop();
    }
    if (reconnectTimer_ != nullptr) {
        reconnectTimer_->stop();
    }
    if (watchSock_ != nullptr) {
        watchSock_->disconnect(this);
        watchSock_->abort();
    }
}

void TailscaleManager::startIpnWatch() {
    if (client_ == nullptr || client_->socketPath().empty()) {
        return;
    }
    if (watchSock_ != nullptr) {
        watchSock_->disconnect(this);
        watchSock_->abort();
        watchSock_->deleteLater();
        watchSock_ = nullptr;
    }
    watchHeadersParsed_ = false;
    watchSock_ = new QLocalSocket(this);

    connect(watchSock_, &QLocalSocket::connected, this, [this]() {
        watchBackoffMs_ = 1000;
        const char* req =
            "GET /localapi/v0/watch-ipn-bus?mask=36870 HTTP/1.1\r\n"
            "Host: local-tailscaled.sock\r\n"
            "Sec-Tailscale: localapi\r\n\r\n";
        watchSock_->write(req);
        watchSock_->flush();
    });
    connect(watchSock_, &QLocalSocket::readyRead, this, [this]() {
        const QByteArray chunk = watchSock_->readAll();
        if (!watchHeadersParsed_) {
            if (!chunk.contains("\r\n\r\n")) {
                return;
            }
            watchHeadersParsed_ = true;
        }
        if (debounceTimer_ != nullptr) {
            debounceTimer_->start();
        }
    });
    connect(watchSock_, &QLocalSocket::disconnected, this, &TailscaleManager::scheduleWatchReconnect);
    connect(watchSock_, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        scheduleWatchReconnect();
    });

    watchSock_->connectToServer(QString::fromStdString(client_->socketPath()));
}

void TailscaleManager::scheduleWatchReconnect() {
    if (reconnectTimer_ == nullptr || reconnectTimer_->isActive()) {
        return;
    }
    reconnectTimer_->start(watchBackoffMs_);
    watchBackoffMs_ = std::min(watchBackoffMs_ * 2, 30000);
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

    std::unordered_map<int64_t, std::string> users;
    if (yyjson_val* usersVal = yyjson_obj_get(doc.root(), "User"); usersVal && yyjson_is_obj(usersVal)) {
        yyjson_obj_iter it = yyjson_obj_iter_with(usersVal);
        yyjson_val* k = nullptr;
        while ((k = yyjson_obj_iter_next(&it)) != nullptr) {
            const char* kstr = yyjson_get_str(k);
            yyjson_val* uObj = yyjson_obj_iter_get_val(k);
            if (kstr != nullptr && uObj != nullptr && yyjson_is_obj(uObj)) {
                if (auto login = ipc::json::getStr(uObj, "LoginName")) {
                    const int64_t uid = std::strtoll(kstr, nullptr, 10);
                    if (uid > 0) {
                        users.emplace(uid, std::string(*login));
                    }
                }
            }
        }
    }

    if (st.connected) {
        if (yyjson_val* selfVal = yyjson_obj_get(doc.root(), "Self"); selfVal && yyjson_is_obj(selfVal)) {
            st.self = parsePeerObj(selfVal, users);
            st.self.online = true;
        }
        if (yyjson_val* peersVal = yyjson_obj_get(doc.root(), "Peer"); peersVal && yyjson_is_obj(peersVal)) {
            yyjson_obj_iter it = yyjson_obj_iter_with(peersVal);
            yyjson_val* k = nullptr;
            while ((k = yyjson_obj_iter_next(&it)) != nullptr) {
                yyjson_val* pObj = yyjson_obj_iter_get_val(k);
                st.peers.push_back(parsePeerObj(pObj, users));
            }
        }
        std::sort(st.peers.begin(), st.peers.end(), [](const Peer& a, const Peer& b) {
            if (a.online != b.online) {
                return a.online > b.online;
            }
            return toLowerAscii(a.hostname) < toLowerAscii(b.hostname);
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
