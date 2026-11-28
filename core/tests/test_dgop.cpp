#include "dgop/low_prio_worker.hpp"
#include "dgop/proc_sampler.hpp"
#include "dgop/process_collector.hpp"
#include "dgop/sysmon_helper.hpp"
#include "dgop/system_monitors.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QFile>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

void writeTextFile(const fs::path& p, std::string_view content) {
    fs::create_directories(p.parent_path());
    std::ofstream os(p, std::ios::binary | std::ios::trunc);
    os.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void writeBytesFile(const fs::path& p, const std::vector<uint8_t>& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream os(p, std::ios::binary | std::ios::trunc);
    os.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

std::vector<uint8_t> buildSmbiosType16(uint16_t slotCount) {
    std::vector<uint8_t> buf(0x11, 0);
    buf[0] = 16;   // Type 16: Physical Memory Array
    buf[1] = 0x11; // Header length
    buf[13] = static_cast<uint8_t>(slotCount & 0xff);
    buf[14] = static_cast<uint8_t>((slotCount >> 8) & 0xff);
    return buf;
}

std::vector<uint8_t> buildSmbiosType17(
    uint16_t sizeFieldMb,
    uint8_t formFactor,
    uint8_t memType,
    uint16_t speedMt,
    uint16_t confSpeedMt,
    std::string_view locator) {
    // 0x28 header length covers configured_speed at offset 0x20.
    std::vector<uint8_t> buf(0x28, 0);
    buf[0] = 17;
    buf[1] = 0x28;
    buf[0x0c] = static_cast<uint8_t>(sizeFieldMb & 0xff);
    buf[0x0d] = static_cast<uint8_t>((sizeFieldMb >> 8) & 0xff);
    buf[0x0e] = formFactor;
    buf[0x10] = 1;  // string 1 = locator
    buf[0x12] = memType;
    buf[0x15] = static_cast<uint8_t>(speedMt & 0xff);
    buf[0x16] = static_cast<uint8_t>((speedMt >> 8) & 0xff);
    buf[0x20] = static_cast<uint8_t>(confSpeedMt & 0xff);
    buf[0x21] = static_cast<uint8_t>((confSpeedMt >> 8) & 0xff);
    buf.insert(buf.end(), locator.begin(), locator.end());
    buf.push_back(0);
    buf.push_back(0);
    return buf;
}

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

    EXPECT_NEAR(dms::dgop::ProcSampler::computeUsagePercent(s1->aggregate, s2->aggregate), 50.0, 0.01);
    EXPECT_DOUBLE_EQ(dms::dgop::ProcSampler::computeUsagePercent(s2->aggregate, s1->aggregate), 0.0);

    const std::string cursor = dms::dgop::ProcSampler::formatCursor(s1->aggregate);
    auto parsedCursor = dms::dgop::ProcSampler::parseCursor(cursor);
    ASSERT_TRUE(parsedCursor.has_value());
    EXPECT_EQ(parsedCursor->total, s1->aggregate.total);
    EXPECT_EQ(parsedCursor->idle, s1->aggregate.idle);

    const std::string fullCursor = dms::dgop::ProcSampler::formatFullCursor(*s1);
    auto parsedFull = dms::dgop::ProcSampler::parseFullCursor(fullCursor);
    ASSERT_TRUE(parsedFull.has_value());
    ASSERT_EQ(parsedFull->perCore.size(), 2U);
    EXPECT_NEAR(dms::dgop::ProcSampler::computeUsagePercent(parsedFull->perCore[0], s2->perCore[0]), 50.0, 0.01);
}

TEST(DgopProcSamplerTest, ExplicitCpuCursorIsStateless) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path root = dir.path().toStdString();
    const fs::path proc = root / "proc";
    const fs::path sys = root / "sys";

    writeTextFile(proc / "stat", "cpu  100 0 100 800 0 0 0 0 0 0\ncpu0 50 0 50 400 0 0 0 0 0 0\n");
    dms::dgop::ProcSampler sampler(proc.string(), sys.string());

    // Internal baseline at t=0.
    auto base = sampler.sampleCpu();
    EXPECT_DOUBLE_EQ(base.usage, 0.0);
    ASSERT_FALSE(base.cursor.empty());

    // Advance stat to 50% busy, then poll with an explicit 25%-offset cursor.
    writeTextFile(proc / "stat", "cpu  150 0 150 900 0 0 0 0 0 0\ncpu0 80 0 70 450 0 0 0 0 0 0\n");
    auto externalSnap = dms::dgop::ProcSampler::parseProcStat(
        "cpu  125 0 125 850 0 0 0 0 0 0\ncpu0 65 0 60 425 0 0 0 0 0 0\n");
    ASSERT_TRUE(externalSnap.has_value());
    auto polled = sampler.sampleCpu(dms::dgop::ProcSampler::formatFullCursor(*externalSnap));
    EXPECT_NEAR(polled.usage, 50.0, 0.5);

    // Internal baseline (empty cursor) must still diff against base (not overwritten by external call).
    auto nextInternal = sampler.sampleCpu();
    EXPECT_NEAR(nextInternal.usage, 50.0, 0.01);
    ASSERT_EQ(nextInternal.coreUsage.size(), 1U);
    EXPECT_NEAR(nextInternal.coreUsage[0], 50.0, 0.01);
}

