#include "globalshortcuts/globalshortcuts_manager.hpp"
#include "globalshortcuts/hyprland_shortcuts.hpp"

#include <QDBusArgument>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QDBusVariant>
#include <QXmlStreamReader>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::globalshortcuts {

namespace {

constexpr const char* kProviderName = "org.gnome.Settings.GlobalShortcutsProvider";
constexpr const char* kProviderPath = "/org/gnome/Settings/GlobalShortcutsProvider";
constexpr const char* kPortalName = "org.freedesktop.impl.portal.desktop.gnome";
constexpr const char* kRebindPath = "/org/gnome/globalshortcuts";
constexpr const char* kRebindIface = "org.gnome.GlobalShortcutsRebind";
constexpr const char* kShellName = "org.gnome.Shell";
constexpr const char* kShellPath = "/org/gnome/Shell";

std::string defaultStorePath() {
    const char* cfg = std::getenv("XDG_CONFIG_HOME");
    std::string base = (cfg != nullptr && cfg[0] != '\0') ? cfg : "";
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        base = (home != nullptr && home[0] != '\0') ? (std::string(home) + "/.config") : "/tmp";
    }
    return base + "/dms/global-shortcuts.json";
}

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string trimAscii(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

bool compositorGrabsAccelerators(const QDBusConnection& conn) {
    if (!conn.isConnected()) {
        return false;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QString::fromLatin1(kShellName),
        QString::fromLatin1(kShellPath),
        QStringLiteral("org.freedesktop.DBus.Introspectable"),
        QStringLiteral("Introspect"));
    QDBusReply<QString> reply = conn.call(msg, QDBus::Block, 1500);
    if (!reply.isValid()) {
        return false;
    }

    QXmlStreamReader xml(reply.value());
    bool inShellIface = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const auto name = xml.name();
            if (name == QLatin1String("interface")) {
                inShellIface = (xml.attributes().value(QLatin1String("name")) == QLatin1String(kShellName));
            } else if (inShellIface && name == QLatin1String("method")) {
                if (xml.attributes().value(QLatin1String("name")) == QLatin1String("GrabAccelerators")) {
                    return true;
                }
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("interface")) {
            inShellIface = false;
        }
    }
    return false;
}

std::vector<Shortcut> decodeRequestedShortcuts(const QDBusArgument& arg) {
    std::vector<Shortcut> out;
    arg.beginArray();
    while (!arg.atEnd()) {
        Shortcut sc;
        QString qid;
        QVariantMap opts;
        arg.beginStructure();
        arg >> qid >> opts;
        arg.endStructure();
        sc.id = qid.toStdString();
        if (sc.id.empty()) {
            continue;
        }
        sc.description = opts.value(QStringLiteral("description")).toString().toStdString();
        const QVariant prefVar = opts.value(QStringLiteral("preferred_trigger"));
        QStringList accels;
        if (prefVar.canConvert<QStringList>()) {
            accels = prefVar.toStringList();
        } else if (prefVar.canConvert<QString>()) {
            const QString s = prefVar.toString();
            if (!s.isEmpty()) {
                accels.push_back(s);
            }
        }
        for (const QString& accel : accels) {
            const std::string t = triggerFromPortalAccelerator(accel.toStdString());
            if (!t.empty()) {
                sc.triggers.push_back(t);
            }
        }
        out.push_back(std::move(sc));
    }
    arg.endArray();
    return out;
}

QDBusArgument encodeGnomeShortcuts(const std::vector<Shortcut>& shortcuts) {
    QDBusArgument res;
    res.beginArray(qMetaTypeId<QPair<QString, QVariantMap>>());
    for (const auto& sc : shortcuts) {
        QStringList accels;
        for (const auto& tr : sc.triggers) {
            bool ok = false;
            const std::string g = GlobalShortcutsManager::gnomeAccelerator(tr, &ok);
            if (ok && !g.empty()) {
                accels.push_back(QString::fromStdString(g));
            }
        }
        QVariantMap opts;
        opts.insert(QStringLiteral("shortcuts"), accels);
        if (!sc.description.empty()) {
            opts.insert(QStringLiteral("description"), QString::fromStdString(sc.description));
        }
        res.beginStructure();
        res << QString::fromStdString(sc.id) << opts;
        res.endStructure();
    }
    res.endArray();
    return res;
}

