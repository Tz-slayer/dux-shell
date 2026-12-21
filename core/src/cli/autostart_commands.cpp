#include "cli/autostart_commands.hpp"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <cerrno>
#include <utility>
#include <fcntl.h>
#include <optional>
#include <ostream>
#include <sys/stat.h>
#include <unistd.h>

namespace dms::cli {
namespace {

constexpr auto target = "xdg-desktop-autostart.target";
constexpr qsizetype maxEntrySize = 64 * 1024;

struct ProcessResult {
    bool ok = false;
    bool timeout = false;
    QByteArray output;
    QByteArray error;
};

ProcessResult runProcess(const QString& program, const QStringList& args, int timeoutMs) {
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    process.setProcessEnvironment(env);
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(program, args);
    if (!process.waitForFinished(timeoutMs)) {
        const bool timeout = process.error() == QProcess::Timedout;
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(500);
        }
        return {.ok = false, .timeout = timeout, .output = {}, .error = process.errorString().toUtf8()};
    }
    return {.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
            .timeout = false, .output = process.readAllStandardOutput(), .error = process.readAllStandardError()};
}

ProcessResult systemctl(const QStringList& args, int timeoutMs = 2000) {
    return runProcess(QStringLiteral("systemctl"), QStringList{QStringLiteral("--user")} + args, timeoutMs);
}

QString configHome() {
    const auto configured = qEnvironmentVariable("XDG_CONFIG_HOME");
    return QDir::isAbsolutePath(configured) ? configured : QDir::home().filePath(QStringLiteral(".config"));
}

struct Session {
    QString unit;
    QByteArray instance;
};

Session currentSession() {
    for (const auto& [variable, unit] : {
             std::pair{"HYPRLAND_INSTANCE_SIGNATURE", "hyprland-session.target"},
             std::pair{"NIRI_SOCKET", "niri.service"},
             std::pair{"MANGO_INSTANCE_SIGNATURE", "mango-session.target"}}) {
        if (const auto instance = qgetenv(variable); !instance.isEmpty()) {
            return {QString::fromLatin1(unit), instance};
        }
    }
    return {};
}

using Properties = QHash<QByteArray, QByteArray>;

Properties readProperties(const QByteArray& output) {
    Properties props;
    for (const auto& line : output.split('\n')) {
        const auto eq = line.indexOf('=');
        if (eq > 0) props.insert(line.left(eq), line.mid(eq + 1));
    }
    return props;
}

bool wantsAutostart(const QString& unit, const Properties& properties) {
    const QFileInfo link(QDir(configHome()).filePath(QStringLiteral("systemd/user/%1.wants/%2").arg(unit, target)));
    return properties.value("Wants").simplified().split(' ').contains(target) || link.exists() || link.isSymbolicLink();
}

bool active(const QByteArray& state) {
    return state == "active" || state == "activating" || state == "reloading" || state == "refreshing";
}

struct Status {
    QString controller = QStringLiteral("none");
    QString via;
    bool nextLogin = false;
    bool systemd = false;
    bool unknown = false;
    bool pending = false;
};

Status probe(const QString& unit) {
    if (!QFileInfo::exists(QStringLiteral("/run/systemd/system")) ||
        QStandardPaths::findExecutable(QStringLiteral("systemctl")).isEmpty()) {
        return {.controller = unit.isEmpty() ? QStringLiteral("none") : QStringLiteral("dms"), .via = {}};
    }

    const auto uwsm = systemctl({"list-units", "--plain", "--no-legend", "--state=active,activating", "wayland-wm@*.service"});
    if (uwsm.ok && !uwsm.output.trimmed().isEmpty()) {
        return {.controller = QStringLiteral("systemd"), .via = QStringLiteral("uwsm"), .systemd = true};
    }
    const auto jobs = systemctl({"list-jobs", "--plain", "--no-legend"});
    QStringList queried{"show", "-p", "Id,LoadState,ActiveState,Wants", QString::fromLatin1(target)};
    if (!unit.isEmpty()) queried.append(unit);
    const auto show = systemctl(queried);
    if (uwsm.timeout || jobs.timeout || show.timeout || (!show.ok && (uwsm.ok || jobs.ok))) {
        return {.via = {}, .systemd = true, .unknown = true, .pending = true};
    }
    if (!show.ok) {
        return {.controller = unit.isEmpty() ? QStringLiteral("none") : QStringLiteral("dms"), .via = {}};
    }

    QHash<QByteArray, Properties> units;
    for (const auto& block : QString::fromUtf8(show.output).split(QStringLiteral("\n\n"), Qt::SkipEmptyParts)) {
        const auto properties = readProperties(block.toUtf8());
        units.insert(properties.value("Id"), properties);
    }
    QSet<QByteArray> queued;
    for (const auto& line : jobs.output.split('\n')) {
        const auto fields = line.simplified().split(' ');
        if (fields.size() >= 3 && fields[2] != "stop") queued.insert(fields[1]);
    }
    const auto session = units.value(unit.toUtf8());
    const bool wants = !unit.isEmpty() && wantsAutostart(unit, session);
    const bool unknown = !jobs.ok || !uwsm.ok;
    if (active(units.value(target).value("ActiveState")) || queued.contains(target)) {
        return {.controller = QStringLiteral("systemd"), .via = wants ? unit : QString{}, .systemd = true};
    }
    if (unit.isEmpty()) return {.via = {}, .systemd = true, .unknown = unknown, .pending = unknown};
    if (active(session.value("ActiveState")) || queued.contains(unit.toUtf8())) {
        if (wants) return {.controller = QStringLiteral("systemd"), .via = unit, .nextLogin = true, .systemd = true};
        return {.controller = QStringLiteral("systemd-needs-fix"), .via = unit, .systemd = true};
    }
    if (unknown) return {.via = {}, .systemd = true, .unknown = true, .pending = true};
    return {.controller = QStringLiteral("dms"), .via = {}, .systemd = true,
            .pending = wants && session.value("LoadState") == "loaded"};
}

bool claim(const Session& session) {
    const auto runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (session.instance.isEmpty() || !QDir::isAbsolutePath(runtime)) return false;
    auto status = probe(session.unit);
    if (status.pending) {
        QThread::msleep(2000);
        status = probe(session.unit);
    }
    if (status.controller != QStringLiteral("dms")) return false;

    QFile boot(QStringLiteral("/proc/sys/kernel/random/boot_id"));
    if (!boot.open(QIODevice::ReadOnly)) return false;
    const auto bootId = boot.read(128).trimmed();
    if (bootId.isEmpty()) return false;
    const QByteArray path = QFile::encodeName(QDir(runtime).filePath(QStringLiteral("dms")));
    if (::mkdir(path.constData(), 0700) != 0 && errno != EEXIST) return false;
    const int directory = ::open(path.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory < 0) return false;
    struct stat info {};
    bool claimed = false;
    if (::fstat(directory, &info) == 0 && info.st_uid == ::geteuid() && (info.st_mode & 0077) == 0) {
        const auto key = QCryptographicHash::hash(bootId + '\0' + session.instance, QCryptographicHash::Sha256).toHex();
        const auto marker = QByteArrayLiteral("autostart-") + key.left(16);
        const int fd = ::openat(directory, marker.constData(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        if (fd >= 0) claimed = ::close(fd) == 0;
    }
    ::close(directory);
    return claimed;
}

using DesktopKeys = QHash<QByteArray, QList<QByteArray>>;

std::optional<DesktopKeys> readDesktopFile(const QString& path) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return std::nullopt;
    QFile file;
    struct stat info {};
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size > maxEntrySize ||
        !file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return std::nullopt;
    }
    const auto bytes = file.read(maxEntrySize + 1);
    if (bytes.size() > maxEntrySize || bytes.contains('\0')) return std::nullopt;
    DesktopKeys keys;
    bool inEntry = false;
    for (const auto& raw : bytes.split('\n')) {
        const auto line = raw.trimmed();
        if (line.startsWith('[')) {
            inEntry = line == "[Desktop Entry]";
            continue;
        }
        const auto eq = line.indexOf('=');
        if (inEntry && eq > 0 && !line.startsWith('#')) keys[line.left(eq).trimmed()].append(line.mid(eq + 1).trimmed());
    }
    return keys;
}

std::optional<QString> unescape(QStringView value) {
    QString decoded;
    constexpr char escapes[] = "sntr\\";
    constexpr char values[] = " \n\t\r\\";
    for (qsizetype i = 0; i < value.size(); ++i) {
        const QChar c = value[i];
        if (c != u'\\') {
            decoded.append(c);
            continue;
        }
        if (++i == value.size()) return std::nullopt;
        const int offset = QByteArrayView(escapes).indexOf(value[i].toLatin1());
        if (offset < 0) return std::nullopt;
        decoded.append(QLatin1Char(values[offset]));
    }
    return decoded;
}

std::optional<bool> flag(const DesktopKeys& keys, const QByteArray& name) {
    bool enabled = false;
    for (const auto& item : keys.value(name)) {
        const auto value = item.toLower();
        static const QSet<QByteArray> on{"1", "yes", "y", "true", "t", "on"};
        static const QSet<QByteArray> off{"0", "no", "n", "false", "f", "off"};
        if (!on.contains(value) && !off.contains(value)) return std::nullopt;
        enabled = on.contains(value);
    }
    return enabled;
}

QStringList splitExec(QStringView exec) {
    QStringList args;
    QString word;
    QChar quote;
    bool started = false;
    for (qsizetype i = 0; i < exec.size(); ++i) {
        const auto c = exec[i];
        if (c == u'\\' && i + 1 < exec.size()) {
            word.append(exec[++i]);
            started = true;
        } else if (!quote.isNull()) {
            if (c == quote) quote = {};
            else word.append(c);
        } else if (c == u'\'' || c == u'"') {
            quote = c;
            started = true;
        } else if (c.isSpace()) {
            if (started) args.append(std::exchange(word, {}));
            started = false;
        } else {
            word.append(c);
            started = true;
        }
    }
    if (started) args.append(word);
    return args;
}

bool executable(const QString& name) {
    if (name.isEmpty()) return false;
    if (QDir::isAbsolutePath(name)) {
        const QFileInfo file(name);
        return file.isFile() && file.isExecutable();
    }
    return !name.contains(u'/') && !QStandardPaths::findExecutable(name).isEmpty();
}

bool condition(const QString& checker, const QString& expression, const QDeadlineTimer& deadline) {
    if (expression.isEmpty()) return true;
    const auto executablePath = QStandardPaths::findExecutable(checker);
    if (executablePath.isEmpty()) return true;
    const auto remaining = deadline.remainingTime();
    return remaining > 0 && runProcess(executablePath, {"--condition", expression}, std::min<qint64>(remaining, 5000)).ok;
}

QJsonObject selectEntry(const QString& path, const QString& id, const QStringList& desktops,
                        const QDeadlineTimer& deadline) {
    const auto keys = readDesktopFile(path);
    if (!keys || flag(*keys, "Hidden") != false || flag(*keys, "X-systemd-skip") != false) return {};
    QHash<QByteArray, QString> strings;
    for (const auto* name : {"Type", "Name", "Exec", "TryExec", "Path", "AutostartCondition", "X-KDE-autostart-condition",
                             "X-GNOME-Autostart-Phase"}) {
        if (!keys->contains(name)) continue;
        const auto decoded = unescape(QString::fromUtf8(keys->value(name).value(0)));
        if (!decoded) return {};
        strings.insert(name, *decoded);
    }
    if (strings.value("Type") != QStringLiteral("Application")) return {};
    const auto matchesDesktop = [&](const QByteArray& name) {
        const auto list = QString::fromUtf8(keys->value(name).value(0)).split(u';', Qt::SkipEmptyParts);
        return std::ranges::any_of(list, [&](const QString& item) { return desktops.contains(item); });
    };
    if ((!keys->value("OnlyShowIn").value(0).isEmpty() && !matchesDesktop("OnlyShowIn")) || matchesDesktop("NotShowIn") ||
        (strings.contains("X-GNOME-Autostart-Phase") && desktops.contains(QStringLiteral("GNOME")))) return {};
    const auto tryExec = strings.value("TryExec");
    if (!tryExec.isEmpty() && !executable(tryExec)) return {};
    const auto args = splitExec(strings.value("Exec"));
    if (args.isEmpty() || !executable(args.first())) return {};
    if (!condition(QStringLiteral("gnome-systemd-autostart-condition"), strings.value("AutostartCondition"), deadline) ||
        !condition(QStringLiteral("kde-systemd-start-condition"), strings.value("X-KDE-autostart-condition"), deadline)) return {};

    QJsonArray argv{args.first()};
    for (auto word : args.sliced(1)) {
        if (word.size() == 2 && word[0] == u'%' && QStringView(u"fFuUdDnNickvm").contains(word[1])) continue;
        word.replace(QStringLiteral("%%"), QStringLiteral("%"));
        if (word == QStringLiteral("~") || word.startsWith(QStringLiteral("~/"))) word.replace(0, 1, QDir::homePath());
        argv.append(word);
    }
    return {{"id", id}, {"name", strings.value("Name")}, {"workingDirectory", strings.value("Path")}, {"command", argv}};
}

QJsonArray listEntries() {
    QMap<QString, QJsonObject> selected;
    QStringList roots{configHome()};
    roots.append(qEnvironmentVariable("XDG_CONFIG_DIRS", QStringLiteral("/etc/xdg")).split(u':', Qt::SkipEmptyParts));
    const auto desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(u':', Qt::SkipEmptyParts);
    QDeadlineTimer deadline(10000);
    for (const auto& root : roots) {
        if (!QDir::isAbsolutePath(root)) continue;
        const QDir dir(QDir(root).filePath(QStringLiteral("autostart")));
        for (const auto& name : dir.entryList({}, QDir::Files | QDir::System, QDir::Name)) {
            if (name.startsWith(u'.') || !name.endsWith(QStringLiteral(".desktop"), Qt::CaseInsensitive)) continue;
            const auto id = name.endsWith(QStringLiteral(".desktop")) ? name.chopped(8) : name;
            if (!selected.contains(id)) selected.insert(id, selectEntry(dir.filePath(name), id, desktops, deadline));
        }
    }
    QJsonArray entries;
    for (const auto& entry : selected) {
        if (!entry.isEmpty()) entries.append(entry);
    }
    return entries;
}

}  // namespace

