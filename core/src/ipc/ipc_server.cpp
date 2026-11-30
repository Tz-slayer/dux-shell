#include "ipc/ipc_server.hpp"

#include <QFile>
#include <QMetaObject>

#include <systemd/sd-daemon.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <utility>

namespace dms::ipc {

namespace {

std::vector<std::string> parseCompatibleBytes(const std::string& raw) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start < raw.size()) {
        const size_t end = raw.find('\0', start);
        const std::string_view part = (end == std::string::npos)
            ? std::string_view(raw).substr(start)
            : std::string_view(raw).substr(start, end - start);
        if (!part.empty()) {
            out.emplace_back(part);
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return out;
}

const std::vector<std::string>& deviceCompatible() {
    static const std::vector<std::string> cached = []() {
        std::ifstream f("/proc/device-tree/compatible", std::ios::binary);
        if (!f) {
            return std::vector<std::string>{};
        }
        std::string buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return parseCompatibleBytes(buf);
    }();
    return cached;
}

}  // namespace

class IpcServer::SocketConnWriter final : public ConnWriter {
public:
    SocketConnWriter(uint64_t connId, QLocalSocket* socket, qint64 maxWriteBacklogBytes) noexcept
        : connId_(connId), socket_(socket), maxWriteBacklogBytes_(maxWriteBacklogBytes) {}

    [[nodiscard]] uint64_t connectionId() const noexcept override { return connId_; }

    bool writeRawLine(std::string_view ndjsonLine) override {
        if (socket_ == nullptr || socket_->state() != QLocalSocket::ConnectedState) {
            return false;
        }
        if (ndjsonLine.empty()) {
            return false;
        }
        if (socket_->bytesToWrite() > maxWriteBacklogBytes_) {
            return false;
        }
        const qint64 written = socket_->write(ndjsonLine.data(), static_cast<qint64>(ndjsonLine.size()));
        if (written != static_cast<qint64>(ndjsonLine.size())) {
            return false;
        }
        // Flush immediately on non-blocking socket to avoid waiting for another event-loop tick on small replies.
        socket_->flush();
        return true;
    }

    [[nodiscard]] bool isOpen() const override {
        return socket_ != nullptr && socket_->state() == QLocalSocket::ConnectedState;
    }

private:
    uint64_t connId_;
    QLocalSocket* socket_;
    qint64 maxWriteBacklogBytes_;
};

struct IpcServer::ClientState {
    uint64_t connId = 0;
    QLocalSocket* socket = nullptr;
    std::unique_ptr<SocketConnWriter> writer;
    QByteArray readBuf;
    bool subscribed = false;
};

IpcServer::IpcServer(QObject* parent) : IpcServer(Config{}, parent) {}

IpcServer::IpcServer(Config config, QObject* parent) : QObject(parent), config_(std::move(config)) {
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&server_, &QLocalServer::newConnection, this, &IpcServer::onNewConnection);
    installBuiltinRoutes();
}

IpcServer::~IpcServer() {
    close();
}

void IpcServer::installBuiltinRoutes() {
    router_.handle("ping", [](ConnWriter& conn, const Request& req) {
        conn.respondWith(req.id, [](JsonMutDoc& doc) {
            return yyjson_mut_str(doc.raw(), "pong");
        });
    });

    router_.handle("getServerInfo", [this](ConnWriter& conn, const Request& req) {
        const ServerInfo info = serverInfo();
        conn.respondWith(req.id, [&info](JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            appendServerInfo(doc, obj, info);
            return obj;
        });
    });

    router_.handle("shell.ready", [this](ConnWriter& conn, const Request& req) {
        const auto pid = json::getInt(req.params, "pid");
        if (!pid.has_value() || *pid <= 0 ||
            *pid > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
            conn.respondError(req.id, "invalid shell pid");
            return;
        }
        const auto readyPid = static_cast<quint32>(*pid);
        sd_notify(0, "READY=1");
        emit shellReadyReceived(readyPid);
        conn.respondSuccess(req.id);
    });
}