void serializeShortcutsArr(ipc::JsonMutDoc& doc, yyjson_mut_val* parent, const char* key, const std::vector<Shortcut>& list) {
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& sc : list) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addStr(obj, "id", sc.id);
        if (!sc.description.empty()) {
            doc.addStr(obj, "description", sc.description);
        }
        yyjson_mut_val* tr = doc.newArr();
        for (const auto& t : sc.triggers) {
            doc.arrAddStr(tr, t);
        }
        doc.addVal(obj, "triggers", tr);
        if (!sc.preferred.empty()) {
            yyjson_mut_val* pref = doc.newArr();
            for (const auto& p : sc.preferred) {
                doc.arrAddStr(pref, p);
            }
            doc.addVal(obj, "preferred", pref);
        }
        doc.arrAddVal(arr, obj);
    }
    doc.addVal(parent, key, arr);
}

}  // namespace

QString GnomeProviderDbus::introspect(const QString& path) const {
    if (path != QLatin1String(kProviderPath)) {
        return {};
    }
    return QStringLiteral(
        "<node>"
        "  <interface name=\"org.gnome.Settings.GlobalShortcutsProvider\">"
        "    <method name=\"BindShortcuts\">"
        "      <arg name=\"app_id\" type=\"s\" direction=\"in\"/>"
        "      <arg name=\"parent_window\" type=\"s\" direction=\"in\"/>"
        "      <arg name=\"shortcuts\" type=\"a(sa{sv})\" direction=\"in\"/>"
        "      <arg name=\"shortcuts\" type=\"a(sa{sv})\" direction=\"out\"/>"
        "    </method>"
        "    <method name=\"ConfigureShortcuts\">"
        "      <arg name=\"app_id\" type=\"s\" direction=\"in\"/>"
        "      <arg name=\"parent_window\" type=\"s\" direction=\"in\"/>"
        "      <arg name=\"shortcuts\" type=\"a(sa{sv})\" direction=\"out\"/>"
        "    </method>"
        "  </interface>"
        "</node>");
}

bool GnomeProviderDbus::handleMessage(const QDBusMessage& message, const QDBusConnection& connection) {
    if (message.type() != QDBusMessage::MethodCallMessage ||
        message.interface() != QLatin1String(kProviderName)) {
        return false;
    }

    const QList<QVariant> args = message.arguments();
    if (message.member() == QLatin1String("BindShortcuts")) {
        if (args.size() < 3) {
            connection.send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.InvalidArgs"), QStringLiteral("missing arguments")));
            return true;
        }
        const std::string appId = args.at(0).toString().toStdString();
        if (appId.empty()) {
            connection.send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.InvalidArgs"), QStringLiteral("app id required")));
            return true;
        }
        std::vector<Shortcut> req;
        if (args.at(2).canConvert<QDBusArgument>()) {
            req = decodeRequestedShortcuts(args.at(2).value<QDBusArgument>());
        }
        message.setDelayedReply(true);
        mgr_.beginPromptBind(appId, req, message, connection);
        return true;
    }

    if (message.member() == QLatin1String("ConfigureShortcuts")) {
        if (args.isEmpty()) {
            connection.send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.InvalidArgs"), QStringLiteral("missing arguments")));
            return true;
        }
        const std::string appId = args.at(0).toString().toStdString();
        if (appId.empty()) {
            connection.send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.InvalidArgs"), QStringLiteral("app id required")));
            return true;
        }
        message.setDelayedReply(true);
        mgr_.beginPromptConfigure(appId, message, connection);
        return true;
    }
    return false;
}

GlobalShortcutsManager::GlobalShortcutsManager(
    std::string storeFilePath, bool autoStartDbus, QObject* parent)
    : QObject(parent),
      storePath_(storeFilePath.empty() ? defaultStorePath() : std::move(storeFilePath)) {
    loadStore();
    if (autoStartDbus) {
        startDbusProvider();
    }
}

GlobalShortcutsManager::~GlobalShortcutsManager() {
    hyprland_.reset();
    auto session = QDBusConnection::sessionBus();
    if (provider_ && session.isConnected()) {
        session.unregisterObject(QString::fromLatin1(kProviderPath));
        session.unregisterService(QString::fromLatin1(kProviderName));
    }
    std::lock_guard lock(mu_);
    for (const auto& p : pending_) {
        if (p.hasDbus) {
            p.dbusConn.send(p.replyTarget.createErrorReply(
                QStringLiteral("org.freedesktop.DBus.Error.AccessDenied"),
                QStringLiteral("global shortcuts request cancelled")));
        }
    }
    pending_.clear();
}

