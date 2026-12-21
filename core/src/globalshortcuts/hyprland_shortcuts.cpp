#include "globalshortcuts/hyprland_shortcuts.hpp"

#include "cli/config_commands.hpp"

#include <QDBusConnectionInterface>
#include <QDBusReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <map>
#include <utility>

namespace dms::globalshortcuts {

namespace {

constexpr auto kPortal = "org.freedesktop.portal.Desktop";
constexpr auto kHyprlandPortal = "org.freedesktop.impl.portal.desktop.hyprland";
constexpr auto kInterface = "org.freedesktop.impl.portal.GlobalShortcuts";
constexpr auto kMonitorRule =
    "type='method_call',interface='org.freedesktop.impl.portal.GlobalShortcuts'";
constexpr qsizetype kMaxBytes = 1024 * 1024;
constexpr std::size_t kMaxRequests = 128;
constexpr int kMaxSessions = 256;
constexpr int kMaxAttempts = 5;
constexpr int kDebounceMs = 200;
constexpr int kRetryMs = 1000;
constexpr int kTimeoutMs = 2000;

bool printable(const QString& value) {
    if (value.isEmpty() || value.size() > 256) {
        return false;
    }
    const auto codePoints = value.toUcs4();
    return std::ranges::all_of(codePoints, [](uint point) { return QChar::isPrint(point); });
}

QString normalizedModifier(QString modifier) {
    modifier = modifier.trimmed().toLower();
    if (modifier == "ctrl" || modifier == "control") return QStringLiteral("Ctrl");
    if (modifier == "shift") return QStringLiteral("Shift");
    if (modifier == "alt" || modifier == "mod1") return QStringLiteral("Alt");
    if (modifier == "super" || modifier == "logo" || modifier == "mod4" ||
        modifier == "meta" || modifier == "win" || modifier == "mainmod") return QStringLiteral("Super");
    return {};
}

QStringList splitTrigger(const QString& source, bool ignoreUnknown) {
    const QString trigger = source.trimmed();
    QStringList parts;
    if (trigger == QStringLiteral("+")) {
        return {trigger};
    }
    const bool plusKey = trigger.endsWith(QStringLiteral("++"));
    auto tokens = (plusKey ? trigger.chopped(2) : trigger).split(QLatin1Char('+'));
    const QString key = plusKey ? QStringLiteral("+") : tokens.takeLast().trimmed();
    if (!printable(key)) {
        return {};
    }
    for (const auto& token : tokens) {
        const auto mode = normalizedModifier(token);
        if (mode.isEmpty()) {
            if (!ignoreUnknown) return {};
        } else if (!parts.contains(mode)) {
            parts.push_back(mode);
        }
    }
    parts.push_back(key);
    return parts;
}

QString hyprlandKey(const std::string& source) {
    auto parts = splitTrigger(QString::fromStdString(source), false);
    if (parts.empty()) {
        return {};
    }
    auto& key = parts.last();
    if (key == QStringLiteral("+")) {
        key = QStringLiteral("plus");
    } else if (key.size() == 1) {
        key = key.toUpper();
    }
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        parts[i] = parts[i].toUpper();
    }
    return parts.join(QStringLiteral(" + "));
}

QByteArray quoteLua(const QString& source) {
    auto value = source.toUtf8();
    value.replace("\\", "\\\\");
    value.replace("\"", "\\\"");
    for (auto& byte : value) {
        if (static_cast<unsigned char>(byte) < 32 || byte == '\x7f') byte = ' ';
    }
    return '"' + value + '"';
}

QString fromLuaString(QString value) {
    value.replace(QStringLiteral("\\\""), QStringLiteral("\""));
    value.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
    return value;
}

const QRegularExpression& globalBindPattern() {
    static const QRegularExpression pattern(QStringLiteral(
        R"regex(^\s*(?:hl\.unbind\("(?:[^"\\]|\\.)*"\);\s*)?hl\.bind\("((?:[^"\\]|\\.)*)",\s*hl\.dsp\.global\("((?:[^"\\]|\\.)*)"\)\s*[,)].*$)regex"));
    return pattern;
}

QString configRoot() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
}