bool IpcServer::listen(const std::string& socketPath) {
    close();
    const QString qpath = QString::fromStdString(socketPath);
    // Remove leftover socket file if no live listener is bound to it.
    QLocalServer::removeServer(qpath);
    if (!server_.listen(qpath)) {
        return false;
    }
    socketPath_ = socketPath;
    return true;
}

void IpcServer::close() {
    subscribers_.clear();
    clientsById_.clear();
    for (auto& [sock, client] : clients_) {
        if (sock != nullptr) {
            sock->disconnect(this);
            sock->close();
        }
    }
    clients_.clear();

    if (server_.isListening()) {
        server_.close();
    }
    if (!socketPath_.empty()) {
        QFile::remove(QString::fromStdString(socketPath_));
        socketPath_.clear();
    }
}

void IpcServer::setCapabilities(std::vector<std::string> capabilities) {
    capabilities_ = std::move(capabilities);
    std::sort(capabilities_.begin(), capabilities_.end());
    capabilities_.erase(std::unique(capabilities_.begin(), capabilities_.end()), capabilities_.end());
}

void IpcServer::addCapability(std::string capability) {
    if (std::find(capabilities_.begin(), capabilities_.end(), capability) != capabilities_.end()) {
        return;
    }
    capabilities_.push_back(std::move(capability));
}

ServerInfo IpcServer::serverInfo() const {
    return ServerInfo{
        .apiVersion = kApiVersion,
        .cliVersion = config_.cliVersion,
        .capabilities = capabilities_,
        .compatible = deviceCompatible(),
    };
}

void IpcServer::registerSubscriptionService(std::string service, BuildDataFn snapshotFn) {
    snapshotBuilders_.insert_or_assign(std::move(service), std::move(snapshotFn));
}

void IpcServer::setSubscriptionLifecycleCallback(SubscriptionLifecycleCb cb) {
    lifecycleCb_ = std::move(cb);
}

void IpcServer::onNewConnection() {
    while (QLocalSocket* sock = server_.nextPendingConnection()) {
        const uint64_t cid = nextConnId_++;
        auto state = std::make_unique<ClientState>();
        state->connId = cid;
        state->socket = sock;
        state->writer = std::make_unique<SocketConnWriter>(cid, sock, config_.maxWriteBacklogBytes);
        ClientState* rawState = state.get();

        connect(sock, &QLocalSocket::readyRead, this, [this, rawState]() { onClientReadyRead(rawState); });
        connect(sock, &QLocalSocket::disconnected, this, [this, rawState]() { onClientDisconnected(rawState); });

        clientsById_.emplace(cid, rawState);
        clients_.emplace(sock, std::move(state));
    }
}

void IpcServer::onClientReadyRead(ClientState* client) {
    if (client == nullptr || client->socket == nullptr) {
        return;
    }

    client->readBuf.append(client->socket->readAll());
    if (static_cast<size_t>(client->readBuf.size()) > config_.maxLineBytes &&
        client->readBuf.indexOf('\n') < 0) {
        client->writer->respondError(std::monostate{}, "request line too large");
        client->socket->disconnectFromServer();
        return;
    }

    qsizetype offset = 0;
    while (true) {
        const qsizetype nl = client->readBuf.indexOf('\n', offset);
        if (nl < 0) {
            break;
        }
        qsizetype len = nl - offset;
        if (len > 0 && client->readBuf.at(offset + len - 1) == '\r') {
            --len;
        }
        if (len > 0) {
            const std::string_view line(client->readBuf.constData() + offset, static_cast<size_t>(len));
            processLine(client, line);
            // Handler might have closed the socket or triggered disconnect.
            if (clients_.find(client->socket) == clients_.end()) {
                return;
            }
        }
        offset = nl + 1;
    }

    if (offset > 0) {
        client->readBuf.remove(0, offset);
        // Shrink excess capacity after unusually large bursts so 24/7 RSS stays flat.
        if (client->readBuf.capacity() > 64 * 1024 && client->readBuf.isEmpty()) {
            client->readBuf.squeeze();
        }
    }
}