void GlobalShortcutsManager::startDbusProvider() {
    auto session = QDBusConnection::sessionBus();
    if (!compositorGrabsAccelerators(session)) {
        if (!qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE")) {
            auto provider = std::make_unique<HyprlandShortcuts>(*this);
            if (provider->start()) {
                hyprland_ = std::move(provider);
                available_ = true;
            }
        }
        return;
    }
    provider_ = std::make_unique<GnomeProviderDbus>(*this);
    if (!session.registerService(QString::fromLatin1(kProviderName))) {
        provider_.reset();
        return;
    }
    if (!session.registerVirtualObject(QString::fromLatin1(kProviderPath), provider_.get(), QDBusConnection::VirtualObjectRegisterOption::SingleNode)) {
        session.unregisterService(QString::fromLatin1(kProviderName));
        provider_.reset();
        return;
    }
    available_ = true;
}

std::string GlobalShortcutsManager::gnomeAccelerator(std::string_view trigger, bool* expressibleOut) {
    const std::string t = trimAscii(trigger);
    if (t.empty()) {
        if (expressibleOut != nullptr) *expressibleOut = false;
        return {};
    }

    std::vector<std::string> mods;
    std::string key;
    if (t == "+") {
        key = "plus";
    } else if (t.size() >= 2 && t.substr(t.size() - 2) == "++") {
        key = "plus";
        std::string_view modPart = std::string_view(t).substr(0, t.size() - 2);
        size_t pos = 0;
        while (pos <= modPart.size()) {
            size_t next = modPart.find('+', pos);
            std::string_view token = (next == std::string_view::npos) ? modPart.substr(pos) : modPart.substr(pos, next - pos);
            if (!token.empty()) mods.emplace_back(token);
            if (next == std::string_view::npos) break;
            pos = next + 1;
        }
    } else {
        size_t lastPlus = t.rfind('+');
        if (lastPlus == std::string::npos) {
            key = t;
        } else {
            key = t.substr(lastPlus + 1);
            std::string_view modPart = std::string_view(t).substr(0, lastPlus);
            size_t pos = 0;
            while (pos <= modPart.size()) {
                size_t next = modPart.find('+', pos);
                std::string_view token = (next == std::string_view::npos) ? modPart.substr(pos) : modPart.substr(pos, next - pos);
                if (!token.empty()) mods.emplace_back(token);
                if (next == std::string_view::npos) break;
                pos = next + 1;
            }
        }
    }

    if (key.empty()) {
        if (expressibleOut != nullptr) *expressibleOut = false;
        return {};
    }

    std::string out;
    for (const auto& mod : mods) {
        const std::string low = toLowerAscii(mod);
        if (low == "ctrl" || low == "control") out += "<Control>";
        else if (low == "shift") out += "<Shift>";
        else if (low == "alt") out += "<Alt>";
        else if (low == "super" || low == "win" || low == "meta" || low == "logo") out += "<Super>";
        else {
            if (expressibleOut != nullptr) *expressibleOut = false;
            return {};
        }
    }
    out += key;
    if (expressibleOut != nullptr) *expressibleOut = true;
    return out;
}

std::string GlobalShortcutsManager::triggerFromGnomeAccelerator(std::string_view accelerator) {
    std::string rest = trimAscii(accelerator);
    std::vector<std::string> parts;
    while (!rest.empty() && rest[0] == '<') {
        const size_t end = rest.find('>');
        if (end == std::string::npos) {
            break;
        }
        const std::string tag = toLowerAscii(rest.substr(1, end - 1));
        if (tag == "control" || tag == "ctrl" || tag == "ctl" || tag == "primary") parts.emplace_back("Ctrl");
        else if (tag == "shift" || tag == "shft") parts.emplace_back("Shift");
        else if (tag == "alt" || tag == "mod1") parts.emplace_back("Alt");
        else if (tag == "super" || tag == "mod4" || tag == "meta" || tag == "logo") parts.emplace_back("Super");
        rest = rest.substr(end + 1);
    }
    if (rest.empty()) {
        return {};
    }
    parts.push_back(rest);
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('+');
        out += parts[i];
    }
    return out;
}