TEST(DgopProcSamplerTest, ParsesProcMeminfo) {
    constexpr std::string_view kMeminfo =
        "MemTotal:       16384000 kB\n"
        "MemFree:         2048000 kB\n"
        "MemAvailable:    8192000 kB\n"
        "Buffers:          128000 kB\n"
        "Cached:           512000 kB\n"
        "SReclaimable:      64000 kB\n"
        "Shmem:             32000 kB\n"
        "Committed_AS:    4096000 kB\n"
        "CommitLimit:    12288000 kB\n"
        "SwapTotal:       4096000 kB\n"
        "SwapFree:        3072000 kB\n";

    auto mem = dms::dgop::ProcSampler::parseProcMeminfo(kMeminfo);
    ASSERT_TRUE(mem.has_value());
    EXPECT_EQ(mem->totalKb, 16384000ULL);
    EXPECT_EQ(mem->availableKb, 8192000ULL);
    EXPECT_EQ(mem->freeKb, 2048000ULL);
    EXPECT_EQ(mem->usedKb, 8192000ULL);
    EXPECT_NEAR(mem->usedPercent, 50.0, 0.01);
    EXPECT_EQ(mem->cachedKb, 576000ULL);
    EXPECT_EQ(mem->buffersKb, 128000ULL);
    EXPECT_EQ(mem->sharedKb, 32000ULL);
    EXPECT_EQ(mem->committedKb, 4096000ULL);
    EXPECT_EQ(mem->commitLimitKb, 12288000ULL);
    EXPECT_EQ(mem->swapTotalKb, 4096000ULL);
    EXPECT_EQ(mem->swapFreeKb, 3072000ULL);
}

TEST(DgopLowPrioWorkerTest, RunSyncDoesNotDeadlockAfterStop) {
    dms::dgop::LowPrioWorker worker;
    EXPECT_EQ(worker.runSync([]() { return 42; }), 42);
    worker.stop();
    // Must return immediately with default-constructed value rather than blocking forever.
    EXPECT_EQ(worker.runSync([]() { return 99; }), 0);
}

