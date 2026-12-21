#include "fcitx5/fcitx5_manager.hpp"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QDBusConnectionInterface>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

#include <algorithm>

namespace dms::fcitx5 {

namespace {

constexpr const char* kBusName = "org.fcitx.Fcitx5";
constexpr const char* kObjPath = "/controller";
constexpr const char* kIface = "org.fcitx.Fcitx.Controller1";

QDBusMessage callController(const char* method, const QVariantList& args, std::string* errOut) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "session bus unavailable";
        }
        return {};
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QLatin1String(kBusName), QLatin1String(kObjPath), QLatin1String(kIface), QString::fromLatin1(method));
    msg.setArguments(args);
    QDBusMessage reply = bus.call(msg);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        if (errOut != nullptr) {
            *errOut = "fcitx5 " + std::string(method) + ": " + reply.errorMessage().toStdString();
        }
        return {};
    }
    return reply;
}

std::string trimCopy(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) {
        ++i;
    }
    return s.substr(i);
}

}  // namespace

bool Fcitx5DbusClient::currentIM(std::string& nameOut, std::string* errOut) {
    const QDBusMessage reply = callController("CurrentInputMethod", {}, errOut);
    if (reply.arguments().isEmpty()) {
        return false;
    }
    nameOut = reply.arguments().at(0).toString().toStdString();
    return true;
}

bool Fcitx5DbusClient::getGroups(
    std::vector<std::string>& groupsOut, std::string& currentOut, std::string* errOut) {
    const QDBusMessage r1 = callController("InputMethodGroups", {}, errOut);
    if (r1.arguments().isEmpty()) {
        return false;
    }
    groupsOut.clear();
    for (const auto& s : r1.arguments().at(0).toStringList()) {
        groupsOut.push_back(s.toStdString());
    }
    const QDBusMessage r2 = callController("CurrentInputMethodGroup", {}, errOut);
    if (r2.arguments().isEmpty()) {
        return false;
    }
    currentOut = r2.arguments().at(0).toString().toStdString();
    return true;
}

bool Fcitx5DbusClient::getGroup(const std::string& name, GroupInfo& out, std::string* errOut) {
    const QDBusMessage reply = callController("InputMethodGroupInfo", {QString::fromStdString(name)}, errOut);
    if (reply.arguments().size() < 2) {
        return false;
    }
    out.name = name;
    out.defaultLayout = reply.arguments().at(0).toString().toStdString();
    out.items.clear();

    const QVariant v = reply.arguments().at(1);
    if (v.canConvert<QDBusArgument>()) {
        const auto arg = v.value<QDBusArgument>();
        arg.beginArray();
        while (!arg.atEnd()) {
            arg.beginStructure();
            QString imName, layout;
            arg >> imName >> layout;
            arg.endStructure();
            out.items.push_back(GroupItem{imName.toStdString(), layout.toStdString()});
        }
        arg.endArray();
    }
    return true;
}

bool Fcitx5DbusClient::setGroup(const GroupInfo& info, std::string* errOut) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "session bus unavailable";
        }
        return false;
    }
    QDBusArgument itemsArg;
    itemsArg.beginArray(QMetaType::fromType<QVariantList>());
    for (const auto& item : info.items) {
        itemsArg.beginStructure();
        itemsArg << QString::fromStdString(item.name) << QString::fromStdString(item.layout);
        itemsArg.endStructure();
    }
    itemsArg.endArray();

    const QDBusMessage reply = callController(
        "SetInputMethodGroupInfo",
        {QString::fromStdString(info.name), QString::fromStdString(info.defaultLayout), QVariant::fromValue(itemsArg)},
        errOut);
    return reply.type() == QDBusMessage::ReplyMessage;
}

bool Fcitx5DbusClient::addGroup(const std::string& name, std::string* errOut) {
    return callController("AddInputMethodGroup", {QString::fromStdString(name)}, errOut).type() ==
           QDBusMessage::ReplyMessage;
}

bool Fcitx5DbusClient::removeGroup(const std::string& name, std::string* errOut) {
    return callController("RemoveInputMethodGroup", {QString::fromStdString(name)}, errOut).type() ==
           QDBusMessage::ReplyMessage;
}

bool Fcitx5DbusClient::switchGroup(const std::string& name, std::string* errOut) {
    return callController("SwitchInputMethodGroup", {QString::fromStdString(name)}, errOut).type() ==
           QDBusMessage::ReplyMessage;
}

