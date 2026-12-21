#include "cups/cups_manager.hpp"
#include "dbus/dbus_manager.hpp"
#include "files/files_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "plugins/registry_manager.hpp"

#include <QDBusMessage>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

dms::ipc::JsonDoc callIpc(QLocalSocket& client, const std::string& jsonLine) {
    client.write(jsonLine.data(), static_cast<qint64>(jsonLine.size()));
    client.write("\n", 1);
    client.flush();
    EXPECT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    const QByteArray line = client.readLine();
    return dms::ipc::JsonDoc::parse(std::string(line.constData(), static_cast<size_t>(line.size())));
}

class FakeCupsBackend final : public dms::cups::ICupsBackend {
public:
    bool available = true;
    std::vector<dms::cups::Printer> printers{
        {"hp-laser", "ipp://localhost/printers/hp-laser", "idle", "ready", "Office", "HP", "LaserJet", true, false, true},
    };
    std::vector<dms::cups::PrintJob> jobs{
        {42, "invoice.pdf", "hp-laser", "tz", "pending", 1024, 1700000000},
    };
    std::string lastPaused;
    std::string lastResumed;
    int lastCanceledJob = 0;

    [[nodiscard]] bool isAvailable() const override { return available; }

    bool getPrinters(std::vector<dms::cups::Printer>& out, std::string*) override {
        out = printers;
        return true;
    }

    bool getJobs(const std::string& printerName, std::vector<dms::cups::PrintJob>& out, std::string*) override {
        out.clear();
        for (const auto& j : jobs) {
            if (printerName.empty() || j.printer == printerName) {
                out.push_back(j);
            }
        }
        return true;
    }

    bool pausePrinter(const std::string& printerName, std::string* errOut) override {
        if (printerName == "missing") {
            if (errOut) {
                *errOut = "printer not found";
            }
            return false;
        }
        lastPaused = printerName;
        return true;
    }

    bool resumePrinter(const std::string& printerName, std::string*) override {
        lastResumed = printerName;
        return true;
    }

    bool cancelJob(const std::string&, int jobId, std::string*) override {
        lastCanceledJob = jobId;
        return true;
    }

    bool purgeJobs(const std::string&, std::string*) override {
        jobs.clear();
        return true;
    }

    bool acceptJobs(const std::string&, bool accept, std::string*) override {
        if (!printers.empty()) {
            printers[0].acceptingJobs = accept;
        }
        return true;
    }

    bool setPrinterShared(const std::string&, bool shared, std::string*) override {
        if (!printers.empty()) {
            printers[0].isShared = shared;
        }
        return true;
    }

    bool setPrinterLocation(const std::string&, const std::string& loc, std::string*) override {
        if (!printers.empty()) {
            printers[0].location = loc;
        }
        return true;
    }

    bool setPrinterInfo(const std::string&, const std::string& info, std::string*) override {
        if (!printers.empty()) {
            printers[0].info = info;
        }
        return true;
    }

    int printTestPage(const std::string&, std::string*) override { return 99; }
};