TEST(DgopSystemMonitorsTest, ParsesDmiMemoryAndHwmonSensorsAndGpus) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path root = dir.path().toStdString();
    const fs::path proc = root / "proc";
    const fs::path sys = root / "sys";

    // SMBIOS Type 16 (2 slots) + one populated 16GB DDR5 SODIMM + one unpopulated slot (size=0).
    const fs::path dmiRoot = sys / "firmware/dmi/entries";
    writeBytesFile(dmiRoot / "16-0/raw", buildSmbiosType16(2));
    writeBytesFile(dmiRoot / "17-0/raw", buildSmbiosType17(16384, 0x0d, 0x22, 5600, 4800, "DIMM A"));
    writeBytesFile(dmiRoot / "17-1/raw", buildSmbiosType17(0, 0x0d, 0x22, 0, 0, "DIMM B"));

    auto mods = dms::dgop::SystemMonitors::parseDmiMemoryTables(dmiRoot.string());
    EXPECT_EQ(mods.slotCount, 2);
    ASSERT_EQ(mods.modules.size(), 1U);
    EXPECT_EQ(mods.modules[0].sizeKb, 16384ULL * 1024ULL);
    EXPECT_EQ(mods.modules[0].type, "DDR5");
    EXPECT_EQ(mods.modules[0].formFactor, "SODIMM");
    EXPECT_EQ(mods.modules[0].speedMt, 5600);
    EXPECT_EQ(mods.modules[0].configuredSpeedMt, 4800);
    EXPECT_EQ(mods.modules[0].locator, "DIMM A");

    // Sensors
    const fs::path hwmon0 = sys / "class/hwmon/hwmon0";
    writeTextFile(hwmon0 / "name", "k10temp\n");
    writeTextFile(hwmon0 / "temp1_label", "Tctl\n");
    writeTextFile(hwmon0 / "temp1_input", "52500\n");
    writeTextFile(hwmon0 / "temp1_max", "90000\n");
    writeTextFile(hwmon0 / "fan1_label", "CPU Fan\n");
    writeTextFile(hwmon0 / "fan1_input", "1450\n");
    writeTextFile(hwmon0 / "power1_average", "18500000\n");

    dms::dgop::SystemMonitors mons(proc.string(), sys.string());
    const auto sensors = mons.sampleSensors();
    ASSERT_EQ(sensors.size(), 3U);
    // Files are sorted lexicographically: fan1_input, power1_average, temp1_input.
    EXPECT_EQ(sensors[0].kind, "fan");
    EXPECT_NEAR(sensors[0].value, 1450.0, 0.01);
    EXPECT_EQ(sensors[1].kind, "power");
    EXPECT_NEAR(sensors[1].value, 18.5, 0.01);
    EXPECT_EQ(sensors[2].kind, "temperature");
    EXPECT_NEAR(sensors[2].value, 52.5, 0.01);

    // GPU in KB + suspended filter
    const fs::path card0Dev = sys / "class/drm/card0/device";
    writeTextFile(card0Dev / "vendor", "0x1002\n");
    writeTextFile(card0Dev / "device", "0x744c\n");
    writeTextFile(card0Dev / "uevent", "DRIVER=amdgpu\nPCI_SLOT_NAME=0000:03:00.0\n");
    writeTextFile(card0Dev / "power/runtime_status", "active\n");
    writeTextFile(card0Dev / "gpu_busy_percent", "37\n");
    writeTextFile(card0Dev / "mem_info_vram_used", std::to_string(256ULL * 1024 * 1024) + "\n");
    writeTextFile(card0Dev / "mem_info_vram_total", std::to_string(8192ULL * 1024 * 1024) + "\n");
    writeTextFile(card0Dev / "hwmon/hwmon1/name", "amdgpu\n");
    writeTextFile(card0Dev / "hwmon/hwmon1/temp1_input", "49000\n");
    writeTextFile(card0Dev / "hwmon/hwmon1/temp2_label", "junction\n");
    writeTextFile(card0Dev / "hwmon/hwmon1/temp2_input", "61000\n");

    const fs::path card1Dev = sys / "class/drm/card1/device";
    writeTextFile(card1Dev / "vendor", "0x8086\n");
    writeTextFile(card1Dev / "device", "0xa7a0\n");
    writeTextFile(card1Dev / "uevent", "DRIVER=i915\nPCI_SLOT_NAME=0000:00:02.0\n");
    writeTextFile(card1Dev / "power/runtime_status", "suspended\n");

    const auto gpus = mons.sampleGpus({"1002:744c", "8086:a7a0"}, nullptr);
    ASSERT_EQ(gpus.size(), 2U);
    EXPECT_EQ(gpus[0].pciId, "1002:744c");
    EXPECT_EQ(gpus[0].busId, "0000:03:00.0");
    EXPECT_EQ(gpus[0].state, "active");
    ASSERT_TRUE(gpus[0].memoryUsed.has_value());
    ASSERT_TRUE(gpus[0].memoryTotal.has_value());
    EXPECT_EQ(*gpus[0].memoryUsed, 262144ULL);    // 256 MB in KB
    EXPECT_EQ(*gpus[0].memoryTotal, 8388608ULL);  // 8192 MB in KB
    EXPECT_NEAR(gpus[0].temperature.value_or(0.0), 49.0, 0.01);
    EXPECT_NEAR(gpus[0].hotspot.value_or(0.0), 61.0, 0.01);
    EXPECT_EQ(gpus[1].state, "suspended");
    EXPECT_FALSE(gpus[1].usage.has_value());
}

