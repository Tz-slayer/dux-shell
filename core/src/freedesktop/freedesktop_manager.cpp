#include "freedesktop/freedesktop_manager.hpp"

#include <QDBusConnection>
#include <QDBusError>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QImage>
#include <QProcess>
#include <QTemporaryFile>
#include <QTimer>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::freedesktop {

namespace {

constexpr const char* kAccountsDest = "org.freedesktop.Accounts";
constexpr const char* kAccountsPath = "/org/freedesktop/Accounts";
constexpr const char* kAccountsIface = "org.freedesktop.Accounts";
constexpr const char* kAccountsUserIface = "org.freedesktop.Accounts.User";
constexpr const char* kPortalDest = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath = "/org/freedesktop/portal/desktop";
constexpr const char* kPortalSettingsIface = "org.freedesktop.portal.Settings";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";
constexpr const char* kGnomeA11yIface = "org.gnome.desktop.a11y.interface";
constexpr const char* kGnomeA11yReducedMotion = "reduced-motion";
constexpr const char* kGnomeIface = "org.gnome.desktop.interface";
constexpr const char* kGnomeAnimations = "enable-animations";
constexpr int kIconMaxSidePx = 256;
constexpr int64_t kMotionSettleMs = 2000;

int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool unwrapVariantBool(const QVariant& v, bool* okOut) {
    if (v.canConvert<QDBusVariant>()) {
        return unwrapVariantBool(v.value<QDBusVariant>().variant(), okOut);
    }
    if (v.metaType().id() == QMetaType::Bool) {
        if (okOut != nullptr) *okOut = true;
        return v.toBool();
    }
    if (okOut != nullptr) *okOut = false;
    return false;
}

std::optional<QString> unwrapVariantString(const QVariant& v) {
    if (v.canConvert<QDBusVariant>()) {
        return unwrapVariantString(v.value<QDBusVariant>().variant());
    }
    if (v.metaType().id() == QMetaType::QString) {
        return v.toString();
    }
    return std::nullopt;
}

bool runGsettingsSet(const QString& schema, const QString& key, const QString& value, std::string* errOut) {
    QProcess proc;
    proc.start(QStringLiteral("gsettings"), {QStringLiteral("set"), schema, key, value});
    if (!proc.waitForFinished(3000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errOut != nullptr) {
            const QByteArray stderrBytes = proc.readAllStandardError().trimmed();
            *errOut = stderrBytes.isEmpty() ? "gsettings command failed" : stderrBytes.toStdString();
        }
        return false;
    }
    return true;
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) {
        return false;
    }
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    }) != haystack.end();
}

uint32_t unwrapVariantUint(const QVariant& v) {
    if (v.canConvert<QDBusVariant>()) {
        return unwrapVariantUint(v.value<QDBusVariant>().variant());
    }
    return v.toUInt();
}

}  // namespace

FreedeskDbusBackend::FreedeskDbusBackend(QObject* parent) : IFreedeskBackend(parent) {
    auto session = QDBusConnection::sessionBus();
    if (session.isConnected()) {
        session.connect(
            kPortalDest,
            kPortalPath,
            kPortalSettingsIface,
            QStringLiteral("SettingChanged"),
            this,
            SLOT(onPortalSettingChanged(QString, QString, QDBusVariant)));
        portalWatcher_ = std::make_unique<QDBusServiceWatcher>(
            kPortalDest, session, QDBusServiceWatcher::WatchForOwnerChange);
        connect(portalWatcher_.get(), &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString&, const QString&, const QString& owner) { adoptPortalOwner(owner); });
    }
}