const char* readString(sd_bus_message* message, char type = 's') {
    const char* value = nullptr;
    return sd_bus_message_read_basic(message, type, &value) > 0 ? value : nullptr;
}

std::vector<std::string> readAccelerators(sd_bus_message* message, const QByteArray& type) {
    std::vector<std::string> values;
    if (type == "s") {
        if (const char* value = readString(message)) values.emplace_back(triggerFromPortalAccelerator(value));
    } else if (type == "as" && sd_bus_message_enter_container(message, 'a', "s") > 0) {
        while (const char* value = readString(message)) {
            if (values.size() < 8) values.emplace_back(triggerFromPortalAccelerator(value));
        }
        sd_bus_message_exit_container(message);
    } else {
        sd_bus_message_skip(message, type.constData());
    }
    return GlobalShortcutsManager::cleanTriggers(values);
}

bool readShortcutProperties(sd_bus_message* message, Shortcut& shortcut) {
    if (sd_bus_message_enter_container(message, 'a', "{sv}") <= 0) return false;
    while (sd_bus_message_enter_container(message, 'e', "sv") > 0) {
        const char* key = readString(message);
        const char* signature = nullptr;
        char valueType = 0;
        if (!key || sd_bus_message_peek_type(message, &valueType, &signature) <= 0 ||
            valueType != 'v' || !signature) return false;
        const QByteArray type(signature);
        if (sd_bus_message_enter_container(message, 'v', type.constData()) <= 0) return false;
        if (std::string_view(key) == "description" && type == "s") {
            if (const char* value = readString(message)) {
                shortcut.description = QString::fromUtf8(value).left(4096).toStdString();
            }
        } else if (std::string_view(key) == "preferred_trigger") {
            shortcut.triggers = readAccelerators(message, type);
        } else if (sd_bus_message_skip(message, type.constData()) < 0) {
            return false;
        }
        if (sd_bus_message_exit_container(message) < 0 || sd_bus_message_exit_container(message) < 0) return false;
    }
    return sd_bus_message_exit_container(message) >= 0;
}

std::vector<Shortcut> readShortcuts(sd_bus_message* message) {
    std::vector<Shortcut> shortcuts;
    if (sd_bus_message_enter_container(message, 'a', "(sa{sv})") <= 0) return shortcuts;
    while (shortcuts.size() < kMaxRequests && sd_bus_message_enter_container(message, 'r', "sa{sv}") > 0) {
        const char* id = readString(message);
        if (!id) return {};
        Shortcut shortcut{};
        shortcut.id = id;
        if (!readShortcutProperties(message, shortcut) || sd_bus_message_exit_container(message) < 0) return {};
        if (printable(QString::fromStdString(shortcut.id))) shortcuts.push_back(std::move(shortcut));
    }
    return shortcuts;
}

}  // namespace

std::string triggerFromPortalAccelerator(std::string_view accelerator) {
    const auto trigger = QString::fromUtf8(accelerator.data(), static_cast<qsizetype>(accelerator.size())).trimmed();
    if (trigger.startsWith(QLatin1Char('<'))) {
        return GlobalShortcutsManager::triggerFromGnomeAccelerator(trigger.toStdString());
    }
    return splitTrigger(trigger, true).join(QLatin1Char('+')).toStdString();
}

std::vector<App> matchHyprlandShortcuts(
    const QByteArray& entries, std::string_view appId, const std::vector<Shortcut>& requested) {
    const auto json = QJsonDocument::fromJson(entries);
    std::map<std::string, std::vector<Shortcut>> matches;
    for (const auto& entry : json.array()) {
        const auto object = entry.toObject();
        const auto name = object.value(QStringLiteral("name")).toString();
        const auto separator = name.indexOf(QLatin1Char(':'));
        if (separator < 0) continue;
        const auto app = name.left(separator);
        const auto id = name.mid(separator + 1);
        if (app == QStringLiteral("quickshell") || !printable(app) || !printable(id)) continue;
        const auto appName = app.toStdString();
        if (!appId.empty() && appId != appName) continue;
        const auto saved = std::ranges::find(requested, id.toStdString(), &Shortcut::id);
        if (saved == requested.end()) continue;
        auto& candidates = matches[appName];
        if (std::ranges::find(candidates, saved->id, &Shortcut::id) != candidates.end()) continue;
        auto shortcut = *saved;
        if (shortcut.description.empty()) shortcut.description = object.value(QStringLiteral("description")).toString().toStdString();
        candidates.push_back(std::move(shortcut));
    }
    if (appId.empty() && matches.size() != 1) {
        return {};
    }
    std::vector<App> result;
    for (auto& [id, shortcuts] : matches) {
        result.push_back(App{.id = id, .shortcuts = std::move(shortcuts)});
    }
    return result;
}

