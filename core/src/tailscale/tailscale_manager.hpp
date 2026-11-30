#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>

#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <string>
#include <vector>

class QLocalSocket;
class QTimer;

namespace dms::tailscale {

struct Peer {
    std::string id;
    std::string hostname;
    std::string dnsName;
    std::string tailscaleIp;
    std::string tailscaleIpv6;
    std::string os;
    bool online = false;
    std::string lastSeen;
    bool exitNode = false;
    bool exitNodeOption = false;
    std::vector<std::string> tags;
    std::string owner;
    std::string relay;
    bool active = false;
    int64_t rxBytes = 0;
    int64_t txBytes = 0;
};

struct TailscalePrefs {
    bool acceptRoutes = false;
    bool acceptDns = false;
    bool shieldsUp = false;
    bool runSsh = false;
    std::string hostname;
    std::string operatorUser;
    std::string controlUrl;
    bool advertiseExitNode = false;
    std::vector<std::string> advertiseRoutes;
};

struct TailscaleProfile {
    std::string id;
    std::string name;
    std::string tailnet;
};

struct ProfilesResult {
    bool canOperate = false;
    bool grantAvailable = false;
    std::string current;
    std::vector<TailscaleProfile> profiles;
};

struct ExitNodeSuggestion {
    std::string id;
    std::string name;
};

struct TailscaleState {
    bool connected = false;
    std::string version;
    std::string backendState;
    std::string magicDnsSuffix;
    std::string tailnetName;
    bool exitNodeAllowLanAccess = false;
    Peer self;
    std::vector<Peer> peers;
    TailscalePrefs prefs;
    std::string authUrl;
};

class ITailscaleClient {
public:
    virtual ~ITailscaleClient() = default;

    [[nodiscard]] virtual bool isAvailable() const = 0;
    [[nodiscard]] virtual std::string socketPath() const { return {}; }
    virtual bool fetchStatusJson(std::string& jsonOut, std::string* errOut = nullptr) = 0;
    virtual bool fetchPrefsJson(std::string& jsonOut, std::string* errOut = nullptr) = 0;
    virtual bool patchPrefs(const std::string& patchJson, std::string* errOut = nullptr) = 0;
    virtual bool requestLocalApi(
        const char* /*method*/,
        const char* /*path*/,
        const std::string& /*body*/,
        std::string& /*bodyOut*/,
        int* httpStatusOut = nullptr,
        std::string* errOut = nullptr) {
        if (httpStatusOut != nullptr) *httpStatusOut = 0;
        if (errOut != nullptr) *errOut = "not supported";
        return false;
    }
};

/// Plain HTTP/1.1 LocalAPI client over /var/run/tailscale/tailscaled.sock.
class UnixHttpTailscaleClient final : public ITailscaleClient {
public:
    explicit UnixHttpTailscaleClient(std::string socketPath = "/var/run/tailscale/tailscaled.sock");

    [[nodiscard]] bool isAvailable() const override;
    [[nodiscard]] std::string socketPath() const override { return socketPath_; }
    bool fetchStatusJson(std::string& jsonOut, std::string* errOut = nullptr) override;
    bool fetchPrefsJson(std::string& jsonOut, std::string* errOut = nullptr) override;
    bool patchPrefs(const std::string& patchJson, std::string* errOut = nullptr) override;
    bool requestLocalApi(
        const char* method,
        const char* path,
        const std::string& body,
        std::string& bodyOut,
        int* httpStatusOut = nullptr,
        std::string* errOut = nullptr) override;

    static bool decodeHttpResponse(
        const QByteArray& raw, std::string& bodyOut, std::string* errOut, int* httpStatusOut = nullptr);

private:
    bool requestHttp(
        const char* method,
        const char* path,
        const std::string& body,
        std::string& bodyOut,
        std::string* errOut,
        int* httpStatusOut = nullptr);

    std::string socketPath_;
};

/// Manages Tailscale daemon status/control over LocalAPI and tailscale.* IPC.
class TailscaleManager : public QObject {
    Q_OBJECT

public:
    explicit TailscaleManager(std::unique_ptr<ITailscaleClient> client = nullptr, QObject* parent = nullptr);
    ~TailscaleManager() override;

    [[nodiscard]] bool isAvailable() const noexcept { return available_; }
    [[nodiscard]] TailscaleState getState() const;

    void refreshState();
    bool connectTailscale(std::string* errOut = nullptr);
    bool disconnectTailscale(std::string* errOut = nullptr);
    bool setExitNode(const std::string& id, std::string* errOut = nullptr);
    bool setAllowLanAccess(bool enabled, std::string* errOut = nullptr);
    bool login(std::string* errOut = nullptr);
    bool logout(std::string* errOut = nullptr);
    bool profiles(ProfilesResult& out, std::string* errOut = nullptr);
    bool switchProfile(const std::string& id, std::string* errOut = nullptr);
    bool removeProfile(const std::string& id, std::string* errOut = nullptr);
    bool suggestExitNode(ExitNodeSuggestion& out, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);

    static bool parseLocalApiStatus(std::string_view statusJson, TailscaleState& out);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const TailscaleState& st);

private:
    void startIpnWatch();
    void scheduleWatchReconnect();

    std::unique_ptr<ITailscaleClient> client_;
    bool available_ = false;
    mutable std::shared_mutex mu_;
    TailscaleState state_;
    ipc::IpcServer* ipcServer_ = nullptr;

    QLocalSocket* watchSock_ = nullptr;
    QTimer* debounceTimer_ = nullptr;
    QTimer* reconnectTimer_ = nullptr;
    bool watchHeadersParsed_ = false;
    int watchBackoffMs_ = 1000;
};

}  // namespace dms::tailscale
