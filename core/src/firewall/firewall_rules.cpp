#include "firewall/firewall_rules.hpp"

#include <QHostAddress>
#include <QRegularExpression>
#include <utility>

namespace dms::firewall {

namespace {

bool validService(const QString& service) {
    static const QRegularExpression pattern(R"(\A[A-Za-z0-9][A-Za-z0-9 _.+\-]{0,127}\z)");
    return pattern.match(service).hasMatch();
}

bool validPort(const QString& port) {
    static const QRegularExpression pattern(R"(\A([0-9]{1,5})(?:-([0-9]{1,5}))?\z)");
    const auto match = pattern.match(port);
    if (!match.hasMatch())
        return false;
    const int first = match.captured(1).toInt();
    if (first < 1 || first > 65535)
        return false;
    if (match.capturedLength(2) == 0)
        return true;
    const int last = match.captured(2).toInt();
    return last > first && last <= 65535;
}

QHostAddress sourceAddress(const QString& address) {
    if (address.size() > 64 || address.contains(u'%'))
        return {};
    static const QRegularExpression pattern(R"(\A[0-9a-fA-F.:]+(?:/[0-9]{1,3})?\z)");
    if (!pattern.match(address).hasMatch())
        return {};
    const qsizetype slash = address.indexOf(u'/');
    const QHostAddress host(slash == -1 ? address : address.first(slash));
    if (slash == -1)
        return host;
    const int limit = host.protocol() == QAbstractSocket::IPv6Protocol ? 128 : 32;
    return address.sliced(slash + 1).toInt() <= limit ? host : QHostAddress{};
}

QString actionFromUfw(const QString& verb) {
    if (verb == "deny" || verb == "DROP")
        return "drop";
    if (verb == "ACCEPT")
        return "allow";
    if (verb == "REJECT")
        return "reject";
    return verb;
}

QString withoutQuotes(const QString& value) {
    return value.startsWith(u'\'') && value.endsWith(u'\'') && value.size() > 1
        ? value.sliced(1, value.size() - 2) : value;
}

QJsonObject parseUfwRule(const QString& spec) {
    QJsonObject rule{{"id", spec}, {"kind", "raw"}, {"raw", spec}};
    QString body = spec;
    static const QRegularExpression comment(R"(\A(.*) comment '([^']*)'\z)");
    if (const auto match = comment.match(body); match.hasMatch()) {
        body = match.captured(1);
        rule["name"] = match.captured(2);
    }
    static const QRegularExpression port(R"(\A(allow|deny|reject) ([0-9]+(?::[0-9]+)?)(?:/(tcp|udp))?\z)");
    static const QRegularExpression app(R"(\A(allow|deny|reject) ('[^']+'|[A-Za-z][A-Za-z0-9_.+\-]*)\z)");
    static const QRegularExpression source(
        R"(\A(allow|deny|reject) from (\S+) to any (?:port ([0-9]+(?::[0-9]+)?)(?: proto (tcp|udp))?|app ('[^']+'|[A-Za-z][A-Za-z0-9_.+\-]*))\z)");
    const auto portMatch = port.match(body);
    const auto appMatch = app.match(body);
    const auto sourceMatch = source.match(body);
    if (!portMatch.hasMatch() && !appMatch.hasMatch() && !sourceMatch.hasMatch())
        return rule;

    if (sourceMatch.hasMatch() && sourceAddress(sourceMatch.captured(2)).isNull())
        return rule;
    const bool isService = appMatch.hasMatch() || sourceMatch.capturedLength(5) > 0;
    const auto match = portMatch.hasMatch() ? portMatch : appMatch.hasMatch() ? appMatch : sourceMatch;
    QString target = sourceMatch.hasMatch() ? sourceMatch.captured(isService ? 5 : 3) : match.captured(2);
    target = isService ? withoutQuotes(target) : target.replace(u':', u'-');
    rule.remove("raw");
    rule["kind"] = isService ? "service" : "port";
    rule["action"] = actionFromUfw(match.captured(1));
    rule["target"] = target;
    rule["proto"] = isService ? QString{} : match.captured(sourceMatch.hasMatch() ? 4 : 3);
    rule["source"] = sourceMatch.captured(2);
    return rule;
}

}  // namespace

RuleSpec RuleSpec::fromJson(const QJsonObject& params) {
    return {
        params.value("kind").toString(), params.value("action").toString(),
        params.value("target").toString(), params.value("proto").toString(),
        params.value("source").toString(), params.value("name").toString(),
    };
}

bool validAction(const QString& action) {
    return action == "allow" || action == "drop" || action == "reject";
}

QString RuleSpec::validationError() const {
    if (!validAction(action))
        return "Invalid rule action";
    if (kind == "service") {
        if (!validService(target))
            return "Invalid firewall service name";
    } else if (kind == "port") {
        if (!validPort(target))
            return "Invalid port or port range";
        if (protocol != "tcp" && protocol != "udp" && protocol != "both")
            return "Invalid firewall protocol";
        if (protocol == "both" && target.contains(u'-'))
            return "A port range requires TCP or UDP";
    } else {
        return "Invalid firewall rule kind";
    }

    if (name.toUtf8().size() > 64)
        return "Rule name is longer than 64 bytes";
    for (const QChar c : name) {
        if (c == u'\'' || c.unicode() < 32 || c.unicode() == 127)
            return "Invalid character in rule name";
    }
    if (!source.isEmpty() && sourceAddress(source).isNull())
        return "Invalid source address";
    return {};
}

bool validZone(const QString& zone) {
    static const QRegularExpression pattern(R"(\A[A-Za-z0-9_\-]{1,17}\z)");
    return pattern.match(zone).hasMatch();
}

bool managedZone(const QString& zone) {
    return zone == "docker" || zone == "nm-shared" || zone.startsWith("libvirt");
}

bool builtinZone(const QString& zone) {
    static const QStringList names{
        "block", "dmz", "drop", "external", "home", "internal", "public", "trusted", "work",
    };
    return names.contains(zone);
}

bool validInterface(const QString& iface) {
    static const QRegularExpression pattern(R"(\A[A-Za-z0-9_][A-Za-z0-9_.:\-]{0,14}\z)");
    return pattern.match(iface).hasMatch();
}

bool ipv6Source(const QString& address) {
    return sourceAddress(address).protocol() == QAbstractSocket::IPv6Protocol;
}

QStringList RuleSpec::protocols() const {
    if (kind != "port")
        return {QString{}};
    if (protocol == "both")
        return {"tcp", "udp"};
    return {protocol};
}

QString RuleSpec::richRule(const QString& proto) const {
    QStringList args{"rule"};
    if (!source.isEmpty()) {
        args << QString("family=\"%1\"").arg(ipv6Source(source) ? "ipv6" : "ipv4")
             << QString("source address=\"%1\"").arg(source);
    }
    if (kind == "service")
        args << QString("service name=\"%1\"").arg(target);
    else
        args << QString("port port=\"%1\" protocol=\"%2\"").arg(target, proto);
    args << (action == "allow" ? QString("accept") : action);
    return args.join(u' ');
}

QString ufwVerb(const QString& action) {
    return action == "drop" ? QString("deny") : action;
}

QStringList RuleSpec::ufwArguments() const {
    QStringList args{ufwVerb(action)};
    if (!source.isEmpty())
        args << "from" << source << "to" << "any";
    if (kind == "service") {
        if (!source.isEmpty())
            args << "app";
        args << target;
    } else {
        QString port = target;
        port.replace(u'-', u':');
        if (source.isEmpty()) {
            if (protocol != "both")
                port += u'/' + protocol;
            args << port;
        } else {
            args << "port" << port;
            if (protocol != "both")
                args << "proto" << protocol;
        }
    }
    if (!name.isEmpty())
        args << "comment" << name;
    return args;
}

QJsonObject emptyState(const QString& backend) {
    return {{"backend", backend}, {"installed", QJsonArray{}}, {"active", false},
            {"conflict", false}, {"locked", false}, {"zones", QJsonArray{}},
            {"rules", QJsonArray{}}, {"warnings", QJsonArray{}}};
}

QJsonObject parseRichRule(const QString& raw) {
    static const QRegularExpression pattern(
        R"RULE(\Arule(?: family="ipv[46]" source address="([^"]+)")? (?:service name="([^"]+)"|port port="([0-9]+(?:-[0-9]+)?)" protocol="(tcp|udp)") (accept|drop|reject)\z)RULE");
    const auto match = pattern.match(raw);
    const QString source = match.captured(1);
    if (!match.hasMatch() || (!source.isEmpty() && sourceAddress(source).isNull()))
        return {{"id", "raw:" + raw}, {"kind", "raw"}, {"raw", raw}};

    const bool isPort = match.capturedLength(2) == 0;
    return {{"id", "raw:" + raw}, {"kind", isPort ? "port" : "service"},
            {"target", match.captured(isPort ? 3 : 2)}, {"proto", match.captured(4)},
            {"action", match.captured(5) == "accept" ? QString("allow") : match.captured(5)},
            {"source", source}};
}

QJsonArray parseUfwRules(const QString& output) {
    QJsonArray rules;
    for (const auto& line : output.split(u'\n')) {
        const auto trimmed = line.trimmed();
        if (trimmed.startsWith("ufw "))
            rules.append(parseUfwRule(trimmed.sliced(4)));
    }
    return rules;
}

QJsonObject parseUfwDefaults(const QString& content) {
    QJsonObject defaults;
    for (const auto& line : content.split(u'\n')) {
        const auto separator = line.indexOf(u'=');
        if (separator == -1)
            continue;
        const QString key = line.first(separator).trimmed();
        QString value = line.sliced(separator + 1).trimmed();
        if (value.startsWith(u'"') && value.endsWith(u'"') && value.size() > 1)
            value = value.sliced(1, value.size() - 2);
        const QString action = actionFromUfw(withoutQuotes(value));
        if (!validAction(action))
            continue;
        if (key == "DEFAULT_INPUT_POLICY")
            defaults["incoming"] = action;
        else if (key == "DEFAULT_OUTPUT_POLICY")
            defaults["outgoing"] = action;
    }
    return defaults;
}

QStringList splitUfwRule(const QString& spec) {
    QStringList tokens;
    QString current;
    bool quoted = false;
    for (const QChar c : spec) {
        if (c == u'\'') {
            quoted = !quoted;
        } else if (c == u' ' && !quoted) {
            if (!current.isEmpty())
                tokens.append(std::exchange(current, {}));
        } else {
            if (c.unicode() < 32 || c.unicode() == 127)
                return {};
            current += c;
        }
    }
    if (quoted)
        return {};
    if (!current.isEmpty())
        tokens.append(current);
    return tokens;
}

}  // namespace dms::firewall