TEST(DbusManagerTest, VariantJsonRoundTripAndSignalDispatch) {
    const std::string input = R"({"count":42,"ratio":2.5,"flag":true,"name":"dms","tags":["a","b"],"nested":{"k":"v"}})";
    auto parsed = dms::ipc::JsonDoc::parse(input);
    ASSERT_TRUE(parsed.valid());

    const QVariant var = dms::dbus::DbusManager::jsonToVariant(parsed.root());
    ASSERT_EQ(var.typeId(), QMetaType::QVariantMap);

    dms::ipc::JsonMutDoc mut;
    yyjson_mut_val* back = dms::dbus::DbusManager::variantToJson(mut, var);
    ASSERT_NE(back, nullptr);
    EXPECT_TRUE(yyjson_mut_is_obj(back));
    yyjson_mut_doc_set_root(mut.raw(), back);
    const std::string out = mut.toNdjson();
    auto reparsed = dms::ipc::JsonDoc::parse(out);
    ASSERT_TRUE(reparsed.valid());
    EXPECT_EQ(dms::ipc::json::getInt(reparsed.root(), "count"), 42);
    EXPECT_DOUBLE_EQ(dms::ipc::json::getDouble(reparsed.root(), "ratio").value_or(0.0), 2.5);
    EXPECT_EQ(dms::ipc::json::getBool(reparsed.root(), "flag"), true);
    EXPECT_EQ(dms::ipc::json::getStr(reparsed.root(), "name"), "dms");
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(reparsed.root(), "nested"), "k"), "v");

    // Validation & unsubscribe errors over live IPC
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sock = (dir.path() + "/dbus.sock").toStdString();
    dms::ipc::IpcServer server;
    dms::dbus::DbusManager mgr;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sock));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sock));
    ASSERT_TRUE(client.waitForConnected(2000));

    auto missingBus = callIpc(client, R"({"id":1,"method":"dbus.call","params":{"dest":"a.b","member":"Ping"}})");
    EXPECT_NE(yyjson_obj_get(missingBus.root(), "error"), nullptr);

    auto badUnsub = callIpc(client, R"({"id":2,"method":"dbus.unsubscribe","params":{}})");
    EXPECT_NE(yyjson_obj_get(badUnsub.root(), "error"), nullptr);
}

TEST(FilesManagerTest, ListSortTrashAndWatchBatchEvents) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path root(dir.path().toStdString());
    const fs::path work = root / "work";
    const fs::path trash = root / "Trash";
    fs::create_directories(work / "subdir");
    {
        std::ofstream(work / "beta.txt") << "hello";
        std::ofstream(work / "alpha.png") << "imgdata";
        std::ofstream(work / ".hidden") << "secret";
    }

    QTemporaryDir sockDir;
    ASSERT_TRUE(sockDir.isValid());
    const std::string sock = (sockDir.path() + "/files.sock").toStdString();

    dms::ipc::IpcServer server;
    dms::files::FilesManager files(trash.string());
    files.registerIpc(server);
    ASSERT_TRUE(server.listen(sock));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sock));
    ASSERT_TRUE(client.waitForConnected(2000));

    // Subscribe to "files" events
    auto subResp = callIpc(client, R"({"id":1,"method":"subscribe","params":{"services":["files"]}})");
    EXPECT_NE(yyjson_obj_get(subResp.root(), "result"), nullptr);

    // Watch work directory without hidden files, sorted by name asc, dirs first
    const std::string watchReq = std::string(R"({"id":2,"method":"files.watch","params":{"path":")") +
                                 work.string() + R"(","includeHidden":false,"dirsFirst":true}})";
    auto watchResp = callIpc(client, watchReq);
    yyjson_val* wr = yyjson_obj_get(watchResp.root(), "result");
    ASSERT_NE(wr, nullptr);
    const std::string watchId(dms::ipc::json::getStr(wr, "watchId").value_or(""));
    ASSERT_FALSE(watchId.empty());
    yyjson_val* entries = yyjson_obj_get(wr, "entries");
    ASSERT_EQ(yyjson_arr_size(entries), 3U);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(entries, 0), "name"), "subdir");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_arr_get(entries, 0), "isDir"), true);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(entries, 1), "name"), "alpha.png");
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(entries, 2), "name"), "beta.txt");

    // Create a new file and verify QFileSystemWatcher emits a batch diff event
    {
        std::ofstream(work / "gamma.md") << "new";
    }
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 3000));
    auto evt = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    yyjson_val* evtRes = yyjson_obj_get(evt.root(), "result");
    ASSERT_NE(evtRes, nullptr);
    EXPECT_EQ(dms::ipc::json::getStr(evtRes, "service"), "files");
    yyjson_val* data = yyjson_obj_get(evtRes, "data");
    EXPECT_EQ(dms::ipc::json::getStr(data, "kind"), "batch");
    EXPECT_EQ(dms::ipc::json::getStr(data, "watchId"), watchId);
    yyjson_val* added = yyjson_obj_get(data, "added");
    ASSERT_EQ(yyjson_arr_size(added), 1U);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(added, 0), "name"), "gamma.md");

    // Extension filter check via files.list
    const std::string listReq = std::string(R"({"id":3,"method":"files.list","params":{"watchId":")") +
                                watchId + R"(","filters":["*.png"]}})";
    auto listResp = callIpc(client, listReq);
    yyjson_val* filtered = yyjson_obj_get(yyjson_obj_get(listResp.root(), "result"), "entries");
    ASSERT_EQ(yyjson_arr_size(filtered), 2U);  // subdir + alpha.png

    // Trash beta.txt -> creates XDG .trashinfo and moves file
    const std::string trashReq = std::string(R"({"id":4,"method":"files.trash","params":{"paths":[")") +
                                 (work / "beta.txt").string() + R"("]}})";
    auto trashResp = callIpc(client, trashReq);
    EXPECT_NE(yyjson_obj_get(trashResp.root(), "result"), nullptr);
    EXPECT_FALSE(fs::exists(work / "beta.txt"));
    EXPECT_TRUE(fs::exists(trash / "files" / "beta.txt"));
    EXPECT_TRUE(fs::exists(trash / "info" / "beta.txt.trashinfo"));
}

