#pragma once

#include "ipc/ipc_server.hpp"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVirtualObject>
#include <QObject>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dms::globalshortcuts {

struct Shortcut {
    std::string id;
    std::string description;
    std::vector<std::string> triggers;
    std::vector<std::string> preferred;

    bool operator==(const Shortcut& other) const noexcept = default;
};

struct App {
    std::string id;
    std::vector<Shortcut> shortcuts;

    bool operator==(const App& other) const noexcept = default;
};

struct Prompt {
    std::string token;
    std::string kind;  // "bind" or "configure"
    std::string appId;
    std::vector<Shortcut> shortcuts;
};

struct State {
    std::vector<App> apps;
    std::vector<Prompt> prompts;
};

struct TriggerEdit {
    std::string id;
    std::vector<std::string> triggers;
};

class GlobalShortcutsManager;
class HyprlandShortcuts;

class GnomeProviderDbus final : public QDBusVirtualObject {
    Q_OBJECT

public:
    explicit GnomeProviderDbus(GlobalShortcutsManager& mgr, QObject* parent = nullptr)
        : QDBusVirtualObject(parent), mgr_(mgr) {}

    QString introspect(const QString& path) const override;
    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override;

private:
    GlobalShortcutsManager& mgr_;
};

/// Manages compositor shortcuts, approval prompts, and globalshortcuts.* IPC.
class GlobalShortcutsManager : public QObject {
    Q_OBJECT

public:
    explicit GlobalShortcutsManager(
        std::string storeFilePath = {},
        bool autoStartDbus = true,
        QObject* parent = nullptr);
    ~GlobalShortcutsManager() override;

    [[nodiscard]] bool isAvailable() const noexcept { return available_; }
    [[nodiscard]] State getState() const;

    bool setTriggers(const std::string& appId, const std::string& shortcutId, const std::vector<std::string>& triggers, std::string* errOut = nullptr);
    bool removeApp(const std::string& appId, std::string* errOut = nullptr);
    bool submit(const std::string& token, const std::vector<TriggerEdit>& edits, std::string* errOut = nullptr);
    bool cancel(const std::string& token, std::string* errOut = nullptr);

    void beginPromptBind(const std::string& appId, const std::vector<Shortcut>& requested, const QDBusMessage& msg, const QDBusConnection& conn);
    void beginPromptConfigure(const std::string& appId, const QDBusMessage& msg, const QDBusConnection& conn);

    void registerIpc(ipc::IpcServer& server);

    static std::string gnomeAccelerator(std::string_view trigger, bool* expressibleOut = nullptr);
    static std::string triggerFromGnomeAccelerator(std::string_view accelerator);
    static std::vector<std::string> cleanTriggers(const std::vector<std::string>& triggers);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);

private:
    friend class HyprlandShortcuts;

    void offerHyprlandBindings(const std::string& appId, const std::vector<Shortcut>& requested);

    struct PendingPrompt {
        Prompt prompt;
        QDBusMessage replyTarget;
        QDBusConnection dbusConn{QStringLiteral("")};
        bool hasDbus = false;
    };

    void startDbusProvider();
    void notifyRebinder(const App& app);
    void publish();
    void loadStore();
    void saveStoreLocked() const;
    int appIndexLocked(const std::string& appId) const;
    std::vector<Shortcut> shortcutsLocked(const std::string& appId) const;
    void setShortcutsLocked(const std::string& appId, std::vector<Shortcut> shortcuts);

    std::string storePath_;
    bool available_ = false;
    mutable std::mutex mu_;
    std::vector<App> apps_;
    std::vector<PendingPrompt> pending_;
    uint64_t lastToken_ = 0;
    std::unique_ptr<GnomeProviderDbus> provider_;
    std::unique_ptr<HyprlandShortcuts> hyprland_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::globalshortcuts
