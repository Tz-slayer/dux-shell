#include "firewall/firewall_manager.hpp"
#include "firewall/firewall_rules.hpp"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QProcess>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <csignal>
#include <poll.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/prctl.h>
#endif

namespace dms::firewall {
namespace {

constexpr int idleMs = 5 * 60 * 1000;
constexpr int lifetimeMs = 30 * 60 * 1000;
constexpr int promptMs = 290000;
constexpr int commandMs = 9000;
constexpr int operationMs = 45000;
constexpr qsizetype maxRequest = 65536;
constexpr qsizetype maxResponse = 2 * 1024 * 1024;

QString readFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.read(maxResponse));
}

bool enabledByConfig() {
    const auto conf = readFile("/etc/ufw/ufw.conf");
    for (const auto& line : conf.split(u'\n')) {
        if (line.trimmed().startsWith("ENABLED=")) {
            auto value = line.trimmed().sliced(8).trimmed();
            value.remove(u'\'');
            value.remove(u'"');
            return value.compare("yes", Qt::CaseInsensitive) == 0;
        }
    }
    return false;
}

bool readOperation(const QString& method) {
    return method == "state" || method == "status" || method == "apps";
}

QString runUfw(const QStringList& arguments) {
    const auto binary = systemExecutable("ufw");
    if (binary.isEmpty())
        throw Error{"ufw is not installed"};
    QProcess process;
    process.setProgram(binary);
    process.setArguments(arguments);
    process.setInputChannelMode(QProcess::ManagedInputChannel);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment environment;
    environment.insert("PATH", "/usr/sbin:/usr/bin:/sbin:/bin");
    environment.insert("LC_ALL", "C");
    process.setProcessEnvironment(environment);
    process.start();
    if (!process.waitForStarted(3000))
        throw Error{"Could not launch ufw"};
    if (!process.waitForFinished(commandMs)) {
        process.kill();
        process.waitForFinished(1000);
        throw Error{"ufw command timed out"};
    }
    const auto output = process.read(maxResponse + 1);
    if (output.size() > maxResponse)
        throw Error{"ufw response is too large"};
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        throw Error{output.trimmed().isEmpty() ? QString("ufw command failed") : QString::fromUtf8(output.trimmed())};
    return QString::fromUtf8(output);
}

QStringList ufwApps() {
    QStringList apps;
    bool reading = false;
    for (const auto& line : runUfw({"app", "list"}).split(u'\n')) {
        if (reading && !line.trimmed().isEmpty())
            apps.append(line.trimmed());
        if (line.trimmed() == "Available applications:")
            reading = true;
    }
    return apps;
}

QStringList deleteArguments(const QString& id) {
    auto tokens = splitUfwRule(id);
    const bool route = !tokens.isEmpty() && tokens.front() == "route";
    if (route)
        tokens.removeFirst();
    if (tokens.isEmpty() || (tokens.front() != "allow" && tokens.front() != "deny" &&
            tokens.front() != "reject" && tokens.front() != "limit"))
        throw Error{"Unsupported ufw rule"};
    for (const auto& token : tokens) {
        if (token.startsWith(u'-'))
            throw Error{"Unsupported ufw rule argument"};
    }
    QStringList args{"--force"};
    if (route)
        args << "route";
    return args << "delete" << tokens;
}

bool sameMatch(const RuleSpec& first, const RuleSpec& second) {
    const auto protocol = [](const RuleSpec& spec) {
        return spec.kind == "service" || spec.protocol.isEmpty() ? QString("both") : spec.protocol;
    };
    return first.kind == second.kind && first.target == second.target && first.source == second.source
           && protocol(first) == protocol(second);
}

void editRule(const QString& method, const QJsonObject& args) {
    const QString id = args.value("id").toString();
    RuleSpec spec = RuleSpec::fromJson(args);
    if (method != "rule.delete") {
        if (const auto error = spec.validationError(); !error.isEmpty())
            throw Error{error};
        if (spec.kind == "service" && !ufwApps().contains(spec.target))
            throw Error{"Unknown ufw application"};
    }
    if (method == "rule.add") {
        runUfw(spec.ufwArguments());
        return;
    }

    const auto rules = parseUfwRules(runUfw({"show", "added"}));
    for (qsizetype index = 0; index < rules.size(); ++index) {
        const auto rule = rules.at(index).toObject();
        if (rule.value("id").toString() != id)
            continue;
        const auto remove = deleteArguments(id);
        if (method == "rule.delete") {
            runUfw(remove);
            return;
        }
        const auto old = RuleSpec::fromJson(rule);
        if (old.kind == "raw")
            throw Error{"This rule can only be removed"};
        auto replacement = spec.ufwArguments();
        if (sameMatch(old, spec)) {
            runUfw(replacement);
            return;
        }

        const auto exists = std::ranges::any_of(rules, [&spec](const auto& value) {
            return sameMatch(spec, RuleSpec::fromJson(value.toObject()));
        });
        if (exists)
            throw Error{"Another ufw rule already matches the requested traffic"};
        if (!ipv6Source(old.source) && !ipv6Source(spec.source)) {
            replacement.prepend(QString::number(index + 1));
            replacement.prepend("insert");
        }
        runUfw(replacement);
        try {
            runUfw(remove);
        } catch (const Error& error) {
            try {
                runUfw(QStringList{"--force", "delete"} << spec.ufwArguments());
            } catch (const Error& restoreError) {
                throw Error{error.message + "; could not remove the replacement: " + restoreError.message};
            }
            throw;
        }
        return;
    }
    throw Error{"No such ufw rule"};
}