TEST(RegistryManagerTest, PathSafetyRegistriesPluginsAndThemes) {
    EXPECT_TRUE(dms::plugins::RegistryManager::isSafeId("my-plugin_1"));
    EXPECT_FALSE(dms::plugins::RegistryManager::isSafeId(".."));
    EXPECT_FALSE(dms::plugins::RegistryManager::isSafeId("../evil"));
    EXPECT_FALSE(dms::plugins::RegistryManager::isSafeId("a/b"));
    EXPECT_FALSE(dms::plugins::RegistryManager::isSafeId(""));

    EXPECT_EQ(
        dms::plugins::RegistryManager::normalizeScreenshotUrl("https://github.com/user/repo/blob/main/shot.png"),
        "https://raw.githubusercontent.com/user/repo/main/shot.png");

    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const fs::path root(tmp.path().toStdString());
    const fs::path cfg = root / "config";
    const fs::path cache = root / "cache";
    const fs::path sysPlugins = root / "sys-plugins";

    // Seed cached registry plugin & theme
    const fs::path cachedPlugin = cache / "dms" / "registries" / "reg1" / "plugins" / "weather-bar";
    fs::create_directories(cachedPlugin);
    {
        std::ofstream(cachedPlugin / "plugin.json")
            << R"({"id":"weather-bar","name":"Weather Bar","version":"1.2.0","author":"Alice","description":"Shows weather","capabilities":["bar"]})";
    }
    const fs::path cachedTheme = cache / "dms" / "registries" / "reg1" / "themes" / "catppuccin";
    fs::create_directories(cachedTheme);
    {
        std::ofstream(cachedTheme / "theme.json")
            << R"({"id":"catppuccin","name":"Catppuccin","version":"2.0.0","author":"Bob","description":"Pastel theme"})";
    }

    QTemporaryDir sockDir;
    ASSERT_TRUE(sockDir.isValid());
    const std::string sock = (sockDir.path() + "/reg.sock").toStdString();
    dms::ipc::IpcServer server;
    dms::plugins::RegistryManager reg(cfg.string(), cache.string(), sysPlugins.string());
    reg.registerIpc(server);
    ASSERT_TRUE(server.listen(sock));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sock));
    ASSERT_TRUE(client.waitForConnected(2000));

    // Registries add/list/remove
    auto addReg = callIpc(client, R"({"id":1,"method":"registries.add","params":{"name":"custom","url":"https://example.com/reg.git"}})");
    EXPECT_NE(yyjson_obj_get(addReg.root(), "result"), nullptr);

    auto listReg = callIpc(client, R"({"id":2,"method":"registries.list"})");
    EXPECT_EQ(yyjson_arr_size(yyjson_obj_get(listReg.root(), "result")), 2U);

    // Search + install + listInstalled + uninstall plugin
    auto searchPlug = callIpc(client, R"({"id":3,"method":"plugins.search","params":{"query":"weather"}})");
    yyjson_val* searchArr = yyjson_obj_get(searchPlug.root(), "result");
    ASSERT_EQ(yyjson_arr_size(searchArr), 1U);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(searchArr, 0), "id"), "weather-bar");

    auto instPlug = callIpc(client, R"({"id":4,"method":"plugins.install","params":{"name":"weather-bar"}})");
    EXPECT_NE(yyjson_obj_get(instPlug.root(), "result"), nullptr);
    EXPECT_TRUE(fs::is_regular_file(cfg / "dms" / "plugins" / "weather-bar" / "plugin.json"));

    auto listInst = callIpc(client, R"({"id":5,"method":"plugins.listInstalled"})");
    ASSERT_EQ(yyjson_arr_size(yyjson_obj_get(listInst.root(), "result")), 1U);

    auto badUninst = callIpc(client, R"({"id":6,"method":"plugins.uninstall","params":{"name":"../etc"}})");
    EXPECT_NE(yyjson_obj_get(badUninst.root(), "error"), nullptr);

    auto uninstPlug = callIpc(client, R"({"id":7,"method":"plugins.uninstall","params":{"name":"weather-bar"}})");
    EXPECT_NE(yyjson_obj_get(uninstPlug.root(), "result"), nullptr);

    // Theme install/listInstalled
    auto instTheme = callIpc(client, R"({"id":8,"method":"themes.install","params":{"name":"catppuccin"}})");
    EXPECT_NE(yyjson_obj_get(instTheme.root(), "result"), nullptr);
    auto listThemes = callIpc(client, R"({"id":9,"method":"themes.listInstalled"})");
    ASSERT_EQ(yyjson_arr_size(yyjson_obj_get(listThemes.root(), "result")), 1U);
}