std::optional<QByteArray> replaceHyprlandShortcuts(const QByteArray& existing, const App& app) {
    const QString appId = QString::fromStdString(app.id);
    if (!printable(appId) || appId.contains(QLatin1Char(':'))) return std::nullopt;
    QSet<QString> keys;
    QList<QByteArray> bindings;
    for (const auto& shortcut : app.shortcuts) {
        const auto id = QString::fromStdString(shortcut.id);
        if (!printable(id)) return std::nullopt;
        for (const auto& trigger : shortcut.triggers) {
            const auto key = hyprlandKey(trigger);
            if (key.isEmpty()) return std::nullopt;
            if (keys.contains(key.toUpper())) continue;
            keys.insert(key.toUpper());
            const auto keyLiteral = quoteLua(key);
            const auto desc = quoteLua(QString::fromStdString(shortcut.description));
            bindings.push_back("hl.unbind(" + keyLiteral + "); hl.bind(" + keyLiteral +
                ", hl.dsp.global(" + quoteLua(appId + ':' + id) + "), { description = " + desc + " })");
        }
    }

    QList<QByteArray> lines;
    const auto prefix = appId + QLatin1Char(':');
    for (const auto& line : existing.split('\n')) {
        const auto match = globalBindPattern().match(QString::fromUtf8(line));
        const auto key = fromLuaString(match.captured(1));
        if (match.hasMatch() && (fromLuaString(match.captured(2)).startsWith(prefix) || keys.contains(key.toUpper()))) {
            if (!lines.empty() && lines.last().trimmed() == "hl.unbind(" + quoteLua(key) + ")") lines.removeLast();
            continue;
        }
        lines.push_back(line);
    }
    if (bindings.empty()) return lines.join('\n');
    if (!lines.empty() && lines.last().isEmpty()) lines.removeLast();
    lines.append(bindings);
    lines.push_back(QByteArray{});
    return lines.join('\n');
}

HyprlandShortcuts::HyprlandShortcuts(GlobalShortcutsManager& manager)
    : manager_(manager), bus_(nullptr, sd_bus_unref) {
    debounce_.setSingleShot(true);
    queryTimeout_.setSingleShot(true);
    socket_.setReadBufferSize(kMaxBytes + 1);

    connect(&debounce_, &QTimer::timeout, this, &HyprlandShortcuts::startQuery);
    connect(&queryTimeout_, &QTimer::timeout, this, [this] { finishQuery(false); });
    connect(&socket_, &QLocalSocket::connected, this, [this] { socket_.write("j/globalshortcuts"); });
    connect(&socket_, &QLocalSocket::readyRead, this, &HyprlandShortcuts::readQuery);
    connect(&socket_, &QLocalSocket::disconnected, this, [this] {
        readQuery();
        finishQuery(true);
    });
    connect(&socket_, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError error) {
        if (error != QLocalSocket::PeerClosedError) finishQuery(false);
    });
    connect(&portalWatcher_, &QDBusServiceWatcher::serviceOwnerChanged, this,
        [this](const QString& name, const QString&, const QString& owner) {
            if (name == QLatin1String(kPortal)) {
                portalOwner_ = owner;
                sessions_.clear();
            } else {
                hyprlandPortalOwner_ = owner;
            }
        });
}

HyprlandShortcuts::~HyprlandShortcuts() {
    disconnect(&socket_, nullptr, this, nullptr);
    socket_.abort();
}