TEST(DgopProcessCollectorTest, MergesChildrenNoCpuIsolationAndFullDetail) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path proc = fs::path(dir.path().toStdString()) / "proc";
    writeTextFile(proc / "stat", "cpu  100 0 100 800 0 0 0 0 0 0\nbtime 1700000000\n");

    // Root PID 200 (parent 1), executable /usr/bin/app, long > 4KB cmdline.
    std::string longArg(4500, 'x');
    std::string cmdline200 = std::string("/usr/bin/app") + '\0' + "--flag=" + longArg + '\0';
    writeTextFile(proc / "200/cmdline", cmdline200);
    writeTextFile(proc / "200/comm", "app\n");
    writeTextFile(proc / "200/stat", "200 (app) S 1 200 200 0 -1 4194304 10 0 0 0 100 50 0 0 20 0 2 0 1000 10485760 2500 0\n");
    writeTextFile(proc / "200/status",
                  "Uid:\t1000\t1000\t1000\t1000\nGid:\t1000\t1000\t1000\t1000\n"
                  "VmRSS:\t   10000 kB\nRssAnon:\t    6000 kB\nRssFile:\t    3000 kB\nRssShmem:\t    1000 kB\n"
                  "VmHWM:\t   12000 kB\nVmSize:\t  100000 kB\nVmSwap:\t     512 kB\n"
                  "Cpus_allowed_list:\t0-3\nvoluntary_ctxt_switches:\t42\ninvoluntary_ctxt_switches:\t7\n"
                  "CapEff:\t0000000000000000\n");
    writeTextFile(proc / "200/io", "read_bytes: 4096\nwrite_bytes: 8192\n");
    writeTextFile(proc / "200/oom_score", "12\n");
    writeTextFile(proc / "200/oom_score_adj", "-100\n");
    writeTextFile(proc / "200/cgroup", "0::/user.slice/user-1000.slice/session-1.scope\n");
    fs::create_directories(proc / "200/fd");
    fs::create_symlink("/usr/bin/app", proc / "200/exe");
    fs::create_symlink("/tmp", proc / "200/cwd");
    fs::create_symlink("/dev/null", proc / "200/fd/0");
    fs::create_symlink("/dev/null", proc / "200/fd/1");

    // Child PID 201 sharing same /usr/bin/app exe (should merge under 200).
    writeTextFile(proc / "201/cmdline", "/usr/bin/app\0--worker\0");
    writeTextFile(proc / "201/comm", "app-worker\n");
    writeTextFile(proc / "201/stat", "201 (app-worker) S 200 200 200 0 -1 4194304 5 0 0 0 20 10 0 0 20 0 1 0 1100 4194304 1000 0\n");
    writeTextFile(proc / "201/status", "Uid:\t1000\t1000\t1000\t1000\nVmRSS:\t    4000 kB\n");
    fs::create_symlink("/usr/bin/app", proc / "201/exe");

    // Child PID 202 with DIFFERENT exe (must stay separate, and must NOT increment 200.childCount).
    writeTextFile(proc / "202/cmdline", "/usr/bin/helper\0");
    writeTextFile(proc / "202/comm", "helper\n");
    writeTextFile(proc / "202/stat", "202 (helper) S 200 200 200 0 -1 4194304 1 0 0 0 5 5 0 0 20 0 1 0 1200 2097152 500 0\n");
    writeTextFile(proc / "202/status", "Uid:\t1000\t1000\t1000\t1000\nVmRSS:\t    2000 kB\n");
    fs::create_symlink("/usr/bin/helper", proc / "202/exe");

    dms::dgop::ProcessCollector collector(proc.string());
    dms::dgop::ProcessSampleOptions opts;
    opts.totalMemKb = 1000000;
    opts.mergeChildren = true;
    opts.wantIo = true;
    opts.enableCpu = true;
    opts.sortBy = "pid";

    std::string cursor1;
    const auto initial = collector.sampleProcesses(opts, {}, cursor1);
    ASSERT_EQ(initial.size(), 2U);
    EXPECT_EQ(initial[0].pid, 200);
    // Only same-exe PID 201 is merged into 200; different-exe child 202 must not count toward childCount.
    EXPECT_EQ(initial[0].childCount, 1);
    EXPECT_EQ(initial[0].rssKb, 14000ULL);
    ASSERT_EQ(initial[0].children.size(), 2U);
    // Frontend relies on children[0] being the root process's own unmerged entry.
    EXPECT_EQ(initial[0].children[0].pid, 200);
    EXPECT_EQ(initial[0].children[0].rssKb, 10000ULL);
    EXPECT_EQ(initial[0].children[1].pid, 201);
    EXPECT_EQ(initial[0].children[1].rssKb, 4000ULL);
    EXPECT_EQ(initial[1].pid, 202);
    EXPECT_EQ(initial[1].childCount, 0);
    EXPECT_TRUE(initial[1].children.empty());
    EXPECT_GT(initial[0].fullCommand.size(), 4400U);
    EXPECT_GE(initial[0].startTime, 1700000000ULL);

    // Advance CPU ticks and verify noCpu mode reports 0 without clobbering the cursor baseline.
    writeTextFile(proc / "stat", "cpu  200 0 100 900 0 0 0 0 0 0\nbtime 1700000000\n");
    writeTextFile(proc / "200/stat", "200 (app) S 1 200 200 0 -1 4194304 10 0 0 0 180 70 0 0 20 0 2 0 1000 10485760 2500 0\n");

    opts.enableCpu = false;
    std::string noCpuCursor;
    const auto noCpuList = collector.sampleProcesses(opts, cursor1, noCpuCursor);
    ASSERT_EQ(noCpuList.size(), 2U);
    EXPECT_DOUBLE_EQ(noCpuList[0].cpu, 0.0);

    opts.enableCpu = true;
    std::string cursor2;
    const auto cpuList = collector.sampleProcesses(opts, cursor1, cursor2);
    ASSERT_EQ(cpuList.size(), 2U);
    EXPECT_GT(cpuList[0].cpu, 0.0);
    // Go addKnown parity: PID 201 lacks /io, so merged diskRead on 200 is unknown (nullopt).
    EXPECT_FALSE(cpuList[0].diskRead.has_value());

    // Single-process detail
    auto detail = collector.sampleSingleProcess(200, 1000000);
    ASSERT_TRUE(detail.has_value());
    EXPECT_EQ(detail->second.openFiles.value_or(-1), 2);
    EXPECT_EQ(detail->second.readTotal.value_or(0), 4096ULL);
    EXPECT_EQ(detail->second.writeTotal.value_or(0), 8192ULL);
    EXPECT_EQ(detail->second.rssAnonKb.value_or(0), 6000ULL);
    EXPECT_EQ(detail->second.swapKb.value_or(0), 512ULL);
    EXPECT_EQ(detail->second.cwd, "/tmp");
    EXPECT_EQ(detail->second.unit, "session-1.scope");
    EXPECT_EQ(detail->second.oomScoreAdj.value_or(0), -100);
}