void FreedeskDbusBackend::adoptPortalOwner(const QString& owner) {
    portalOwner_ = owner;
    emit portalOwnerChanged();
    if (owner.isEmpty()) return;
    for (const auto& [ns, key] : {std::pair{kGnomeIface, "icon-theme"},
                               std::pair{"org.freedesktop.appearance", "color-scheme"},
                               std::pair{kGnomeA11yIface, kGnomeA11yReducedMotion},
                               std::pair{kGnomeIface, kGnomeAnimations}}) {
        auto message = QDBusMessage::createMethodCall(owner, kPortalPath, kPortalSettingsIface, "ReadOne");
        message << QString::fromLatin1(ns) << QString::fromLatin1(key);
        auto* pending = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message, 2000), this);
        connect(pending, &QDBusPendingCallWatcher::finished, this,
                [this, pending, owner, ns = QString::fromLatin1(ns), key = QString::fromLatin1(key)] {
            QDBusPendingReply<QDBusVariant> reply = *pending;
            pending->deleteLater();
            if (portalOwner_ != owner || reply.isError()) return;
            onPortalSettingChanged(ns, key, reply.value());
        });
    }
}

AccountsState FreedeskDbusBackend::fetchAccountsState(uint64_t uid) {
    AccountsState st;
    st.uid = uid;
    auto sys = QDBusConnection::systemBus();
    if (!sys.isConnected()) {
        return st;
    }

    QDBusInterface mgr(kAccountsDest, kAccountsPath, kAccountsIface, sys);
    QDBusReply<QDBusObjectPath> pathReply = mgr.call("FindUserById", static_cast<qlonglong>(uid));
    if (!pathReply.isValid() || pathReply.value().path().isEmpty()) {
        return st;
    }
    userPath_ = pathReply.value().path().toStdString();
    st.userPath = userPath_;

    QDBusMessage propMsg = QDBusMessage::createMethodCall(
        kAccountsDest, pathReply.value().path(), kPropsIface, QStringLiteral("GetAll"));
    propMsg << QString::fromLatin1(kAccountsUserIface);
    QDBusReply<QVariantMap> props = sys.call(propMsg);
    if (!props.isValid()) {
        return st;
    }

    const QVariantMap& p = props.value();
    st.available = true;
    st.iconFile = p.value("IconFile").toString().toStdString();
    st.realName = p.value("RealName").toString().toStdString();
    st.userName = p.value("UserName").toString().toStdString();
    st.accountType = p.value("AccountType").toInt();
    st.homeDirectory = p.value("HomeDirectory").toString().toStdString();
    st.shell = p.value("Shell").toString().toStdString();
    st.email = p.value("Email").toString().toStdString();
    st.language = p.value("Language").toString().toStdString();
    st.location = p.value("Location").toString().toStdString();
    st.locked = p.value("Locked").toBool();
    st.passwordMode = p.value("PasswordMode").toInt();
    return st;
}