bool HyprlandShortcuts::start() {
    const auto signature = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    const auto runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (signature.isEmpty() || signature == QStringLiteral(".") || signature == QStringLiteral("..") ||
        signature.contains(QLatin1Char('/')) || !QDir::isAbsolutePath(runtimeDir)) return false;
    socketPath_ = runtimeDir + QStringLiteral("/hypr/") + signature + QStringLiteral("/.socket.sock");
    if (!QFileInfo::exists(socketPath_)) return false;

    const auto config = configRoot();
    if (config.isEmpty() || !cli::resolveInclude("hyprland", "binds-user.lua", config.toStdString()).included) return false;
    bindsPath_ = config + QStringLiteral("/hypr/dms/binds-user.lua");

    const auto session = QDBusConnection::sessionBus();
    if (!session.isConnected()) return false;
    portalWatcher_.setConnection(session);
    portalWatcher_.addWatchedService(QString::fromLatin1(kPortal));
    portalWatcher_.addWatchedService(QString::fromLatin1(kHyprlandPortal));
    const QDBusReply<QString> owner = session.interface()->serviceOwner(QString::fromLatin1(kPortal));
    if (owner.isValid()) portalOwner_ = owner.value();
    const QDBusReply<QString> backend = session.interface()->serviceOwner(QString::fromLatin1(kHyprlandPortal));
    if (backend.isValid()) hyprlandPortalOwner_ = backend.value();

    sd_bus* rawBus = nullptr;
    if (sd_bus_new(&rawBus) < 0) return false;
    bus_.reset(rawBus);
    auto address = qgetenv("DBUS_SESSION_BUS_ADDRESS");
    if (address.isEmpty()) address = "unix:path=" + QUrl::toPercentEncoding(runtimeDir, "/") + "/bus";
    if (sd_bus_set_address(bus_.get(), address.constData()) < 0 ||
        sd_bus_set_bus_client(bus_.get(), true) < 0 ||
        sd_bus_set_monitor(bus_.get(), true) < 0 ||
        sd_bus_set_method_call_timeout(bus_.get(), kTimeoutMs * 1000) < 0 ||
        sd_bus_start(bus_.get()) < 0) return false;
    if (sd_bus_call_method(bus_.get(), "org.freedesktop.DBus", "/org/freedesktop/DBus",
            "org.freedesktop.DBus.Monitoring", "BecomeMonitor", nullptr, nullptr, "asu",
            1, kMonitorRule, uint32_t{0}) < 0) {
        qWarning("Could not monitor Hyprland global shortcut registrations on the session bus");
        return false;
    }
    const int fd = sd_bus_get_fd(bus_.get());
    if (fd < 0) return false;

    notifier_ = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
    connect(notifier_.get(), &QSocketNotifier::activated, this, [this] {
        int processed = 0;
        do {
            sd_bus_message* rawMessage = nullptr;
            processed = sd_bus_process(bus_.get(), &rawMessage);
            const std::unique_ptr<sd_bus_message, decltype(&sd_bus_message_unref)> message(rawMessage, sd_bus_message_unref);
            if (message) noteMessage(message.get());
        } while (processed > 0);
        if (processed < 0) notifier_->setEnabled(false);
    });
    return true;
}

void HyprlandShortcuts::noteMessage(sd_bus_message* message) {
    const char* sender = sd_bus_message_get_sender(message);
    const char* destination = sd_bus_message_get_destination(message);
    if (!sender || QString::fromLatin1(sender) != portalOwner_ || portalOwner_.isEmpty() || !destination ||
        (std::string_view(destination) != kHyprlandPortal && QString::fromLatin1(destination) != hyprlandPortalOwner_)) return;
    const bool create = sd_bus_message_is_method_call(message, kInterface, "CreateSession") > 0;
    if (!create && sd_bus_message_is_method_call(message, kInterface, "BindShortcuts") <= 0) return;
    if (!readString(message, 'o')) return;
    const char* session = readString(message, 'o');
    if (!session) return;
    const auto path = QString::fromUtf8(session);
    if (create) {
        const char* appId = readString(message);
        if (!appId) return;
        if (sessions_.size() >= kMaxSessions) sessions_.clear();
        sessions_.insert(path, QString::fromUtf8(appId));
        return;
    }
    const auto found = sessions_.constFind(path);
    if (found != sessions_.cend() && (found->isEmpty() || dismissed_.contains(*found))) return;
    if (waiting_.size() >= kMaxRequests) return;
    auto shortcuts = readShortcuts(message);
    if (shortcuts.empty()) return;
    waiting_.push_back(Request{.appId = sessions_.value(path), .shortcuts = std::move(shortcuts)});
    if (inFlight_.empty()) debounce_.start(kDebounceMs);
}