std::vector<std::string> GlobalShortcutsManager::cleanTriggers(const std::vector<std::string>& triggers) {
    std::vector<std::string> out;
    for (const auto& tr : triggers) {
        const std::string trimmed = trimAscii(tr);
        if (trimmed.empty()) continue;
        if (std::find(out.begin(), out.end(), trimmed) == out.end()) {
            out.push_back(trimmed);
        }
    }
    return out;
}

void GlobalShortcutsManager::loadStore() {
    std::ifstream f(storePath_, std::ios::binary);
    if (!f) {
        return;
    }
    const std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    yyjson_doc* doc = yyjson_read(data.data(), data.size(), 0);
    if (doc == nullptr) {
        return;
    }
    yyjson_val* root = yyjson_doc_get_root(doc);
    yyjson_val* appsArr = yyjson_is_obj(root) ? yyjson_obj_get(root, "apps") : nullptr;
    if (yyjson_is_arr(appsArr)) {
        size_t idx = 0, max = 0;
        yyjson_val* appObj = nullptr;
        yyjson_arr_foreach(appsArr, idx, max, appObj) {
            if (!yyjson_is_obj(appObj)) continue;
            auto id = ipc::json::getStr(appObj, "id");
            if (!id.has_value() || id->empty()) continue;
            App app;
            app.id = std::string(*id);
            if (yyjson_val* scArr = yyjson_obj_get(appObj, "shortcuts"); yyjson_is_arr(scArr)) {
                size_t si = 0, smax = 0;
                yyjson_val* scObj = nullptr;
                yyjson_arr_foreach(scArr, si, smax, scObj) {
                    if (!yyjson_is_obj(scObj)) continue;
                    auto sid = ipc::json::getStr(scObj, "id");
                    if (!sid.has_value() || sid->empty()) continue;
                    Shortcut sc;
                    sc.id = std::string(*sid);
                    if (auto d = ipc::json::getStr(scObj, "description"); d.has_value()) {
                        sc.description = std::string(*d);
                    }
                    if (yyjson_val* trArr = yyjson_obj_get(scObj, "triggers"); yyjson_is_arr(trArr)) {
                        size_t ti = 0, tmax = 0;
                        yyjson_val* tv = nullptr;
                        yyjson_arr_foreach(trArr, ti, tmax, tv) {
                            if (yyjson_is_str(tv)) sc.triggers.emplace_back(yyjson_get_str(tv), yyjson_get_len(tv));
                        }
                    }
                    if (yyjson_val* prArr = yyjson_obj_get(scObj, "preferred"); yyjson_is_arr(prArr)) {
                        size_t pi = 0, pmax = 0;
                        yyjson_val* pv = nullptr;
                        yyjson_arr_foreach(prArr, pi, pmax, pv) {
                            if (yyjson_is_str(pv)) sc.preferred.emplace_back(yyjson_get_str(pv), yyjson_get_len(pv));
                        }
                    }
                    app.shortcuts.push_back(std::move(sc));
                }
            }
            apps_.push_back(std::move(app));
        }
    }
    yyjson_doc_free(doc);
}

void GlobalShortcutsManager::saveStoreLocked() const {
    std::error_code ec;
    const fs::path target(storePath_);
    fs::create_directories(target.parent_path(), ec);

    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    yyjson_mut_val* appsArr = doc.newArr();
    for (const auto& app : apps_) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addStr(obj, "id", app.id);
        serializeShortcutsArr(doc, obj, "shortcuts", app.shortcuts);
        doc.arrAddVal(appsArr, obj);
    }
    doc.addVal(root, "apps", appsArr);

    char* raw = yyjson_mut_write(doc.raw(), YYJSON_WRITE_PRETTY, nullptr);
    if (raw == nullptr) {
        return;
    }
    const fs::path tmpPath = target.string() + ".tmp." + std::to_string(::getpid());
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        out << raw << '\n';
    }
    std::free(raw);
    fs::rename(tmpPath, target, ec);
}