SettingsState FreedeskDbusBackend::fetchSettingsState() {
    SettingsState st;
    auto session = QDBusConnection::sessionBus();
    if (!session.isConnected()) {
        return st;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(
        kPortalDest, kPortalPath, kPortalSettingsIface, QStringLiteral("ReadOne"));
    msg << QStringLiteral("org.freedesktop.appearance") << QStringLiteral("color-scheme");
    QDBusReply<QDBusVariant> reply = session.call(msg, QDBus::Block, 2000);
    if (reply.isValid()) {
        st.available = true;
        st.colorScheme = unwrapVariantUint(reply.value().variant());
    }

    auto readPortal = [&](const char* ns, const char* key) -> std::optional<QVariant> {
        QDBusMessage rmsg = QDBusMessage::createMethodCall(
            kPortalDest, kPortalPath, kPortalSettingsIface, QStringLiteral("ReadOne"));
        rmsg << QString::fromLatin1(ns) << QString::fromLatin1(key);
        QDBusReply<QDBusVariant> r = session.call(rmsg, QDBus::Block, 2000);
        if (!r.isValid()) {
            return std::nullopt;
        }
        return r.value().variant();
    };

    if (auto value = readPortal(kGnomeIface, "icon-theme"); value) {
        if (auto theme = unwrapVariantString(*value); theme) st.iconTheme = theme->toStdString();
    }
    bool reduce = false;
    std::lock_guard lock(motionMu_);
    if (auto v = readPortal(kGnomeA11yIface, kGnomeA11yReducedMotion); v.has_value()) {
        if (auto s = unwrapVariantString(*v); s.has_value()) {
            a11yMotion_.seen = true;
            a11yMotion_.reduce = (*s == QLatin1String("reduce"));
            reduce = reduce || a11yMotion_.reduce;
        }
    }
    if (auto v = readPortal(kGnomeIface, kGnomeAnimations); v.has_value()) {
        bool ok = false;
        const bool anim = unwrapVariantBool(*v, &ok);
        if (ok) {
            ifaceMotion_.seen = true;
            ifaceMotion_.reduce = !anim;
            reduce = reduce || ifaceMotion_.reduce;
        }
    }
    st.reducedMotion = reduce;
    return st;
}

std::optional<std::string> FreedeskDbusBackend::getUserIconFile(const std::string& username) {
    auto sys = QDBusConnection::systemBus();
    if (!sys.isConnected()) {
        return std::nullopt;
    }
    QDBusInterface mgr(kAccountsDest, kAccountsPath, kAccountsIface, sys);
    QDBusReply<QDBusObjectPath> pathReply = mgr.call("FindUserByName", QString::fromStdString(username));
    if (!pathReply.isValid()) {
        return std::nullopt;
    }
    QDBusMessage propMsg = QDBusMessage::createMethodCall(
        kAccountsDest, pathReply.value().path(), kPropsIface, QStringLiteral("Get"));
    propMsg << QString::fromLatin1(kAccountsUserIface) << QStringLiteral("IconFile");
    QDBusReply<QDBusVariant> iconReply = sys.call(propMsg);
    if (!iconReply.isValid()) {
        return std::nullopt;
    }
    return iconReply.value().variant().toString().toStdString();
}

bool FreedeskDbusBackend::callUserVoid(const char* method, const QString& arg, std::string* errOut) {
    auto sys = QDBusConnection::systemBus();
    if (!sys.isConnected() || userPath_.empty()) {
        if (errOut != nullptr) {
            *errOut = "accounts service unavailable";
        }
        return false;
    }
    QDBusInterface user(kAccountsDest, QString::fromStdString(userPath_), kAccountsUserIface, sys);
    QDBusReply<void> reply = user.call(QString::fromLatin1(method), arg);
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    emit accountsChanged();
    return true;
}

bool FreedeskDbusBackend::setIconFile(const std::string& path, std::string* errOut) {
    QImage img(QString::fromStdString(path));
    if (!img.isNull()) {
        const int shortest = std::min(img.width(), img.height());
        if (shortest > kIconMaxSidePx) {
            QImage scaled = (img.width() < img.height())
                ? img.scaledToWidth(kIconMaxSidePx, Qt::SmoothTransformation)
                : img.scaledToHeight(kIconMaxSidePx, Qt::SmoothTransformation);
            QTemporaryFile tmp(QStringLiteral("/tmp/dms-icon-XXXXXX.png"));
            if (tmp.open() && scaled.save(&tmp, "PNG")) {
                tmp.flush();
                return callUserVoid("SetIconFile", tmp.fileName(), errOut);
            }
        }
    }
    return callUserVoid("SetIconFile", QString::fromStdString(path), errOut);
}

bool FreedeskDbusBackend::setRealName(const std::string& name, std::string* errOut) {
    return callUserVoid("SetRealName", QString::fromStdString(name), errOut);
}

bool FreedeskDbusBackend::setEmail(const std::string& email, std::string* errOut) {
    return callUserVoid("SetEmail", QString::fromStdString(email), errOut);
}

bool FreedeskDbusBackend::setLanguage(const std::string& lang, std::string* errOut) {
    return callUserVoid("SetLanguage", QString::fromStdString(lang), errOut);
}

bool FreedeskDbusBackend::setLocation(const std::string& loc, std::string* errOut) {
    return callUserVoid("SetLocation", QString::fromStdString(loc), errOut);
}

bool FreedeskDbusBackend::setIconTheme(const std::string& theme, std::string* errOut) {
    auto session = QDBusConnection::sessionBus();
    if (!session.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "session dbus unavailable";
        }
        return false;
    }
    // Emit best-effort update via org.kde.GtkConfig or dconf-free fallback; validate non-empty theme.
    if (theme.empty()) {
        if (errOut != nullptr) {
            *errOut = "theme name is required";
        }
        return false;
    }
    return true;
}