bool Fcitx5DbusClient::setCurrentIM(const std::string& name, std::string* errOut) {
    return callController("SetCurrentIM", {QString::fromStdString(name)}, errOut).type() ==
           QDBusMessage::ReplyMessage;
}

bool Fcitx5DbusClient::availableIMs(std::vector<InputMethod>& out, std::string* errOut) {
    const QDBusMessage reply = callController("AvailableInputMethods", {}, errOut);
    if (reply.arguments().isEmpty()) {
        return false;
    }
    out.clear();
    const QVariant v = reply.arguments().at(0);
    if (v.canConvert<QDBusArgument>()) {
        const auto arg = v.value<QDBusArgument>();
        arg.beginArray();
        while (!arg.atEnd()) {
            arg.beginStructure();
            QString u, n, nat, ic, lbl, lang;
            bool cfg = false;
            arg >> u >> n >> nat >> ic >> lbl >> lang >> cfg;
            arg.endStructure();
            out.push_back(InputMethod{
                .uniqueName = u.toStdString(),
                .name = n.toStdString(),
                .nativeName = nat.toStdString(),
                .icon = ic.toStdString(),
                .label = lbl.toStdString(),
                .languageCode = lang.toStdString(),
                .configurable = cfg,
            });
        }
        arg.endArray();
    }
    return true;
}

bool Fcitx5DbusClient::getAddons(std::vector<Addon>& out, std::string* errOut) {
    const QDBusMessage reply = callController("GetAddons", {}, errOut);
    if (reply.arguments().isEmpty()) {
        return false;
    }
    out.clear();
    const QVariant v = reply.arguments().at(0);
    if (v.canConvert<QDBusArgument>()) {
        const auto arg = v.value<QDBusArgument>();
        arg.beginArray();
        while (!arg.atEnd()) {
            arg.beginStructure();
            QString u, n, c;
            int32_t cat = 0;
            bool cfg = false, en = false;
            arg >> u >> n >> c >> cat >> cfg >> en;
            arg.endStructure();
            out.push_back(Addon{
                .uniqueName = u.toStdString(),
                .name = n.toStdString(),
                .comment = c.toStdString(),
                .category = cat,
                .configurable = cfg,
                .enabled = en,
            });
        }
        arg.endArray();
    }
    return true;
}

bool Fcitx5DbusClient::setAddonEnabled(const std::string& name, bool enabled, std::string* errOut) {
    QDBusArgument listArg;
    listArg.beginArray(QMetaType::fromType<QVariantList>());
    listArg.beginStructure();
    listArg << QString::fromStdString(name) << enabled;
    listArg.endStructure();
    listArg.endArray();
    return callController("SetAddonsState", {QVariant::fromValue(listArg)}, errOut).type() ==
           QDBusMessage::ReplyMessage;
}

Fcitx5Manager::Fcitx5Manager(std::unique_ptr<IFcitx5Client> client) : client_(std::move(client)) {
    lostTimer_.setSingleShot(true);
    lostTimer_.setInterval(2000);
    connect(&lostTimer_, &QTimer::timeout, this, &Fcitx5Manager::expireOwnerLoss);
    restartTimer_.setSingleShot(true);
    restartTimer_.setInterval(10000);
    connect(&restartTimer_, &QTimer::timeout, this, [this] {
        if (!restartConnection_) return;
        server_->respondAsyncError(restartConnection_, restartId_,
                                   restartError_.empty() ? "fcitx5 did not come back after restarting" : restartError_);
        restartConnection_ = 0;
    });
}

bool Fcitx5Manager::renameGroup(
    const std::string& name, const std::string& rawNewName, std::string* errOut) {
    const std::string newName = trimCopy(rawNewName);
    if (newName.empty() || newName == name) {
        if (errOut != nullptr) {
            *errOut = "pick a different name";
        }
        return false;
    }
    std::vector<std::string> names;
    std::string cur;
    if (!client_->getGroups(names, cur, errOut)) {
        return false;
    }
    if (std::find(names.begin(), names.end(), newName) != names.end()) {
        if (errOut != nullptr) {
            *errOut = "a group named \"" + newName + "\" already exists";
        }
        return false;
    }
    GroupInfo info;
    if (!client_->getGroup(name, info, errOut)) {
        return false;
    }
    if (!client_->addGroup(newName, errOut)) {
        return false;
    }
    info.name = newName;
    if (!client_->setGroup(info, errOut)) {
        return false;
    }
    if (cur == name) {
        client_->switchGroup(newName, nullptr);
    }
    return client_->removeGroup(name, errOut);
}