int GlobalShortcutsManager::appIndexLocked(const std::string& appId) const {
    for (size_t i = 0; i < apps_.size(); ++i) {
        if (apps_[i].id == appId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<Shortcut> GlobalShortcutsManager::shortcutsLocked(const std::string& appId) const {
    const int idx = appIndexLocked(appId);
    return (idx >= 0) ? apps_[idx].shortcuts : std::vector<Shortcut>{};
}

void GlobalShortcutsManager::setShortcutsLocked(const std::string& appId, std::vector<Shortcut> shortcuts) {
    const int idx = appIndexLocked(appId);
    if (idx < 0) {
        apps_.push_back(App{.id = appId, .shortcuts = std::move(shortcuts)});
        return;
    }
    apps_[idx].shortcuts = std::move(shortcuts);
}

State GlobalShortcutsManager::getState() const {
    std::lock_guard lock(mu_);
    State st;
    st.apps = apps_;
    for (const auto& p : pending_) {
        st.prompts.push_back(p.prompt);
    }
    return st;
}

void GlobalShortcutsManager::beginPromptBind(
    const std::string& appId,
    const std::vector<Shortcut>& requested,
    const QDBusMessage& msg,
    const QDBusConnection& conn) {
    std::vector<Shortcut> offer;
    bool hasNew = false;
    std::vector<Shortcut> saved;
    bool changed = false;
    {
        std::lock_guard lock(mu_);
        saved = shortcutsLocked(appId);
        for (const auto& req : requested) {
            Shortcut sc = req;
            sc.preferred = sc.triggers;
            auto it = std::find_if(saved.begin(), saved.end(), [&](const Shortcut& k) { return k.id == sc.id; });
            if (it == saved.end()) {
                hasNew = true;
                offer.push_back(std::move(sc));
            } else {
                sc.triggers = it->triggers;
                offer.push_back(std::move(sc));
            }
        }
        if (!hasNew) {
            changed = (offer != saved);
            if (changed) {
                setShortcutsLocked(appId, offer);
                saveStoreLocked();
            }
            conn.send(msg.createReply(QVariant::fromValue(encodeGnomeShortcuts(offer))));
        } else {
            ++lastToken_;
            pending_.push_back(PendingPrompt{
                .prompt = Prompt{
                    .token = std::to_string(lastToken_),
                    .kind = "bind",
                    .appId = appId,
                    .shortcuts = offer,
                },
                .replyTarget = msg,
                .dbusConn = conn,
                .hasDbus = true,
            });
        }
    }
    if (!hasNew && !changed) {
        return;
    }
    publish();
}

void GlobalShortcutsManager::offerHyprlandBindings(
    const std::string& appId, const std::vector<Shortcut>& requested) {
    {
        std::lock_guard lock(mu_);
        const auto pending = std::ranges::find_if(pending_, [&](const PendingPrompt& prompt) {
            return !prompt.hasDbus && prompt.prompt.appId == appId;
        });
        auto offer = pending == pending_.end() ? shortcutsLocked(appId) : pending->prompt.shortcuts;
        const auto savedCount = offer.size();
        for (auto shortcut : requested) {
            if (std::ranges::find(offer, shortcut.id, &Shortcut::id) != offer.end()) continue;
            shortcut.preferred = shortcut.triggers;
            offer.push_back(std::move(shortcut));
        }
        if (offer.size() == savedCount) return;
        if (pending != pending_.end()) {
            pending->prompt.shortcuts = std::move(offer);
        } else {
            constexpr size_t maxPendingPrompts = 64;
            if (pending_.size() >= maxPendingPrompts) return;
            pending_.push_back(PendingPrompt{
                .prompt = Prompt{
                    .token = std::to_string(++lastToken_),
                    .kind = "bind",
                    .appId = appId,
                    .shortcuts = std::move(offer),
                },
                .replyTarget = {},
            });
        }
    }
    publish();
}

void GlobalShortcutsManager::beginPromptConfigure(
    const std::string& appId, const QDBusMessage& msg, const QDBusConnection& conn) {
    {
        std::lock_guard lock(mu_);
        const auto saved = shortcutsLocked(appId);
        if (saved.empty()) {
            conn.send(msg.createReply(QVariant::fromValue(encodeGnomeShortcuts({}))));
            return;
        }
        ++lastToken_;
        pending_.push_back(PendingPrompt{
            .prompt = Prompt{
                .token = std::to_string(lastToken_),
                .kind = "configure",
                .appId = appId,
                .shortcuts = saved,
            },
            .replyTarget = msg,
            .dbusConn = conn,
            .hasDbus = true,
        });
    }
    publish();
}

bool GlobalShortcutsManager::setTriggers(
    const std::string& appId,
    const std::string& shortcutId,
    const std::vector<std::string>& triggers,
    std::string* errOut) {
    App updated;
    {
        std::lock_guard lock(mu_);
        auto shortcuts = shortcutsLocked(appId);
        auto it = std::find_if(shortcuts.begin(), shortcuts.end(), [&](const Shortcut& sc) { return sc.id == shortcutId; });
        if (it == shortcuts.end()) {
            if (errOut != nullptr) *errOut = "app has no such global shortcut";
            return false;
        }
        it->triggers = cleanTriggers(triggers);
        updated = App{.id = appId, .shortcuts = std::move(shortcuts)};
        if (hyprland_ && !hyprland_->rebind(updated, errOut)) return false;
        setShortcutsLocked(appId, updated.shortcuts);
        saveStoreLocked();
    }
    publish();
    notifyRebinder(updated);
    return true;
}

bool GlobalShortcutsManager::removeApp(const std::string& appId, std::string* errOut) {
    {
        std::lock_guard lock(mu_);
        const int idx = appIndexLocked(appId);
        if (idx < 0) {
            if (errOut != nullptr) *errOut = "app has no global shortcuts";
            return false;
        }
        if (hyprland_ && !hyprland_->rebind(App{.id = appId, .shortcuts = {}}, errOut)) return false;
        apps_.erase(apps_.begin() + idx);
        saveStoreLocked();
    }
    publish();
    notifyRebinder(App{.id = appId, .shortcuts = {}});
    return true;
}

bool GlobalShortcutsManager::submit(const std::string& token, const std::vector<TriggerEdit>& edits, std::string* errOut) {
    PendingPrompt item;
    std::vector<Shortcut> shortcuts;
    {
        std::lock_guard lock(mu_);
        auto it = std::find_if(pending_.begin(), pending_.end(), [&](const PendingPrompt& p) { return p.prompt.token == token; });
        if (it == pending_.end()) {
            if (errOut != nullptr) *errOut = "unknown or expired prompt";
            return false;
        }
        shortcuts = it->prompt.shortcuts;
        for (auto& sc : shortcuts) {
            auto eit = std::find_if(edits.begin(), edits.end(), [&](const TriggerEdit& e) { return e.id == sc.id; });
            if (eit != edits.end()) {
                sc.triggers = cleanTriggers(eit->triggers);
            }
        }
        if (hyprland_ && !hyprland_->rebind(App{.id = it->prompt.appId, .shortcuts = shortcuts}, errOut)) return false;
        item = std::move(*it);
        pending_.erase(it);
        setShortcutsLocked(item.prompt.appId, shortcuts);
        saveStoreLocked();
    }
    if (item.hasDbus) {
        item.dbusConn.send(item.replyTarget.createReply(QVariant::fromValue(encodeGnomeShortcuts(shortcuts))));
    }
    publish();
    return true;
}

bool GlobalShortcutsManager::cancel(const std::string& token, std::string* errOut) {
    PendingPrompt item;
    {
        std::lock_guard lock(mu_);
        auto it = std::find_if(pending_.begin(), pending_.end(), [&](const PendingPrompt& p) { return p.prompt.token == token; });
        if (it == pending_.end()) {
            if (errOut != nullptr) *errOut = "unknown or expired prompt";
            return false;
        }
        item = std::move(*it);
        pending_.erase(it);
    }
    if (item.hasDbus) {
        item.dbusConn.send(item.replyTarget.createErrorReply(
            QStringLiteral("org.freedesktop.DBus.Error.AccessDenied"),
            QStringLiteral("global shortcuts request denied")));
    } else if (hyprland_) {
        hyprland_->dismissed(QString::fromStdString(item.prompt.appId));
    }
    publish();
    return true;
}

void GlobalShortcutsManager::notifyRebinder(const App& app) {
    if (!provider_) {
        return;
    }
    auto session = QDBusConnection::sessionBus();
    if (!session.isConnected()) {
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalName),
        QString::fromLatin1(kRebindPath),
        QString::fromLatin1(kRebindIface),
        QStringLiteral("RebindShortcuts"));
    msg << QString::fromStdString(app.id) << QVariant::fromValue(encodeGnomeShortcuts(app.shortcuts));
    session.send(msg);
}

void GlobalShortcutsManager::publish() {
    if (ipcServer_ == nullptr) {
        return;
    }
    const State st = getState();
    ipcServer_->publishEvent("globalshortcuts", [&st](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });
}

void GlobalShortcutsManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    yyjson_mut_val* appsArr = doc.newArr();
    for (const auto& app : st.apps) {
        yyjson_mut_val* aObj = doc.newObj();
        doc.addStr(aObj, "id", app.id);
        serializeShortcutsArr(doc, aObj, "shortcuts", app.shortcuts);
        doc.arrAddVal(appsArr, aObj);
    }
    doc.addVal(obj, "apps", appsArr);

    yyjson_mut_val* promptsArr = doc.newArr();
    for (const auto& p : st.prompts) {
        yyjson_mut_val* pObj = doc.newObj();
        doc.addStr(pObj, "token", p.token);
        doc.addStr(pObj, "kind", p.kind);
        doc.addStr(pObj, "appId", p.appId);
        serializeShortcutsArr(doc, pObj, "shortcuts", p.shortcuts);
        doc.arrAddVal(promptsArr, pObj);
    }
    doc.addVal(obj, "prompts", promptsArr);
}

void GlobalShortcutsManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (available_) {
        server.addCapability("globalshortcuts");
    }

    server.registerSubscriptionService("globalshortcuts", [this](ipc::JsonMutDoc& doc) {
        const State st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("globalshortcuts.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "globalshortcuts.getState") {
            const State st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "globalshortcuts.submit") {
            const auto token = ipc::json::getStr(req.params, "token");
            if (!token.has_value() || token->empty()) {
                conn.respondError(req.id, "token is required");
                return;
            }
            yyjson_val* scArr = (req.params != nullptr && yyjson_is_obj(req.params))
                ? yyjson_obj_get(req.params, "shortcuts")
                : nullptr;
            if (!yyjson_is_arr(scArr)) {
                conn.respondError(req.id, "missing shortcuts parameter");
                return;
            }
            std::vector<TriggerEdit> edits;
            size_t idx = 0, max = 0;
            yyjson_val* item = nullptr;
            yyjson_arr_foreach(scArr, idx, max, item) {
                if (!yyjson_is_obj(item)) continue;
                auto id = ipc::json::getStr(item, "id");
                if (!id.has_value()) continue;
                TriggerEdit edit;
                edit.id = std::string(*id);
                if (yyjson_val* tArr = yyjson_obj_get(item, "triggers"); yyjson_is_arr(tArr)) {
                    size_t ti = 0, tmax = 0;
                    yyjson_val* tv = nullptr;
                    yyjson_arr_foreach(tArr, ti, tmax, tv) {
                        if (yyjson_is_str(tv)) edit.triggers.emplace_back(yyjson_get_str(tv), yyjson_get_len(tv));
                    }
                }
                edits.push_back(std::move(edit));
            }
            std::string err;
            if (!submit(std::string(*token), edits, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "global shortcuts saved");
            return;
        }
        if (req.method == "globalshortcuts.cancel") {
            const auto token = ipc::json::getStr(req.params, "token");
            if (!token.has_value() || token->empty()) {
                conn.respondError(req.id, "token is required");
                return;
            }
            std::string err;
            if (!cancel(std::string(*token), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "global shortcuts request denied");
            return;
        }
        if (req.method == "globalshortcuts.setTriggers") {
            const auto appId = ipc::json::getStr(req.params, "appId");
            const auto id = ipc::json::getStr(req.params, "id");
            if (!appId.has_value() || appId->empty() || !id.has_value() || id->empty()) {
                conn.respondError(req.id, "appId and id are required");
                return;
            }
            std::vector<std::string> triggers;
            if (yyjson_val* tArr = yyjson_obj_get(req.params, "triggers"); yyjson_is_arr(tArr)) {
                size_t ti = 0, tmax = 0;
                yyjson_val* tv = nullptr;
                yyjson_arr_foreach(tArr, ti, tmax, tv) {
                    if (yyjson_is_str(tv)) triggers.emplace_back(yyjson_get_str(tv), yyjson_get_len(tv));
                }
            }
            std::string err;
            if (!setTriggers(std::string(*appId), std::string(*id), triggers, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "global shortcut saved");
            return;
        }
        if (req.method == "globalshortcuts.remove") {
            const auto appId = ipc::json::getStr(req.params, "appId");
            if (!appId.has_value() || appId->empty()) {
                conn.respondError(req.id, "appId is required");
                return;
            }
            std::string err;
            if (!removeApp(std::string(*appId), &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "global shortcuts removed");
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::globalshortcuts