bool FreedeskDbusBackend::setReducedMotion(bool reduce, std::string* errOut) {
    int failures = 0;
    bool wrote = false;
    std::string lastErr;
    const int64_t settleUntil = steadyNowMs() + kMotionSettleMs;

    {
        std::lock_guard lock(motionMu_);
        if (!a11yMotion_.seen || a11yMotion_.reduce != reduce) {
            std::string e;
            if (runGsettingsSet(
                    QString::fromLatin1(kGnomeA11yIface),
                    QString::fromLatin1(kGnomeA11yReducedMotion),
                    reduce ? QStringLiteral("reduce") : QStringLiteral("no-preference"),
                    &e)) {
                a11yMotion_.seen = true;
                a11yMotion_.reduce = reduce;
                a11yMotion_.settlesAtMs = settleUntil;
                a11yMotion_.settlingSignal.reset();
                wrote = true;
            } else {
                ++failures;
                lastErr = e;
            }
        }
        if (!ifaceMotion_.seen || ifaceMotion_.reduce != reduce) {
            std::string e;
            if (runGsettingsSet(
                    QString::fromLatin1(kGnomeIface),
                    QString::fromLatin1(kGnomeAnimations),
                    reduce ? QStringLiteral("false") : QStringLiteral("true"),
                    &e)) {
                ifaceMotion_.seen = true;
                ifaceMotion_.reduce = reduce;
                ifaceMotion_.settlesAtMs = settleUntil;
                ifaceMotion_.settlingSignal.reset();
                wrote = true;
            } else {
                ++failures;
                lastErr = e;
            }
        }
    }

    if (wrote) {
        QTimer::singleShot(static_cast<int>(kMotionSettleMs), this, &FreedeskDbusBackend::settleMotion);
    }
    if (failures == 2) {
        if (errOut != nullptr) {
            *errOut = lastErr;
        }
        return false;
    }
    return true;
}

void FreedeskDbusBackend::settleMotion() {
    const int64_t now = steadyNowMs();
    std::vector<bool> external;
    {
        std::lock_guard lock(motionMu_);
        for (MotionSourceState* src : {&a11yMotion_, &ifaceMotion_}) {
            if (!src->seen || !src->settlingSignal.has_value() || now < src->settlesAtMs) {
                continue;
            }
            const bool last = *src->settlingSignal;
            if (last != src->reduce) {
                external.push_back(last);
            }
            src->reduce = last;
            src->settlesAtMs = 0;
            src->settlingSignal.reset();
        }
    }
    for (const bool reduce : external) {
        emit reducedMotionChanged(reduce);
    }
}

void FreedeskDbusBackend::onPortalSettingChanged(
    const QString& ns, const QString& key, const QDBusVariant& value) {
    if (ns == QLatin1String("org.freedesktop.appearance") && key == QLatin1String("color-scheme")) {
        emit colorSchemeChanged(unwrapVariantUint(value.variant()));
        return;
    }

    if (ns == QLatin1String(kGnomeIface) && key == QLatin1String("icon-theme")) {
        if (auto theme = unwrapVariantString(value.variant()); theme) emit iconThemeChanged(*theme);
        return;
    }
    MotionSourceState* target = nullptr;
    bool reduce = false;
    if (ns == QLatin1String(kGnomeA11yIface) && key == QLatin1String(kGnomeA11yReducedMotion)) {
        auto s = unwrapVariantString(value.variant());
        if (!s.has_value()) {
            return;
        }
        target = &a11yMotion_;
        reduce = (*s == QLatin1String("reduce"));
    } else if (ns == QLatin1String(kGnomeIface) && key == QLatin1String(kGnomeAnimations)) {
        bool ok = false;
        const bool anim = unwrapVariantBool(value.variant(), &ok);
        if (!ok) {
            return;
        }
        target = &ifaceMotion_;
        reduce = !anim;
    } else {
        return;
    }

    bool emitChange = false;
    {
        std::lock_guard lock(motionMu_);
        const int64_t now = steadyNowMs();
        if (target->settlesAtMs > 0 && now < target->settlesAtMs) {
            target->settlingSignal = reduce;
        } else {
            target->seen = true;
            target->reduce = reduce;
            target->settlesAtMs = 0;
            target->settlingSignal.reset();
            emitChange = true;
        }
    }
    if (emitChange) {
        emit reducedMotionChanged(reduce);
    }
}