void IpcServer::onClientDisconnected(ClientState* client) {
    if (client == nullptr) {
        return;
    }

    std::vector<std::string> affectedServices;
    if (client->subscribed) {
        auto it = std::find_if(subscribers_.begin(), subscribers_.end(), [client](const SubscriberEntry& e) {
            return e.client == client;
        });
        if (it != subscribers_.end()) {
            if (it->subscribeAll) {
                for (const auto& [svc, _] : snapshotBuilders_) {
                    affectedServices.push_back(svc);
                }
            } else {
                affectedServices = it->services;
            }
            subscribers_.erase(it);
        }
    }

    QLocalSocket* sock = client->socket;
    clientsById_.erase(client->connId);
    clients_.erase(sock);
    if (sock != nullptr) {
        sock->deleteLater();
    }

    if (lifecycleCb_) {
        for (const auto& svc : affectedServices) {
            lifecycleCb_(svc, subscriberCountFor(svc));
        }
    }
}

void IpcServer::processLine(ClientState* client, std::string_view line) {
    yyjson_read_err readErr{};
    JsonDoc doc = JsonDoc::parse(line, &readErr);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        client->writer->respondError(std::monostate{}, "invalid json request");
        return;
    }

    RequestId id;
    if (yyjson_val* idVal = yyjson_obj_get(doc.root(), "id"); idVal != nullptr) {
        if (yyjson_is_sint(idVal)) {
            id = yyjson_get_sint(idVal);
        } else if (yyjson_is_uint(idVal)) {
            id = yyjson_get_uint(idVal);
        } else if (yyjson_is_str(idVal)) {
            id = std::string(yyjson_get_str(idVal), yyjson_get_len(idVal));
        }
    }

    const auto method = json::getStr(doc.root(), "method");
    if (!method.has_value() || method->empty()) {
        client->writer->respondError(id, "missing method");
        return;
    }

    yyjson_val* params = yyjson_obj_get(doc.root(), "params");
    const Request req{std::move(id), *method, params};

    if (req.method == "subscribe") {
        handleSubscribe(client, req);
        return;
    }

    router_.dispatch(*client->writer, req);
}

void IpcServer::handleSubscribe(ClientState* client, const Request& req) {
    std::vector<std::string> services;
    if (req.params != nullptr && yyjson_is_obj(req.params)) {
        yyjson_val* arr = yyjson_obj_get(req.params, "services");
        if (arr != nullptr && yyjson_is_arr(arr)) {
            size_t idx = 0;
            size_t max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(arr, idx, max, item) {
                if (yyjson_is_str(item)) {
                    services.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                }
            }
        }
    }

    if (services.empty()) {
        services.emplace_back("all");
    }

    const bool subscribeAll = std::find(services.begin(), services.end(), "all") != services.end();

    // Replace existing subscription for this socket if re-sent on the same connection.
    subscribers_.erase(
        std::remove_if(subscribers_.begin(), subscribers_.end(),
                       [client](const SubscriberEntry& e) { return e.client == client; }),
        subscribers_.end());

    client->subscribed = true;
    subscribers_.push_back(SubscriberEntry{
        .client = client,
        .id = req.id,
        .subscribeAll = subscribeAll,
        .services = services,
    });
    const SubscriberEntry& added = subscribers_.back();

    const ServerInfo info = serverInfo();
    sendServiceEvent(client, added.id, "server", [&info](JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        appendServerInfo(doc, obj, info);
        return obj;
    });

    for (const auto& [svc, snapshotFn] : snapshotBuilders_) {
        if (!matchesService(added, svc)) {
            continue;
        }
        sendServiceEvent(client, added.id, svc, snapshotFn);
        if (lifecycleCb_) {
            lifecycleCb_(svc, subscriberCountFor(svc));
        }
    }
}

void IpcServer::sendServiceEvent(
    ClientState* client, const RequestId& id, std::string_view service, const BuildDataFn& buildData) {
    if (client == nullptr || !client->writer->isOpen()) {
        return;
    }
    const std::string line = serializeServiceEvent(id, service, buildData);
    client->writer->writeRawLine(line);
}