QJsonValue handleHelper(const QString& method, const QJsonObject& args) {
    if (method == "ping")
        return true;
    if (method == "status")
        return runUfw({"status"}).trimmed().startsWith("Status: active");
    if (method == "state")
        return QJsonObject{
            {"active", runUfw({"status"}).trimmed().startsWith("Status: active")},
            {"rules", parseUfwRules(runUfw({"show", "added"}))},
            {"defaults", parseUfwDefaults(readFile("/etc/default/ufw"))},
        };
    if (method == "apps")
        return QJsonArray::fromStringList(ufwApps());
    if (method == "rule.add" || method == "rule.update" || method == "rule.delete") {
        editRule(method, args);
        return true;
    }
    if (method == "default.set") {
        const auto incoming = args.value("incoming").toString();
        const auto outgoing = args.value("outgoing").toString();
        if ((incoming.isEmpty() && outgoing.isEmpty()) ||
            (!incoming.isEmpty() && !validAction(incoming)) || (!outgoing.isEmpty() && !validAction(outgoing)))
            throw Error{"Invalid ufw default policy"};
        if (!incoming.isEmpty())
            runUfw({"default", ufwVerb(incoming), "incoming"});
        if (!outgoing.isEmpty())
            runUfw({"default", ufwVerb(outgoing), "outgoing"});
        return true;
    }
    throw Error{"Unknown firewall helper method"};
}

class UfwBackend final : public Backend {
public:
    ~UfwBackend() override { stopHelper(); }

    QString name() const override { return "ufw"; }

    bool authorizationValid() const override {
        return helper_ && helper_->state() == QProcess::Running;
    }

    bool running() const override {
        if (helper_ && helper_->state() == QProcess::Running) {
            try {
                return exchange("status").toBool();
            } catch (const Error&) {
                return enabledByConfig();
            }
        }
        return enabledByConfig();
    }

    QJsonObject state() const override {
        auto state = emptyState(name());
        state["active"] = enabledByConfig();
        state["locked"] = true;
        if (helper_ && helper_->state() == QProcess::Running) {
            try {
                const auto live = exchange("state").toObject();
                state["active"] = live.value("active").toBool();
                state["rules"] = live.value("rules");
                state["defaults"] = live.value("defaults");
                state["locked"] = false;
            } catch (const Error& error) {
                if (helper_)
                    state["error"] = error.message;
            }
        }
        if (state.value("active").toBool() && QNetworkInterface::interfaceFromName("docker0").isValid())
            state["warnings"] = QJsonArray{"dockerBypass"};
        return state;
    }

    QJsonValue execute(const QString& method, const QJsonObject& args) override {
        if (method == "unlock") {
            unlock();
        } else if (method == "listServices") {
            QJsonArray services;
            for (const auto& app : exchange("apps").toArray())
                services.append(QJsonObject{{"name", app}, {"ports", QJsonArray{}}});
            return services;
        } else if (method == "addRule") {
            exchange("rule.add", args);
        } else if (method == "updateRule") {
            exchange("rule.update", args);
        } else if (method == "removeRule") {
            exchange("rule.delete", args);
        } else if (method == "setDefaults") {
            exchange("default.set", args);
        } else {
            throw Error{"ufw does not use zones"};
        }
        return success();
    }

private:
    void unlock() {
        if (helper_ && helper_->state() == QProcess::Running)
            return;
        stopHelper();
        const auto pkexec = systemExecutable("pkexec");
        if (pkexec.isEmpty())
            throw Error{"pkexec is not installed"};
        const auto installed = QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
        const auto rootOwned = [](const QString& path) {
            const QFileInfo info(path);
            return info.ownerId() == 0 && (info.permissions() & (QFileDevice::WriteGroup | QFileDevice::WriteOther)) == 0;
        };
        if ((installed != "/usr/bin/dms" && installed != "/usr/local/bin/dms")
            || !rootOwned(installed) || !rootOwned("/usr") || !rootOwned("/usr/bin")
            || (installed.startsWith("/usr/local/") && (!rootOwned("/usr/local") || !rootOwned("/usr/local/bin"))))
            throw Error{"Install the trusted dms executable before unlocking ufw"};

        helper_ = std::make_unique<QProcess>();
        helper_->setStandardErrorFile(QProcess::nullDevice());
        helper_->start(pkexec, {installed, "firewall-helper"});
        if (!helper_->waitForStarted(3000)) {
            helper_.reset();
            throw Error{"Could not launch the firewall helper"};
        }
        try {
            if (!exchange("ping", {}, promptMs).toBool())
                throw Error{"The firewall helper did not respond"};
        } catch (...) {
            stopHelper();
            throw;
        }
    }

