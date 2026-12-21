#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace dms::firewall {

struct RuleSpec {
    QString kind;
    QString action;
    QString target;
    QString protocol;
    QString source;
    QString name;

    static RuleSpec fromJson(const QJsonObject& params);
    [[nodiscard]] QString validationError() const;
    [[nodiscard]] QStringList protocols() const;
    [[nodiscard]] QString richRule(const QString& proto) const;
    [[nodiscard]] QStringList ufwArguments() const;
};

bool validAction(const QString& action);
bool validZone(const QString& zone);
bool managedZone(const QString& zone);
bool builtinZone(const QString& zone);
bool validInterface(const QString& iface);
bool ipv6Source(const QString& address);
QString ufwVerb(const QString& action);
QJsonObject emptyState(const QString& backend);
QJsonObject parseRichRule(const QString& raw);
QJsonArray parseUfwRules(const QString& output);
QJsonObject parseUfwDefaults(const QString& content);
QStringList splitUfwRule(const QString& spec);

}  // namespace dms::firewall