void IpcServer::publishEvent(const std::string& service, const BuildDataFn& buildData) {
    if (subscribers_.empty()) {
        return;
    }

    // Fast path: when all matching subscribers have no request ID (the common DMSService pattern),
    // serialize once and fan out the identical buffer to every matching client.
    std::string sharedNoIdLine;
    bool builtShared = false;

    for (const auto& sub : subscribers_) {
        if (!matchesService(sub, service) || sub.client == nullptr || !sub.client->writer->isOpen()) {
            continue;
        }
        if (std::holds_alternative<std::monostate>(sub.id)) {
            if (!builtShared) {
                sharedNoIdLine = serializeServiceEvent(sub.id, service, buildData);
                builtShared = true;
            }
            sub.client->writer->writeRawLine(sharedNoIdLine);
        } else {
            sub.client->writer->writeRawLine(serializeServiceEvent(sub.id, service, buildData));
        }
    }
}

void IpcServer::postEvent(std::string service, BuildDataFn buildData) {
    QMetaObject::invokeMethod(
        this,
        [this, svc = std::move(service), fn = std::move(buildData)]() { publishEvent(svc, fn); },
        Qt::QueuedConnection);
}

bool IpcServer::respondAsync(uint64_t connId, const RequestId& id, const BuildDataFn& buildResult) {
    auto it = clientsById_.find(connId);
    if (it == clientsById_.end() || it->second == nullptr || !it->second->writer->isOpen()) {
        return false;
    }
    return it->second->writer->respondWith(id, buildResult);
}

bool IpcServer::respondAsyncError(uint64_t connId, const RequestId& id, std::string_view message) {
    auto it = clientsById_.find(connId);
    if (it == clientsById_.end() || it->second == nullptr || !it->second->writer->isOpen()) {
        return false;
    }
    return it->second->writer->respondError(id, message);
}

void IpcServer::postRespondAsync(uint64_t connId, RequestId id, BuildDataFn buildResult) {
    QMetaObject::invokeMethod(
        this,
        [this, connId, rid = std::move(id), fn = std::move(buildResult)]() {
            respondAsync(connId, rid, fn);
        },
        Qt::QueuedConnection);
}

void IpcServer::notifyCapabilityChange() {
    const ServerInfo info = serverInfo();
    publishEvent("server", [&info](JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        appendServerInfo(doc, obj, info);
        return obj;
    });
}

size_t IpcServer::subscriberCountFor(std::string_view service) const noexcept {
    size_t count = 0;
    for (const auto& sub : subscribers_) {
        if (matchesService(sub, service)) {
            ++count;
        }
    }
    return count;
}

bool IpcServer::matchesService(const SubscriberEntry& sub, std::string_view service) noexcept {
    if (sub.subscribeAll && service != "mpris.command") {
        return true;
    }
    for (const auto& s : sub.services) {
        if (s == service) {
            return true;
        }
        // Prefix subscriptions like "brightness" also deliver "brightness.update".
        if (service.size() > s.size() && service.starts_with(s) && service[s.size()] == '.') {
            return true;
        }
    }
    return false;
}

std::string IpcServer::serializeServiceEvent(
    const RequestId& id, std::string_view service, const BuildDataFn& buildData) {
    JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    ConnWriter::addId(doc, root, id);

    yyjson_mut_val* result = doc.newObj();
    doc.addStr(result, "service", service);
    yyjson_mut_val* data = buildData ? buildData(doc) : doc.newObj();
    if (data != nullptr) {
        doc.addVal(result, "data", data);
    }
    doc.addVal(root, "result", result);
    return doc.toNdjson();
}

void IpcServer::appendServerInfo(JsonMutDoc& doc, yyjson_mut_val* obj, const ServerInfo& info) {
    doc.addInt(obj, "apiVersion", info.apiVersion);
    if (!info.cliVersion.empty()) {
        doc.addStr(obj, "cliVersion", info.cliVersion);
    }
    yyjson_mut_val* caps = doc.newArr();
    for (const auto& cap : info.capabilities) {
        doc.arrAddStr(caps, cap);
    }
    doc.addVal(obj, "capabilities", caps);
    if (!info.compatible.empty()) {
        yyjson_mut_val* compat = doc.newArr();
        for (const auto& entry : info.compatible) {
            doc.arrAddStr(compat, entry);
        }
        doc.addVal(obj, "compatible", compat);
    }
}

}  // namespace dms::ipc