TEST(RegistryManagerTest, RoutesDuxEditPluginsOutsideShellPluginDirectory) {
    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    const fs::path root(temp.path().toStdString());
    const fs::path cfg = root / "config";
    const fs::path cache = root / "cache";
    const fs::path registry = cache / "dms" / "registries" / "test-registry";
    const fs::path plugin = registry / "edit" / "plugins" / "formatter";
    fs::create_directories(plugin);
    std::ofstream(plugin / "plugin.json") << R"({"id":"formatter","name":"Formatter","repo":"https://github.com/duxlabs-dev/format-plugin"})";

    const fs::path shellOnly = registry / "plugins" / "shell-plugin";
    fs::create_directories(shellOnly);
    std::ofstream(shellOnly / "plugin.json")
        << R"({"id":"shell-plugin","name":"Shell Plugin","capabilities":["dux-edit","bar"]})";

    const fs::path invalid = registry / "edit" / "plugins" / "invalid";
    fs::create_directories(invalid);
    std::ofstream(invalid / "plugin.json") << R"({"id":"../outside","name":"Invalid"})";

    dms::plugins::RegistryManager manager(cfg.string(), cache.string(), (root / "system").string());
    dms::ipc::IpcServer server;
    manager.registerIpc(server);
    const QString socket = temp.filePath("registry.sock");
    ASSERT_TRUE(server.listen(socket.toStdString()));
    QLocalSocket client;
    client.connectToServer(socket);
    ASSERT_TRUE(client.waitForConnected(2000));

    auto listed = callIpc(client, R"({"id":1,"method":"plugins.search","params":{"query":"Formatter"}})");
    auto* result = yyjson_obj_get(listed.root(), "result");
    ASSERT_EQ(yyjson_arr_size(result), 1U);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(yyjson_arr_get(result, 0), "app"), "id"), "dux-edit");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_arr_get(result, 0), "firstParty"), true);

    auto install = callIpc(client, R"({"id":2,"method":"plugins.install","params":{"name":"formatter"}})");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(install.root(), "result"), "external"), true);
    const fs::path installed = cfg / "dux" / "edit" / "plugins" / "formatter";
    EXPECT_TRUE(fs::is_regular_file(installed / "plugin.json"));
    EXPECT_FALSE(fs::exists(cfg / "dms" / "plugins" / "formatter"));
    std::ofstream(plugin / "plugin.json") << R"({"id":"formatter","name":"Formatter","version":"2"})";

    auto update = callIpc(client, R"({"id":3,"method":"plugins.update","params":{"name":"formatter"}})");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(update.root(), "result"), "external"), true);
    auto installedList = callIpc(client, R"({"id":4,"method":"plugins.listInstalled"})");
    result = yyjson_obj_get(installedList.root(), "result");
    ASSERT_EQ(yyjson_arr_size(result), 1U);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(result, 0), "version"), "2");

    auto uninstall = callIpc(client, R"({"id":5,"method":"plugins.uninstall","params":{"name":"formatter"}})");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(uninstall.root(), "result"), "external"), true);
    EXPECT_FALSE(fs::exists(installed));

    auto fakeApp = callIpc(client, R"({"id":6,"method":"plugins.search","params":{"query":"Shell Plugin"}})");
    result = yyjson_obj_get(fakeApp.root(), "result");
    ASSERT_EQ(yyjson_arr_size(result), 1U);
    EXPECT_EQ(yyjson_obj_get(yyjson_arr_get(result, 0), "app"), nullptr);
    auto malformed = callIpc(client, R"({"id":7,"method":"plugins.search","params":{"query":"Invalid"}})");
    EXPECT_EQ(yyjson_arr_size(yyjson_obj_get(malformed.root(), "result")), 0U);
}