TEST(DgopSysmonHelperTest, ValidatesSignalsNiceAndTreeOrder) {
    EXPECT_EQ(dms::dgop::parseHelperSignal("TERM"), SIGTERM);
    EXPECT_EQ(dms::dgop::parseHelperSignal("sigkill"), SIGKILL);
    EXPECT_FALSE(dms::dgop::parseHelperSignal("BOGUS").has_value());

    auto badNiceDoc = dms::ipc::JsonDoc::parse(R"({"pid":200,"nice":25})");
    EXPECT_FALSE(dms::dgop::parseHelperNice(badNiceDoc.root()).has_value());
    auto okNiceDoc = dms::ipc::JsonDoc::parse(R"({"pid":200,"nice":-10})");
    EXPECT_EQ(dms::dgop::parseHelperNice(okNiceDoc.root()), -10);

    std::unordered_map<int32_t, dms::dgop::HelperProcEntry> table{
        {100, {100, 1, "app", "/usr/bin/app"}},
        {101, {101, 100, "worker", "/usr/bin/app"}},
        {102, {102, 100, "dms", "/usr/bin/dms"}},
        {103, {103, 102, "child-of-skip", "/usr/bin/foo"}},
        {104, {104, 101, "grandchild", "/usr/bin/app"}},
    };
    const std::unordered_set<std::string> skip{"dms"};

    const auto termOrder = dms::dgop::computeSignalOrder(100, SIGTERM, table, skip);
    EXPECT_EQ(termOrder, (std::vector<int32_t>{104, 101, 100}));

    const auto stopOrder = dms::dgop::computeSignalOrder(100, SIGSTOP, table, skip);
    EXPECT_EQ(stopOrder, (std::vector<int32_t>{100, 101, 104}));

    const auto merged = dms::dgop::collectMergedExeChildren(100, table, skip);
    EXPECT_EQ(merged, (std::vector<int32_t>{101, 104}));

    dms::dgop::ProcSampler sampler;
    dms::ipc::JsonMutDoc doc;
    yyjson_mut_val* res = nullptr;
    std::string err;

    auto badPidParams = dms::ipc::JsonDoc::parse(R"({"pid":1,"signal":"TERM"})");
    EXPECT_FALSE(dms::dgop::handleSysmonHelperCall(sampler, "process.signal", badPidParams.root(), doc, res, err));
    EXPECT_EQ(err, "invalid pid");

    auto selfStopParams = dms::ipc::JsonDoc::parse(R"({"pid":9999,"signal":"STOP"})");
    EXPECT_FALSE(dms::dgop::handleSysmonHelperCall(sampler, "process.signal", selfStopParams.root(), doc, res, err, 9999));
    EXPECT_EQ(err, "cannot stop helper");

    EXPECT_TRUE(dms::dgop::handleSysmonHelperCall(sampler, "dgop.modules", nullptr, doc, res, err));
    ASSERT_NE(res, nullptr);
    yyjson_mut_val* avail = yyjson_mut_obj_get(res, "available");
    ASSERT_NE(avail, nullptr);
    EXPECT_EQ(yyjson_mut_arr_size(avail), 17U);
}

