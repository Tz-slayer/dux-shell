#pragma once

#include "ipc/ipc_server.hpp"

#include <QDBusServiceWatcher>
#include <QTimer>
#include <unordered_map>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dms::fcitx5 {

struct GroupItem {
    std::string name;
    std::string layout;
};

struct GroupInfo {
    std::string name;
    std::string defaultLayout;
    std::vector<GroupItem> items;
};

struct InputMethod {
    std::string uniqueName;
    std::string name;
    std::string nativeName;
    std::string icon;
    std::string label;
    std::string languageCode;
    bool configurable = false;
};

struct Addon {
    std::string uniqueName;
    std::string name;
    std::string comment;
    int32_t category = 0;
    bool configurable = false;
    bool enabled = false;
};

class IFcitx5Client {
public:
    virtual ~IFcitx5Client() = default;

    virtual bool currentIM(std::string& nameOut, std::string* errOut = nullptr) = 0;
    virtual bool getGroups(std::vector<std::string>& groupsOut, std::string& currentOut, std::string* errOut = nullptr) = 0;
    virtual bool getGroup(const std::string& name, GroupInfo& out, std::string* errOut = nullptr) = 0;
    virtual bool setGroup(const GroupInfo& info, std::string* errOut = nullptr) = 0;
    virtual bool addGroup(const std::string& name, std::string* errOut = nullptr) = 0;
    virtual bool removeGroup(const std::string& name, std::string* errOut = nullptr) = 0;
    virtual bool switchGroup(const std::string& name, std::string* errOut = nullptr) = 0;
    virtual bool setCurrentIM(const std::string& name, std::string* errOut = nullptr) = 0;
    virtual bool availableIMs(std::vector<InputMethod>& out, std::string* errOut = nullptr) = 0;
    virtual bool getAddons(std::vector<Addon>& out, std::string* errOut = nullptr) = 0;
    virtual bool setAddonEnabled(const std::string& name, bool enabled, std::string* errOut = nullptr) = 0;
};

class Fcitx5DbusClient final : public IFcitx5Client {
public:
    bool currentIM(std::string& nameOut, std::string* errOut = nullptr) override;
    bool getGroups(std::vector<std::string>& groupsOut, std::string& currentOut, std::string* errOut = nullptr) override;
    bool getGroup(const std::string& name, GroupInfo& out, std::string* errOut = nullptr) override;
    bool setGroup(const GroupInfo& info, std::string* errOut = nullptr) override;
    bool addGroup(const std::string& name, std::string* errOut = nullptr) override;
    bool removeGroup(const std::string& name, std::string* errOut = nullptr) override;
    bool switchGroup(const std::string& name, std::string* errOut = nullptr) override;
    bool setCurrentIM(const std::string& name, std::string* errOut = nullptr) override;
    bool availableIMs(std::vector<InputMethod>& out, std::string* errOut = nullptr) override;
    bool getAddons(std::vector<Addon>& out, std::string* errOut = nullptr) override;
    bool setAddonEnabled(const std::string& name, bool enabled, std::string* errOut = nullptr) override;
};

/// IPC adapter for org.fcitx.Fcitx5 /controller (org.fcitx.Fcitx.Controller1).
class Fcitx5Manager : public QObject {
    Q_OBJECT
public:
    explicit Fcitx5Manager(std::unique_ptr<IFcitx5Client> client = nullptr);

    bool renameGroup(const std::string& name, const std::string& newName, std::string* errOut = nullptr);
    void registerIpc(ipc::IpcServer& server);

private slots:
    void updateOwner(const QString& owner);
    void expireOwnerLoss();

private:
    void publishRunning(bool running);
    std::unique_ptr<IFcitx5Client> client_;
    std::unique_ptr<QDBusServiceWatcher> watcher_;
    QTimer lostTimer_;
    QTimer restartTimer_;
    QString owner_;
    bool running_ = false;
    ipc::IpcServer* server_ = nullptr;
    std::unordered_map<std::string, bool> loadedAddons_;
    uint64_t restartConnection_ = 0;
    ipc::RequestId restartId_;
    QString restartOwner_;
    std::string restartError_;
    uint64_t restartGeneration_ = 0;

};

}  // namespace dms::fcitx5
