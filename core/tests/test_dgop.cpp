#include "dgop/low_prio_worker.hpp"
#include "dgop/proc_sampler.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <string>

namespace {

TEST(DgopProcSamplerTest, ParsesProcStatAndComputesDelta) {
    constexpr std::string_view kStat1 =
        "cpu  100 0 100 800 0 0 0 0 0 0\n"
        "cpu0 50 0 50 400 0 0 0 0 0 0\n"
        "cpu1 50 0 50 400 0 0 0 0 0 0\n"
        "intr 12345\n";

    constexpr std::string_view kStat2 =
        "cpu  150 0 150 900 0 0 0 0 0 0\n"
        "cpu0 80 0 70 450 0 0 0 0 0 0\n"
        "cpu1 70 0 80 450 0 0 0 0 0 0\n";

    auto s1 = dms::dgop::ProcSampler::parseProcStat(kStat1);
    auto s2 = dms::dgop::ProcSampler::parseProcStat(kStat2);
    ASSERT_TRUE(s1.has_value());
    ASSERT_TRUE(s2.has_value());
    EXPECT_EQ(s1->perCore.size(), 2U);

    // Aggregate delta: busy = 100, idle = 100, total = 200 -> 50%
    EXPECT_NEAR(dms::dgop::ProcSampler::computeUsagePercent(s1->aggregate, s2->aggregate), 50.0, 0.01);

    // Counter reset / non-monotonic guard must return 0.0 rather than underflowing
    EXPECT_DOUBLE_EQ(dms::dgop::ProcSampler::computeUsagePercent(s2->aggregate, s1->aggregate), 0.0);

    const std::string cursor = dms::dgop::ProcSampler::formatCursor(s1->aggregate);
    auto parsedCursor = dms::dgop::ProcSampler::parseCursor(cursor);
    ASSERT_TRUE(parsedCursor.has_value());
    EXPECT_EQ(parsedCursor->total, s1->aggregate.total);
    EXPECT_EQ(parsedCursor->idle, s1->aggregate.idle);
}

TEST(DgopProcSamplerTest, ParsesProcMeminfo) {
    constexpr std::string_view kMeminfo =
        "MemTotal:       16384000 kB\n"
        "MemFree:         2048000 kB\n"
        "MemAvailable:    8192000 kB\n"
        "SwapTotal:       4096000 kB\n"
        "SwapFree:        3072000 kB\n";

    auto mem = dms::dgop::ProcSampler::parseProcMeminfo(kMeminfo);
    ASSERT_TRUE(mem.has_value());
    EXPECT_EQ(mem->totalKb, 16384000ULL);
    EXPECT_EQ(mem->availableKb, 8192000ULL);
    EXPECT_EQ(mem->freeKb, 2048000ULL);
    EXPECT_EQ(mem->usedKb, 8192000ULL);
    EXPECT_NEAR(mem->usedPercent, 50.0, 0.01);
    EXPECT_EQ(mem->swapTotalKb, 4096000ULL);
    EXPECT_EQ(mem->swapFreeKb, 3072000ULL);
}

TEST(DgopIpcTest, ServesLiveMetaAndModulesViaLowPrioWorker) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/dgop.sock").toStdString();

    dms::ipc::IpcServer server;
    dms::dgop::LowPrioWorker worker;
    dms::dgop::ProcSampler sampler;
    sampler.registerRoutes(server.router(), worker);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    // Missing modules -> error
    client.write(R"({"id":1,"method":"dgop.meta","params":{}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto errDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(errDoc.root(), "error"), "modules is required");

    // Live CPU + memory request
    client.write(R"({"id":2,"method":"dgop.meta","params":{"modules":["cpu","memory"]}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto okDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    yyjson_val* res = yyjson_obj_get(okDoc.root(), "result");
    ASSERT_NE(res, nullptr);
    yyjson_val* cpu = yyjson_obj_get(res, "cpu");
    yyjson_val* mem = yyjson_obj_get(res, "memory");
    ASSERT_NE(cpu, nullptr);
    ASSERT_NE(mem, nullptr);
    EXPECT_GT(dms::ipc::json::getInt(cpu, "count").value_or(0), 0);
    EXPECT_GT(dms::ipc::json::getInt(mem, "total").value_or(0), 0);
}

}  // namespace