void HyprlandShortcuts::startQuery() {
    if (!inFlight_.empty() || waiting_.empty()) return;
    inFlight_.swap(waiting_);
    response_.clear();
    queryTimeout_.start(kTimeoutMs);
    socket_.connectToServer(socketPath_);
}

void HyprlandShortcuts::readQuery() {
    if (inFlight_.empty()) return;
    response_.append(socket_.read(kMaxBytes + 1 - response_.size()));
    if (response_.size() > kMaxBytes) finishQuery(false);
}

void HyprlandShortcuts::finishQuery(bool success) {
    if (inFlight_.empty()) return;
    queryTimeout_.stop();
    processRequests(success, response_);
    inFlight_.clear();
    socket_.abort();
    response_.clear();
    if (!waiting_.empty()) debounce_.start(kRetryMs);
}

void HyprlandShortcuts::processRequests(bool success, const QByteArray& response) {
    std::map<std::string, std::vector<Shortcut>> matchedApps;
    for (auto& request : inFlight_) {
        auto apps = success ? matchHyprlandShortcuts(response, request.appId.toStdString(), request.shortcuts)
                            : std::vector<App>{};
        if (apps.empty()) {
            if (++request.attempts < kMaxAttempts && waiting_.size() < kMaxRequests) waiting_.push_back(std::move(request));
            continue;
        }
        for (auto& app : apps) {
            auto& offered = matchedApps[app.id];
            for (auto& shortcut : app.shortcuts) {
                if (std::ranges::find(offered, shortcut.id, &Shortcut::id) == offered.end()) {
                    offered.push_back(std::move(shortcut));
                }
            }
        }
    }
    for (const auto& [appId, offered] : matchedApps) {
        if (!dismissed_.contains(QString::fromStdString(appId))) manager_.offerHyprlandBindings(appId, offered);
    }
}

bool HyprlandShortcuts::rebind(const App& app, std::string* error) const {
    auto fail = [&](const QString& message) {
        if (error) *error = message.toStdString();
        return false;
    };
    if (!QDir().mkpath(QFileInfo(bindsPath_).absolutePath())) return fail(QStringLiteral("cannot create Hyprland binds directory"));
    QLockFile lock(bindsPath_ + QStringLiteral(".lock"));
    if (!lock.tryLock(0)) return fail(QStringLiteral("Hyprland binds are already being updated"));

    QFile existing(bindsPath_);
    QByteArray old;
    if (existing.exists()) {
        if (!existing.open(QIODevice::ReadOnly)) return fail(existing.errorString());
        old = existing.read(kMaxBytes + 1);
        if (existing.error() != QFile::NoError) return fail(existing.errorString());
        if (old.size() > kMaxBytes) return fail(QStringLiteral("Hyprland binds file is too large"));
        existing.close();
    }
    const auto updated = replaceHyprlandShortcuts(old, app);
    if (!updated) return fail(QStringLiteral("invalid Hyprland global shortcut"));
    if (*updated == old) return true;
    QSaveFile file(bindsPath_);
    if (!file.open(QIODevice::WriteOnly) || file.write(*updated) != updated->size() || !file.commit()) return fail(file.errorString());
    return true;
}

void HyprlandShortcuts::dismissed(const QString& appId) {
    if (dismissed_.size() >= kMaxSessions) dismissed_.clear();
    dismissed_.insert(appId);
}

}  // namespace dms::globalshortcuts