int runAutostartCommand(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    const std::string_view sub = args.size() > 1 ? args[1] : "status";
    bool json = false;
    bool claimOnly = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json" && sub != "fix") json = true;
        else if (args[i] == "--claim" && sub == "entries") claimOnly = true;
        else {
            err << "Unknown autostart argument: " << args[i] << '\n';
            return 2;
        }
    }
    const auto session = currentSession();
    if (sub == "entries") {
        const auto entries = !claimOnly || claim(session) ? listEntries() : QJsonArray{};
        if (json) out << QJsonDocument(entries).toJson(QJsonDocument::Compact).constData() << '\n';
        else for (const auto& entry : entries) {
            const auto object = entry.toObject();
            out << object.value("id").toString().toStdString() << '\t'
                << object.value("name").toString().toStdString() << '\n';
        }
        return 0;
    }
    if (sub != "status" && sub != "fix") {
        err << "Usage: dms autostart <status|fix|entries>\n";
        return 2;
    }
    const auto state = probe(session.unit);
    if (sub == "status") {
        if (json) {
            const QJsonObject result{{"controller", state.controller}, {"via", state.via},
                                     {"nextLogin", state.nextLogin}, {"systemd", state.systemd}, {"unknown", state.unknown}};
            out << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
        } else {
            out << state.controller.toStdString();
            if (!state.via.isEmpty()) out << " (" << state.via.toStdString() << ')';
            out << '\n';
        }
        return 0;
    }
    if (state.controller == QStringLiteral("systemd")) {
        out << "Systemd already starts autostart entries\n";
        return 0;
    }
    if (state.controller != QStringLiteral("systemd-needs-fix") || session.unit.isEmpty()) {
        out << "Error: No active systemd session unit available for autostart setup\n";
        return 1;
    }
    const auto properties = systemctl({"show", "-p", "Wants,Before", session.unit});
    if (!properties.ok) {
        out << "Error: " << properties.error.trimmed().constData() << '\n';
        return 1;
    }
    const auto props = readProperties(properties.output);
    if (session.unit.endsWith(QStringLiteral(".target")) &&
        props.value("Before").simplified().split(' ').contains("graphical-session.target")) {
        out << "Error: Session target ordering would create a cycle\n";
        return 1;
    }
    if (!wantsAutostart(session.unit, props)) {
        const auto result = systemctl({"add-wants", session.unit, QString::fromLatin1(target)}, 60000);
        if (!result.ok) {
            out << "Error: " << result.error.trimmed().constData() << '\n';
            return 1;
        }
    }
    out << "Autostart entries will run from the next login\n";
    return 0;
}

}  // namespace dms::cli