    void stopHelper() const {
        if (helper_) {
            helper_->closeWriteChannel();
            if (helper_->state() != QProcess::NotRunning && !helper_->waitForFinished(250)) {
                helper_->kill();
                helper_->waitForFinished(1000);
            }
            helper_.reset();
        }
    }

    QJsonValue exchange(const QString& method, const QJsonObject& args = {}, int timeout = operationMs) const {
        if (!helper_ || helper_->state() != QProcess::Running)
            throw Error{"Unlock the firewall first"};
        auto payload = QJsonDocument(QJsonObject{{"method", method}, {"params", args}}).toJson(QJsonDocument::Compact);
        payload += '\n';
        if (helper_->write(payload) != payload.size()) {
            stopHelper();
            throw Error{"Could not contact the firewall helper"};
        }
        QDeadlineTimer deadline(timeout);
        QByteArray response;
        while (!deadline.hasExpired() && !QThread::currentThread()->isInterruptionRequested()) {
            helper_->waitForReadyRead(static_cast<int>(std::min<qint64>(250, deadline.remainingTime())));
            response += helper_->readAllStandardOutput();
            if (response.size() > maxResponse)
                break;
            const auto newline = response.indexOf('\n');
            if (newline != -1) {
                const auto reply = QJsonDocument::fromJson(response.first(newline)).object();
                if (const auto error = reply.value("error").toString(); !error.isEmpty())
                    throw Error{error};
                if (reply.contains("result"))
                    return reply.value("result");
                break;
            }
            if (helper_->state() == QProcess::NotRunning) {
                const bool dismissed = method == "ping" && helper_->exitCode() == 126;
                stopHelper();
                throw Error{dismissed ? "Authorization dismissed" : "The firewall helper has exited", dismissed};
            }
        }
        stopHelper();
        throw Error{"The firewall helper did not respond", method == "ping" && deadline.hasExpired()};
    }

    mutable std::unique_ptr<QProcess> helper_;
};

bool writeReply(const QJsonObject& reply) {
    auto line = QJsonDocument(reply).toJson(QJsonDocument::Compact);
    line += '\n';
    if (line.size() > maxResponse)
        return false;
    return std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout) ==
        static_cast<size_t>(line.size()) && std::fflush(stdout) == 0;
}

}  // namespace

std::unique_ptr<Backend> makeUfwBackend() {
    return std::make_unique<UfwBackend>();
}

int runUfwHelper() {
    if (geteuid() != 0)
        return 1;
#ifdef __linux__
    const pid_t parent = getppid();
    // The pipe handles idle shutdown. A parent death signal also cancels an in-flight read.
    if (parent <= 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent)
        return 1;
#endif
    QDeadlineTimer idle(idleMs);
    const QDeadlineTimer lifetime(lifetimeMs);
    QByteArray pending;
    while (!idle.hasExpired() && !lifetime.hasExpired()) {
        pollfd input{STDIN_FILENO, POLLIN, 0};
        const int timeout = static_cast<int>(std::min(idle.remainingTime(), lifetime.remainingTime()));
        const int ready = poll(&input, 1, timeout);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0 || (input.revents & POLLIN) == 0)
            break;

        char buffer[4096];
        const ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
        if (count <= 0)
            break;
        pending.append(buffer, count);
        if (pending.size() > maxRequest)
            return 1;
        for (auto end = pending.indexOf('\n'); end != -1; end = pending.indexOf('\n')) {
            const auto request = QJsonDocument::fromJson(pending.first(end)).object();
            pending.remove(0, end + 1);
            const auto method = request.value("method").toString();
            QJsonObject reply;
            try {
                if (idle.hasExpired() || lifetime.hasExpired())
                    return 0;
                reply["result"] = handleHelper(method, request.value("params").toObject());
                if (!readOperation(method))
                    idle.setRemainingTime(idleMs);
            } catch (const Error& error) {
                reply["error"] = error.message;
            }
            if (!writeReply(reply))
                return 1;
        }
    }
    return 0;
}

}  // namespace dms::firewall