TEST(CupsManagerTest, PrintersJobsOperationsAndErrorHandling) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sock = (dir.path() + "/cups.sock").toStdString();

    auto backend = std::make_unique<FakeCupsBackend>();
    FakeCupsBackend* raw = backend.get();
    dms::cups::CupsManager cups(std::move(backend));

    dms::ipc::IpcServer server;
    cups.registerIpc(server);
    ASSERT_TRUE(server.listen(sock));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sock));
    ASSERT_TRUE(client.waitForConnected(2000));

    auto printersResp = callIpc(client, R"({"id":1,"method":"cups.getPrinters"})");
    yyjson_val* pArr = yyjson_obj_get(printersResp.root(), "result");
    ASSERT_EQ(yyjson_arr_size(pArr), 1U);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(pArr, 0), "name"), "hp-laser");

    auto jobsResp = callIpc(client, R"({"id":2,"method":"cups.getJobs","params":{"printerName":"hp-laser"}})");
    yyjson_val* jArr = yyjson_obj_get(jobsResp.root(), "result");
    ASSERT_EQ(yyjson_arr_size(jArr), 1U);
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_arr_get(jArr, 0), "id"), 42);

    auto testResp = callIpc(client, R"({"id":3,"method":"cups.printTestPage","params":{"printerName":"hp-laser"}})");
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(testResp.root(), "result"), "jobId"), 99);

    auto pauseErr = callIpc(client, R"({"id":4,"method":"cups.pausePrinter","params":{"printerName":"missing"}})");
    EXPECT_NE(yyjson_obj_get(pauseErr.root(), "error"), nullptr);

    auto cancelOk = callIpc(client, R"({"id":5,"method":"cups.cancelJob","params":{"printerName":"hp-laser","jobID":42}})");
    EXPECT_NE(yyjson_obj_get(cancelOk.root(), "result"), nullptr);
    EXPECT_EQ(raw->lastCanceledJob, 42);
}

}  // namespace