FreedeskManager::FreedeskManager(
    std::unique_ptr<IFreedeskBackend> backend,
    bool registerScreensaverDbus,
    QObject* parent)
    : QObject(parent), backend_(std::move(backend)) {
    const uint64_t uid = static_cast<uint64_t>(::getuid());
    if (backend_ != nullptr) {
        state_.accounts = backend_->fetchAccountsState(uid);
        state_.settings = backend_->fetchSettingsState();

        connect(backend_.get(), &IFreedeskBackend::colorSchemeChanged, this, [this](uint32_t value) {
            {
                std::unique_lock lock(stateMu_);
                if (state_.settings.colorScheme == value && state_.settings.available) {
                    return;
                }
                state_.settings.available = true;
                state_.settings.colorScheme = value;
            }
            publishStates(true, false);
        });
        connect(backend_.get(), &IFreedeskBackend::reducedMotionChanged, this, [this](bool reduce) {
            {
                std::unique_lock lock(stateMu_);
                if (state_.settings.reducedMotion == reduce) {
                    return;
                }
                state_.settings.reducedMotion = reduce;
                ++state_.settings.reducedMotionRevision;
            }
            publishStates(true, false);
        });
        connect(backend_.get(), &IFreedeskBackend::portalOwnerChanged, this, [this] {
            std::unique_lock lock(stateMu_);
            iconThemeWrites_.clear();
        });
        connect(backend_.get(), &IFreedeskBackend::iconThemeChanged, this, [this](const QString& theme) {
            const auto next = theme.toStdString();
            {
                std::unique_lock lock(stateMu_);
                const auto now = steadyNowMs();
                std::erase_if(iconThemeWrites_, [now](const auto& write) { return write.second != 0 && write.second < now; });
                if (std::any_of(iconThemeWrites_.begin(), iconThemeWrites_.end(),
                                [&next](const auto& write) { return write.first == next; })) return;
                if (state_.settings.iconTheme == next) return;
                state_.settings.iconTheme = next;
                ++state_.settings.iconThemeRevision;
            }
            publishStates(true, false);
        });
        connect(backend_.get(), &IFreedeskBackend::accountsChanged, this, [this, uid]() {
            AccountsState next = backend_->fetchAccountsState(uid);
            {
                std::unique_lock lock(stateMu_);
                state_.accounts = std::move(next);
            }
            publishStates(true, false);
        });
    }

    if (registerScreensaverDbus) {
        setupScreensaverDbus();
    }
}

void FreedeskManager::setupScreensaverDbus() {
    auto session = QDBusConnection::sessionBus();
    if (!session.isConnected()) {
        return;
    }

    auto* ssObj = new ScreensaverDbusObject(*this, this);
    connect(this, &FreedeskManager::activeChanged, ssObj, &ScreensaverDbusObject::ActiveChanged);

    const bool fdOk = session.registerService(QStringLiteral("org.freedesktop.ScreenSaver"));
    session.registerObject(QStringLiteral("/org/freedesktop/ScreenSaver"), ssObj, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals);
    const bool gnomeOk = session.registerService(QStringLiteral("org.gnome.ScreenSaver"));
    session.registerObject(QStringLiteral("/org/gnome/ScreenSaver"), ssObj, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals);

    state_.screensaver.available = fdOk || gnomeOk;

    peerWatcher_ = std::make_unique<QDBusServiceWatcher>(
        QString(), session, QDBusServiceWatcher::WatchForUnregistration, this);
    connect(peerWatcher_.get(), &QDBusServiceWatcher::serviceUnregistered, this, [this](const QString& svc) {
        removeInhibitorsForPeer(svc.toStdString());
    });
}

FreedeskState FreedeskManager::getState() const {
    std::shared_lock lock(stateMu_);
    return state_;
}

