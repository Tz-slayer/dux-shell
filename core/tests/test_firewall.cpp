#include "firewall/firewall_manager.hpp"
#include "firewall/firewall_rules.hpp"
#include "ipc/ipc_server.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <atomic>

namespace {

using namespace dms::firewall;

class FakeFirewall final : public Backend {
public:
    QString name() const override { return "firewalld"; }
    bool running() const override { return true; }
    QJsonObject state() const override {
        auto data = emptyState(name());
        data["active"] = true;
        return data;
    }
    QJsonValue execute(const QString& method, const QJsonObject&) override {
        ++calls;
        return method == "listServices" ? QJsonValue(QJsonArray{}) : success();
    }

    std::atomic<int> calls = 0;
};

TEST(FirewallRulesTest, RejectsMalformedRulesBeforeCommandConstruction) {
    for (const auto& spec : {
            RuleSpec{"port", "allow", "443-80", "tcp", {}, {}},
            RuleSpec{"port", "allow", "443", "tcp", "fe80::1%eth0", {}},
            RuleSpec{"port", "allow", "443", "tcp", "10.0.0.1/40", {}},
            RuleSpec{"port", "allow", "70000", "tcp", {}, {}},
            RuleSpec{"service", "allow", "ssh\" log", {}, {}, {}},
            RuleSpec{"service", "allow", "-ssh", {}, {}, {}},
            RuleSpec{"port", "allow", "443", "tcp", {}, "bad'name"},
        }) {
        EXPECT_FALSE(spec.validationError().isEmpty());
    }
    const RuleSpec valid{"port", "drop", "443-445", "tcp", "2001:db8::/64", "HTTPS"};
    EXPECT_TRUE(valid.validationError().isEmpty());
    EXPECT_EQ(valid.ufwArguments(), (QStringList{
        "deny", "from", "2001:db8::/64", "to", "any", "port", "443:445", "proto", "tcp", "comment", "HTTPS",
    }));
}

TEST(FirewallRulesTest, KeepsUnknownFirewalldSyntaxAndReadsUfwDefaults) {
    const QString raw = R"(rule family="ipv4" log prefix="foo" limit value="1/m" accept)";
    EXPECT_EQ(parseRichRule(raw).value("kind").toString(), "raw");
    EXPECT_EQ(parseRichRule(raw).value("raw").toString(), raw);
    EXPECT_EQ(parseUfwRules("Added user rules (see 'ufw status' for running firewall):\n"
                            "ufw allow from 10.0.0.0/8 to any port 443 proto tcp comment 'HTTPS lan'\n")
                  .first().toObject().value("name").toString(), "HTTPS lan");
    EXPECT_EQ(parseUfwDefaults("DEFAULT_INPUT_POLICY=\"DROP\"\nDEFAULT_OUTPUT_POLICY=\"ACCEPT\"\n"),
              (QJsonObject{{"incoming", "drop"}, {"outgoing", "allow"}}));
}

TEST(FirewallIpcTest, RejectsInvalidMutationAndPublishesBackendState) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    dms::ipc::IpcServer server;
    auto backend = std::make_unique<FakeFirewall>();
    auto* fake = backend.get();
    FirewallManager manager(std::move(backend), nullptr);
    manager.registerIpc(server);
    const auto sock = dir.filePath("sock");
    ASSERT_TRUE(server.listen(sock.toStdString()));
    QLocalSocket client;
    client.connectToServer(sock);
    ASSERT_TRUE(client.waitForConnected(1000));

    const auto send = [&](const QByteArray& command) {
        client.write(command);
        client.flush();
        if (!QTest::qWaitFor([&] { return client.canReadLine(); }, 1000))
            return dms::ipc::JsonDoc{};
        return dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    };

    const auto invalid = send("{\"id\":1,\"method\":\"firewall.addRule\",\"params\":{\"kind\":\"port\",\"action\":\"allow\",\"target\":\"65536\",\"proto\":\"tcp\"}}\n");
    ASSERT_TRUE(invalid.valid());
    EXPECT_TRUE(dms::ipc::json::getStr(invalid.root(), "error").has_value());
    EXPECT_EQ(fake->calls.load(), 0);

    const auto state = send("{\"id\":2,\"method\":\"firewall.getState\"}\n");
    ASSERT_TRUE(state.valid());
    auto* result = yyjson_obj_get(state.root(), "result");
    ASSERT_NE(result, nullptr);
    EXPECT_TRUE(yyjson_get_bool(yyjson_obj_get(result, "active")));
    EXPECT_EQ(dms::ipc::json::getStr(result, "backend"), "firewalld");

    const auto valid = send(R"({"id":3,"method":"firewall.addRule","params":{"zone":"public","kind":"port","action":"allow","target":"443","proto":"tcp"}})" "\n");
    ASSERT_TRUE(valid.valid());
    EXPECT_TRUE(yyjson_get_bool(yyjson_obj_get(yyjson_obj_get(valid.root(), "result"), "success")));
    EXPECT_EQ(fake->calls.load(), 1);
}

}  // namespace