TEST(DgopIpcTest, ServesLiveMetaModulesAndProcessViaLowPrioWorker) {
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

    // dgop.modules -> 17 available modules
    client.write(R"({"id":2,"method":"dgop.modules","params":{}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto modsDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    yyjson_val* modsRes = yyjson_obj_get(modsDoc.root(), "result");
    ASSERT_NE(modsRes, nullptr);
    yyjson_val* avail = yyjson_obj_get(modsRes, "available");
    ASSERT_NE(avail, nullptr);
    EXPECT_EQ(yyjson_arr_size(avail), 17U);

    // Live CPU + memory + processes + system request
    client.write(R"({"id":3,"method":"dgop.meta","params":{"modules":["cpu","memory","processes","system"],"limit":10}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto okDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    yyjson_val* res = yyjson_obj_get(okDoc.root(), "result");
    ASSERT_NE(res, nullptr);
    yyjson_val* cpu = yyjson_obj_get(res, "cpu");
    yyjson_val* mem = yyjson_obj_get(res, "memory");
    yyjson_val* procs = yyjson_obj_get(res, "processes");
    ASSERT_NE(cpu, nullptr);
    ASSERT_NE(mem, nullptr);
    ASSERT_NE(procs, nullptr);
    EXPECT_GT(dms::ipc::json::getInt(cpu, "count").value_or(0), 0);
    EXPECT_GT(dms::ipc::json::getInt(mem, "total").value_or(0), 0);
    EXPECT_GT(yyjson_arr_size(procs), 0U);
    EXPECT_FALSE(dms::ipc::json::getStr(res, "cursor").value_or("").empty());

    // Live dgop.process on self
    const std::string procReq = "{\"id\":4,\"method\":\"dgop.process\",\"params\":{\"pid\":" +
                                std::to_string(::getpid()) + "}}\n";
    client.write(procReq.c_str(), static_cast<qint64>(procReq.size()));
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto procDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    yyjson_val* procRes = yyjson_obj_get(procDoc.root(), "result");
    ASSERT_NE(procRes, nullptr);
    EXPECT_EQ(dms::ipc::json::getInt(procRes, "pid").value_or(0), ::getpid());
    EXPECT_GT(dms::ipc::json::getInt(procRes, "openFiles").value_or(0), 0);
}

}  // namespace