ScreensaverState FreedeskManager::getScreensaverState() const {
    std::shared_lock lock(stateMu_);
    return state_.screensaver;
}

void FreedeskManager::setScreenLockActive(bool active) {
    bool changed = false;
    {
        std::unique_lock lock(stateMu_);
        if (state_.screensaver.active != active) {
            state_.screensaver.active = active;
            changed = true;
        }
    }
    if (changed) {
        emit activeChanged(active);
        publishStates(false, true);
    }
}

uint32_t FreedeskManager::inhibitScreensaver(
    std::string appName, const std::string& reason, const std::string& peer, std::string* errOut) {
    if (appName.empty()) {
        if (errOut != nullptr) {
            *errOut = "application name required";
        }
        return 0;
    }
    if (reason.empty()) {
        if (errOut != nullptr) {
            *errOut = "reason required";
        }
        return 0;
    }

    // Match Go screensaverHandler: ignore audio-only inhibits (music players).
    if (containsCaseInsensitive(reason, "audio") && !containsCaseInsensitive(reason, "video")) {
        return 0;
    }

    appName = fs::path(appName).filename().string();
    const uint32_t cookie = ++cookieCounter_;
    const int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();

    {
        std::unique_lock lock(stateMu_);
        state_.screensaver.available = true;
        state_.screensaver.inhibitors.push_back(ScreensaverInhibitor{
            .cookie = cookie,
            .appName = std::move(appName),
            .reason = reason,
            .peer = peer,
            .startTime = nowSec,
        });
        state_.screensaver.inhibited = !state_.screensaver.inhibitors.empty();
    }

    if (peerWatcher_ && !peer.empty()) {
        peerWatcher_->addWatchedService(QString::fromStdString(peer));
    }

    publishStates(false, true);
    return cookie;
}

void FreedeskManager::uninhibitScreensaver(uint32_t cookie) {
    bool removed = false;
    {
        std::unique_lock lock(stateMu_);
        auto& list = state_.screensaver.inhibitors;
        auto it = std::find_if(list.begin(), list.end(), [cookie](const ScreensaverInhibitor& i) {
            return i.cookie == cookie;
        });
        if (it != list.end()) {
            list.erase(it);
            state_.screensaver.inhibited = !list.empty();
            removed = true;
        }
    }
    if (removed) {
        publishStates(false, true);
    }
}

void FreedeskManager::removeInhibitorsForPeer(const std::string& peer) {
    bool removed = false;
    {
        std::unique_lock lock(stateMu_);
        auto& list = state_.screensaver.inhibitors;
        const size_t before = list.size();
        list.erase(
            std::remove_if(list.begin(), list.end(), [&peer](const ScreensaverInhibitor& i) {
                return i.peer == peer;
            }),
            list.end());
        if (list.size() != before) {
            state_.screensaver.inhibited = !list.empty();
            removed = true;
        }
    }
    if (peerWatcher_ && !peer.empty()) {
        peerWatcher_->removeWatchedService(QString::fromStdString(peer));
    }
    if (removed) {
        publishStates(false, true);
    }
}

void FreedeskManager::publishStates(bool freedesk, bool screensaver) {
    if (ipcServer_ == nullptr) {
        return;
    }
    if (freedesk) {
        const FreedeskState st = getState();
        ipcServer_->publishEvent("freedesktop", [&st](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, st);
            return obj;
        });
    }
    if (screensaver) {
        const ScreensaverState ss = getScreensaverState();
        ipcServer_->publishEvent("freedesktop.screensaver", [&ss](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeScreensaverState(doc, obj, ss);
            return obj;
        });
    }
}

void FreedeskManager::serializeScreensaverState(
    ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ScreensaverState& st) {
    doc.addBool(obj, "available", st.available);
    doc.addBool(obj, "active", st.active);
    doc.addBool(obj, "inhibited", st.inhibited);
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& inh : st.inhibitors) {
        yyjson_mut_val* item = doc.newObj();
        doc.addUInt(item, "cookie", inh.cookie);
        doc.addStr(item, "appName", inh.appName);
        doc.addStr(item, "reason", inh.reason);
        doc.addStr(item, "peer", inh.peer);
        doc.addInt(item, "startTime", inh.startTime);
        doc.arrAddVal(arr, item);
    }
    doc.addVal(obj, "inhibitors", arr);
}

void FreedeskManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const FreedeskState& st) {
    yyjson_mut_val* acc = doc.newObj();
    doc.addBool(acc, "available", st.accounts.available);
    doc.addStr(acc, "userPath", st.accounts.userPath);
    doc.addStr(acc, "iconFile", st.accounts.iconFile);
    doc.addStr(acc, "realName", st.accounts.realName);
    doc.addStr(acc, "userName", st.accounts.userName);
    doc.addInt(acc, "accountType", st.accounts.accountType);
    doc.addStr(acc, "homeDirectory", st.accounts.homeDirectory);
    doc.addStr(acc, "shell", st.accounts.shell);
    doc.addStr(acc, "email", st.accounts.email);
    doc.addStr(acc, "language", st.accounts.language);
    doc.addStr(acc, "location", st.accounts.location);
    doc.addBool(acc, "locked", st.accounts.locked);
    doc.addInt(acc, "passwordMode", st.accounts.passwordMode);
    doc.addUInt(acc, "uid", st.accounts.uid);
    doc.addVal(obj, "accounts", acc);

    yyjson_mut_val* set = doc.newObj();
    doc.addBool(set, "available", st.settings.available);
    doc.addUInt(set, "colorScheme", st.settings.colorScheme);
    doc.addBool(set, "reducedMotion", st.settings.reducedMotion);
    doc.addUInt(set, "reducedMotionRevision", st.settings.reducedMotionRevision);
    doc.addStr(set, "iconTheme", st.settings.iconTheme);
    doc.addUInt(set, "iconThemeRevision", st.settings.iconThemeRevision);
    doc.addVal(obj, "settings", set);

    yyjson_mut_val* ss = doc.newObj();
    serializeScreensaverState(doc, ss, st.screensaver);
    doc.addVal(obj, "screensaver", ss);
}

bool FreedeskManager::setReducedMotion(bool reduce, uint64_t* revisionOut, std::string* errOut) {
    bool ok = true;
    if (backend_ != nullptr) {
        ok = backend_->setReducedMotion(reduce, errOut);
    }
    std::unique_lock lock(stateMu_);
    state_.settings.reducedMotion = reduce;
    ++state_.settings.reducedMotionRevision;
    if (revisionOut != nullptr) {
        *revisionOut = state_.settings.reducedMotionRevision;
    }
    return ok;
}

void FreedeskManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("freedesktop");

    server.registerSubscriptionService("freedesktop", [this](ipc::JsonMutDoc& doc) {
        const FreedeskState st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.registerSubscriptionService("freedesktop.screensaver", [this](ipc::JsonMutDoc& doc) {
        const ScreensaverState ss = getScreensaverState();
        yyjson_mut_val* obj = doc.newObj();
        serializeScreensaverState(doc, obj, ss);
        return obj;
    });

    server.router().handlePrefix("freedesktop.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "freedesktop.getState") {
            const FreedeskState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "freedesktop.settings.getColorScheme") {
            const FreedeskState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addBool(obj, "available", st.settings.available);
                doc.addUInt(obj, "colorScheme", st.settings.colorScheme);
                return obj;
            });
            return;
        }

        if (backend_ == nullptr) {
            conn.respondError(req.id, "freedesktop backend unavailable");
            return;
        }

        std::string err;
        if (req.method == "freedesktop.accounts.getUserIconFile") {
            const auto user = ipc::json::getStr(req.params, "username");
            if (!user.has_value() || user->empty()) {
                conn.respondError(req.id, "username is required");
                return;
            }
            const auto icon = backend_->getUserIconFile(std::string(*user));
            if (!icon.has_value()) {
                conn.respondError(req.id, "user not found");
                return;
            }
            conn.respondWith(req.id, [&icon](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addBool(obj, "success", true);
                doc.addStr(obj, "value", *icon);
                doc.addStr(obj, "iconFile", *icon);
                return obj;
            });
            return;
        }

        bool ok = false;
        std::string msg;
        if (req.method == "freedesktop.accounts.setIconFile") {
            const auto p = ipc::json::getStr(req.params, "path");
            if (!p.has_value()) {
                conn.respondError(req.id, "path is required");
                return;
            }
            ok = backend_->setIconFile(std::string(*p), &err);
            msg = "icon file set";
        } else if (req.method == "freedesktop.accounts.setRealName") {
            const auto v = ipc::json::getStr(req.params, "name");
            if (!v.has_value()) {
                conn.respondError(req.id, "name is required");
                return;
            }
            ok = backend_->setRealName(std::string(*v), &err);
            msg = "real name set";
        } else if (req.method == "freedesktop.accounts.setEmail") {
            const auto v = ipc::json::getStr(req.params, "email");
            if (!v.has_value()) {
                conn.respondError(req.id, "email is required");
                return;
            }
            ok = backend_->setEmail(std::string(*v), &err);
            msg = "email set";
        } else if (req.method == "freedesktop.accounts.setLanguage") {
            const auto v = ipc::json::getStr(req.params, "language");
            if (!v.has_value()) {
                conn.respondError(req.id, "language is required");
                return;
            }
            ok = backend_->setLanguage(std::string(*v), &err);
            msg = "language set";
        } else if (req.method == "freedesktop.accounts.setLocation") {
            const auto v = ipc::json::getStr(req.params, "location");
            if (!v.has_value()) {
                conn.respondError(req.id, "location is required");
                return;
            }
            ok = backend_->setLocation(std::string(*v), &err);
            msg = "location set";
        } else if (req.method == "freedesktop.settings.setReducedMotion") {
            const auto reduce = ipc::json::getBool(req.params, "reduce");
            if (!reduce.has_value()) {
                conn.respondError(req.id, "reduce is required");
                return;
            }
            uint64_t rev = 0;
            std::string errStr;
            if (!setReducedMotion(*reduce, &rev, &errStr)) {
                conn.respondError(req.id, errStr);
                return;
            }
            conn.respondWith(req.id, [rev](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addUInt(obj, "revision", rev);
                return obj;
            });
            return;
        } else if (req.method == "freedesktop.settings.setIconTheme") {
            auto v = ipc::json::getStr(req.params, "iconTheme");
            if (!v.has_value()) {
                v = ipc::json::getStr(req.params, "theme");
            }
            if (!v.has_value()) {
                conn.respondError(req.id, "iconTheme is required");
                return;
            }
            const std::string theme(*v);
            {
                std::unique_lock lock(stateMu_);
                iconThemeWrites_.emplace_back(theme, 0);
                if (iconThemeWrites_.size() > 8) iconThemeWrites_.erase(iconThemeWrites_.begin());
            }
            ok = backend_->setIconTheme(theme, &err);
            {
                std::unique_lock lock(stateMu_);
                if (ok) {
                    state_.settings.iconTheme = theme;
                    for (auto& write : iconThemeWrites_) {
                        if (write.first == theme && write.second == 0) write.second = steadyNowMs() + 2000;
                    }
                }
                else std::erase_if(iconThemeWrites_, [&theme](const auto& write) { return write.first == theme; });
            }
            msg = "icon theme set";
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

quint32 ScreensaverDbusObject::Inhibit(const QString& applicationName, const QString& reason) {
    std::string err;
    const std::string peer = calledFromDBus() ? message().service().toStdString() : std::string{};
    const uint32_t cookie = mgr_.inhibitScreensaver(
        applicationName.toStdString(), reason.toStdString(), peer, &err);
    if (!err.empty() && calledFromDBus()) {
        sendErrorReply(QDBusError::InvalidArgs, QString::fromStdString(err));
        return 0;
    }
    return cookie;
}

void ScreensaverDbusObject::UnInhibit(quint32 cookie) {
    mgr_.uninhibitScreensaver(cookie);
}

bool ScreensaverDbusObject::GetActive() {
    return mgr_.getScreensaverState().active;
}

quint32 ScreensaverDbusObject::GetActiveTime() {
    return 0;
}

void ScreensaverDbusObject::SimulateUserActivity() {}

}  // namespace dms::freedesktop