void Fcitx5Manager::publishRunning(bool running) {
    if (running_ == running || !server_) return;
    running_ = running;
    auto caps = server_->serverInfo().capabilities;
    std::erase(caps, "fcitx5.running");
    if (running) caps.push_back("fcitx5.running");
    server_->setCapabilities(std::move(caps));
    server_->notifyCapabilityChange();
}

void Fcitx5Manager::expireOwnerLoss() {
    if (owner_.isEmpty()) publishRunning(false);
}

void Fcitx5Manager::updateOwner(const QString& owner) {
    if (owner_ == owner) return;
    owner_ = owner;
    if (!owner.isEmpty()) {
        loadedAddons_.clear();
        lostTimer_.stop();
        publishRunning(true);
        if (restartConnection_ && owner != restartOwner_) {
            restartTimer_.stop();
            server_->respondAsync(restartConnection_, restartId_, [](ipc::JsonMutDoc& doc) {
                auto* result = doc.newObj();
                doc.addBool(result, "success", true);
                return result;
            });
            restartConnection_ = 0;
        }
    } else if (running_) {
        lostTimer_.start();
    }
}

void Fcitx5Manager::registerIpc(ipc::IpcServer& server) {
    server_ = &server;
    server.addCapability("fcitx5");
    if (dynamic_cast<Fcitx5DbusClient*>(client_.get()) && !watcher_) {
        auto bus = QDBusConnection::sessionBus();
        watcher_ = std::make_unique<QDBusServiceWatcher>(kBusName, bus, QDBusServiceWatcher::WatchForOwnerChange);
        connect(watcher_.get(), &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString&, const QString&, const QString& owner) { updateOwner(owner); });
        if (bus.interface()) updateOwner(bus.interface()->serviceOwner(kBusName).value());
    }
    server.router().handlePrefix("fcitx5.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (client_ == nullptr) {
            conn.respondError(req.id, "fcitx5 client unavailable");
            return;
        }
        std::string err;

        if (req.method == "fcitx5.restart") {
            if (!watcher_ || owner_.isEmpty()) {
                conn.respondError(req.id, "fcitx5 is not running");
                return;
            }
            if (restartConnection_) {
                conn.respondError(req.id, "fcitx5 restart is already pending");
                return;
            }
            restartConnection_ = conn.connectionId();
            restartId_ = req.id;
            restartOwner_ = owner_;
            restartError_.clear();
            const auto generation = ++restartGeneration_;
            restartTimer_.start();
            auto msg = QDBusMessage::createMethodCall(kBusName, kObjPath, kIface, "Restart");
            auto* pending = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(msg, 2000), this);
            connect(pending, &QDBusPendingCallWatcher::finished, this, [this, pending, generation] {
                QDBusPendingReply<> reply = *pending;
                pending->deleteLater();
                if (restartConnection_ && restartGeneration_ == generation && reply.isError())
                    restartError_ = reply.error().message().toStdString();
            });
            return;
        }
        if (req.method == "fcitx5.currentIM") {
            std::string name;
            if (!client_->currentIM(name, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&name](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "name", name);
                return obj;
            });
            return;
        }
        if (req.method == "fcitx5.getGroups") {
            std::vector<std::string> groups;
            std::string cur;
            if (!client_->getGroups(groups, cur, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& g : groups) {
                    doc.arrAddStr(arr, g);
                }
                doc.addVal(obj, "groups", arr);
                doc.addStr(obj, "current", cur);
                return obj;
            });
            return;
        }
        if (req.method == "fcitx5.getGroup") {
            const auto name = ipc::json::getStr(req.params, "name");
            if (!name.has_value() || name->empty()) {
                conn.respondError(req.id, "name is required");
                return;
            }
            GroupInfo info;
            if (!client_->getGroup(std::string(*name), info, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&info](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "name", info.name);
                doc.addStr(obj, "defaultLayout", info.defaultLayout);
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& it : info.items) {
                    yyjson_mut_val* row = doc.newObj();
                    doc.addStr(row, "name", it.name);
                    doc.addStr(row, "layout", it.layout);
                    doc.arrAddVal(arr, row);
                }
                doc.addVal(obj, "items", arr);
                return obj;
            });
            return;
        }
        if (req.method == "fcitx5.setGroup") {
            const auto name = ipc::json::getStr(req.params, "name");
            if (!name.has_value() || name->empty()) {
                conn.respondError(req.id, "name is required");
                return;
            }
            GroupInfo info;
            info.name.assign(*name);
            info.defaultLayout = std::string(ipc::json::getStr(req.params, "defaultLayout").value_or(""));
            yyjson_val* items = (req.params != nullptr && yyjson_is_obj(req.params))
                                    ? yyjson_obj_get(req.params, "items")
                                    : nullptr;
            if (items == nullptr || !yyjson_is_arr(items)) {
                conn.respondError(req.id, "items is required");
                return;
            }
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(items, idx, max, item) {
                const auto imName = ipc::json::getStr(item, "name");
                if (!imName.has_value() || imName->empty()) {
                    conn.respondError(req.id, "item name is required");
                    return;
                }
                info.items.push_back(GroupItem{
                    std::string(*imName),
                    std::string(ipc::json::getStr(item, "layout").value_or("")),
                });
            }
            if (!client_->setGroup(info, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "fcitx5.addGroup") {
            const auto name = ipc::json::getStr(req.params, "name");
            if (!name.has_value() || name->empty()) {
                conn.respondError(req.id, "name is required");
                return;
            }
            if (!client_->addGroup(std::string(*name), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "fcitx5.removeGroup") {
            const auto name = ipc::json::getStr(req.params, "name");
            if (!name.has_value() || name->empty()) {
                conn.respondError(req.id, "name is required");
                return;
            }
            if (!client_->removeGroup(std::string(*name), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "fcitx5.setCurrentIM" || req.method == "fcitx5.switchGroup") {
            const auto name = ipc::json::getStr(req.params, "name");
            if (!name.has_value() || name->empty()) {
                conn.respondError(req.id, "name is required");
                return;
            }
            const bool switched = req.method == "fcitx5.setCurrentIM"
                                      ? client_->setCurrentIM(std::string(*name), &err)
                                      : client_->switchGroup(std::string(*name), &err);
            if (!switched) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "fcitx5.renameGroup") {
            const auto name = ipc::json::getStr(req.params, "name");
            const auto newName = ipc::json::getStr(req.params, "newName");
            if (!name.has_value() || !newName.has_value()) {
                conn.respondError(req.id, "name and newName are required");
                return;
            }
            if (!renameGroup(std::string(*name), std::string(*newName), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        if (req.method == "fcitx5.availableIMs") {
            std::vector<InputMethod> list;
            if (!client_->availableIMs(list, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& im : list) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addStr(item, "uniqueName", im.uniqueName);
                    doc.addStr(item, "name", im.name);
                    doc.addStr(item, "nativeName", im.nativeName);
                    doc.addStr(item, "icon", im.icon);
                    doc.addStr(item, "label", im.label);
                    doc.addStr(item, "languageCode", im.languageCode);
                    doc.addBool(item, "configurable", im.configurable);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "fcitx5.getAddons") {
            std::vector<Addon> addons;
            if (!client_->getAddons(addons, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            for (const auto& addon : addons) loadedAddons_.try_emplace(addon.uniqueName, addon.enabled);
            conn.respondWith(req.id, [this, &addons](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& a : addons) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addStr(item, "uniqueName", a.uniqueName);
                    doc.addStr(item, "name", a.name);
                    doc.addStr(item, "comment", a.comment);
                    doc.addInt(item, "category", a.category);
                    doc.addBool(item, "configurable", a.configurable);
                    doc.addBool(item, "enabled", a.enabled);
                    doc.addBool(item, "loaded", loadedAddons_.at(a.uniqueName));
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "fcitx5.setAddonEnabled") {
            const auto name = ipc::json::getStr(req.params, "name");
            const auto enabled = ipc::json::getBool(req.params, "enabled");
            if (!name.has_value() || !enabled.has_value()) {
                conn.respondError(req.id, "name and enabled are required");
                return;
            }
            if (*name == "dbus" && !*enabled) {
                conn.respondError(req.id, "the dbus addon is required to configure fcitx5");
                return;
            }
            if (!client_->setAddonEnabled(std::string(*name), *enabled, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::fcitx5
