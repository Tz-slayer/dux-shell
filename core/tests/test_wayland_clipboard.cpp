#include "clipboard/clipboard_manager.hpp"
#include "clipboard/clipboard_writer.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "wayland/gamma_manager.hpp"
#include "wlroutput/wlroutput_manager.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>
#include <sqlite3.h>
#include <fcntl.h>
#include <unistd.h>

#include <string>
#include <vector>

namespace {

TEST(WaylandGammaTest, KelvinRampAndTableScaling) {
    double r = 0, g = 0, b = 0;
    dms::wayland::GammaManager::kelvinToRgb(3500, r, g, b);
    EXPECT_DOUBLE_EQ(r, 1.0);
    EXPECT_GT(g, b);

    dms::wayland::GammaManager::kelvinToRgb(6500, r, g, b);
    EXPECT_GT(r, 0.95);
    EXPECT_GT(g, 0.95);
    EXPECT_GT(b, 0.95);

    std::vector<uint16_t> lut(256 * 3, 0);
    dms::wayland::GammaManager::fillGammaTable(lut.data(), 256, 4500, 1.0);
    EXPECT_EQ(lut[0], 0);
    EXPECT_EQ(lut[255], 65535);
    // Warm temperature attenuates blue peak below red peak
    EXPECT_LT(lut[256 * 2 + 255], lut[255]);
}

TEST(WlrOutputTest, ParseHeadsValidationAndStateSerialization) {
    auto doc = dms::ipc::JsonDoc::parse(
        R"([{"name":"DP-1","enabled":true,"modeId":7,"position":{"x":1920,"y":0},"scale":1.5,"transform":0}])");
    ASSERT_TRUE(doc.valid());
    std::vector<dms::wlroutput::HeadConfig> heads;
    std::string err;
    ASSERT_TRUE(dms::wlroutput::WlrOutputManager::parseHeadsJson(doc.root(), heads, &err));
    ASSERT_EQ(heads.size(), 1U);
    EXPECT_EQ(heads[0].name, "DP-1");
    EXPECT_EQ(heads[0].modeId, 7U);
    ASSERT_TRUE(heads[0].position.has_value());
    EXPECT_EQ(heads[0].position->first, 1920);
    EXPECT_DOUBLE_EQ(*heads[0].scale, 1.5);

    dms::wlroutput::State st;
    st.serial = 42;
    dms::wlroutput::Output out;
    out.name = "DP-1";
    out.id = 1;
    out.enabled = true;
    st.outputs.push_back(out);

    dms::ipc::JsonMutDoc mdoc;
    yyjson_mut_val* root = mdoc.setRootObj();
    dms::wlroutput::WlrOutputManager::serializeState(mdoc, root, st);
    const std::string json = mdoc.toNdjson();
    auto parsed = dms::ipc::JsonDoc::parse(json);
    ASSERT_TRUE(parsed.valid());
    EXPECT_EQ(dms::ipc::json::getInt(parsed.root(), "serial"), 42);
}

TEST(ClipboardManagerTest, SqliteWalPersistenceDedupPinSearchAndIpc) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string cfgPath = (dir.path() + "/clsettings.json").toStdString();
    const std::string dbPath = (dir.path() + "/clipboard.db").toStdString();

    {
        dms::clipboard::ClipboardManager mgr(nullptr, cfgPath, dbPath);
        dms::clipboard::Config cfg = mgr.getConfig();
        cfg.maxHistory = 2;
        std::string err;
        ASSERT_TRUE(mgr.setConfig(cfg, &err));

        auto e1 = mgr.storeEntry("first item", "text/plain;charset=utf-8");
        auto e2 = mgr.storeEntry("second 100% match", "text/plain;charset=utf-8");
        auto e3 = mgr.storeEntry("third item", "text/plain;charset=utf-8");
        ASSERT_TRUE(e1.has_value());
        ASSERT_TRUE(e2.has_value());
        ASSERT_TRUE(e3.has_value());

        // Pin e2, then push e4 -> maxHistory=2 prunes oldest unpinned while keeping e2!
        ASSERT_TRUE(mgr.pinEntry(e2->id, &err));
        auto e4 = mgr.storeEntry("fourth item", "text/plain;charset=utf-8");
        ASSERT_TRUE(e4.has_value());

        // Duplicate store bumps timestamp without creating duplicate row
        const int beforeCount = mgr.getState().historyCount;
        auto dup = mgr.storeEntry("fourth item", "text/plain;charset=utf-8");
        ASSERT_TRUE(dup.has_value());
        EXPECT_EQ(mgr.getState().historyCount, beforeCount);

        // Literal '%' search must match only the entry containing '%'
        dms::clipboard::SearchParams sp;
        sp.query = "100%";
        const auto sr = mgr.search(sp);
        ASSERT_EQ(sr.total, 1);
        EXPECT_EQ(sr.entries[0].id, e2->id);
    }

    // Reopen from disk to verify SQLite persistence + config reload + IPC
    dms::clipboard::ClipboardManager reopened(nullptr, cfgPath, dbPath);
    EXPECT_EQ(reopened.getConfig().maxHistory, 2);
    EXPECT_EQ(reopened.getPinnedCount(), 1);

    dms::ipc::IpcServer server;
    reopened.registerIpc(server);
    const std::string sockPath = (dir.path() + "/clip.sock").toStdString();
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    client.write(R"({"id":1,"method":"clipboard.store","params":{"text":"hello cpp"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto storeDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(storeDoc.root(), "result"), "preview"), "hello cpp");

    client.write(R"({"id":2,"method":"clipboard.getConfig"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto cfgDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(cfgDoc.root(), "result"), "maxHistory"), 2);

    // Copy an image file via clipboard.copyFile and verify it stores as an image entry.
    const QString pngPath = dir.path() + "/sample.png";
    const QByteArray tinyPng = QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==");
    {
        QFile f(pngPath);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        ASSERT_EQ(f.write(tinyPng), tinyPng.size());
    }
    const std::string copyFileReq =
        std::string(R"({"id":3,"method":"clipboard.copyFile","params":{"filePath":")") + pngPath.toStdString() +
        R"("}})" "\n";
    client.write(copyFileReq.c_str(), static_cast<qint64>(copyFileReq.size()));
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto copyFileDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(copyFileDoc.root(), "result"), "success"), true);
    const auto stAfterFile = reopened.getState();
    ASSERT_TRUE(stAfterFile.current.has_value());
    EXPECT_TRUE(stAfterFile.current->isImage);
    EXPECT_EQ(stAfterFile.current->mimeType, "image/png");

    // Missing file returns an IPC error cleanly.
    const std::string badFileReq =
        std::string(R"({"id":4,"method":"clipboard.copyFile","params":{"filePath":")") +
        (dir.path() + "/does-not-exist.png").toStdString() + R"("}})" "\n";
    client.write(badFileReq.c_str(), static_cast<qint64>(badFileReq.size()));
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto badFileDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_TRUE(dms::ipc::json::getStr(badFileDoc.root(), "error").has_value());

    // clipboard.copyFileContents stores raw bytes with caller-supplied MIME type.
    const QString txtPath = dir.path() + "/note.txt";
    {
        QFile f(txtPath);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        ASSERT_EQ(f.write("qr payload"), 10);
    }
    const std::string copyContentsReq =
        std::string(R"({"id":5,"method":"clipboard.copyFileContents","params":{"filePath":")") +
        txtPath.toStdString() + R"(","mimeType":"text/plain"}})" "\n";
    client.write(copyContentsReq.c_str(), static_cast<qint64>(copyContentsReq.size()));
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto copyContentsDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(copyContentsDoc.root(), "result"), "success"), true);
    EXPECT_EQ(reopened.getState().current->preview, "qr payload");
}

TEST(ClipboardManagerTest, Utf8PreviewTruncationRepairAndTypeFiltering) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string cfgPath = (dir.path() + "/clsettings.json").toStdString();
    const std::string dbPath = (dir.path() + "/clipboard.db").toStdString();

    // 55 Chinese 3-byte characters (165 bytes) prefixed by 1 ASCII byte -> byte 160 falls mid-char.
    std::string longCjk = "a";
    for (int i = 0; i < 55; ++i) {
        longCjk += "\xE4\xB8\xAD";
    }
    const std::string cjkPreview = dms::clipboard::ClipboardManager::makePreview(longCjk, "text/plain;charset=utf-8");
    EXPECT_LE(cjkPreview.size(), 160U);
    EXPECT_TRUE(QString::fromStdString(cjkPreview).toStdString() == cjkPreview);

    // Seed a database with a corrupted mid-UTF-8 preview row, simulating pre-fix DB state.
    {
        dms::clipboard::ClipboardManager mgr(nullptr, cfgPath, dbPath);
        auto stored = mgr.storeEntry(longCjk, "text/plain;charset=utf-8");
        ASSERT_TRUE(stored.has_value());
        ASSERT_TRUE(mgr.storeEntry("short", "text/plain;charset=utf-8").has_value());
        std::string extraLong(240, 'x');
        ASSERT_TRUE(mgr.storeEntry(extraLong, "text/plain;charset=utf-8").has_value());
        const QByteArray tinyPng = QByteArray::fromBase64(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==");
        ASSERT_TRUE(mgr.storeEntry(std::string(tinyPng.constData(), tinyPng.size()), "image/png").has_value());
    }
    {
        sqlite3* rawDb = nullptr;
        ASSERT_EQ(sqlite3_open(dbPath.c_str(), &rawDb), SQLITE_OK);
        sqlite3_stmt* upd = nullptr;
        ASSERT_EQ(sqlite3_prepare_v2(rawDb, "UPDATE entries SET preview = ? WHERE size > 160 AND size < 200;", -1, &upd,
                                     nullptr),
                  SQLITE_OK);
        const std::string brokenPreview = std::string(158, 'a') + "\xE4\xB8";
        sqlite3_bind_text(upd, 1, brokenPreview.data(), static_cast<int>(brokenPreview.size()), SQLITE_TRANSIENT);
        ASSERT_EQ(sqlite3_step(upd), SQLITE_DONE);
        sqlite3_finalize(upd);
        sqlite3_close(rawDb);
    }

    // Reopening must repair the broken UTF-8 preview so IPC search returns all entries without dropping the reply.
    dms::clipboard::ClipboardManager reopened(nullptr, cfgPath, dbPath);
    dms::ipc::IpcServer server;
    reopened.registerIpc(server);
    const std::string sockPath = (dir.path() + "/clip-utf8.sock").toStdString();
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    client.write(R"({"id":10,"method":"clipboard.search","params":{"limit":100}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto searchDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    ASSERT_TRUE(searchDoc.valid());
    yyjson_val* resObj = yyjson_obj_get(searchDoc.root(), "result");
    ASSERT_EQ(dms::ipc::json::getInt(resObj, "total"), 4);

    // Filter by "long_text" (size > 200, non-image) and "image"
    client.write(R"({"id":11,"method":"clipboard.search","params":{"type":"long_text","limit":100}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto longDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    ASSERT_EQ(dms::ipc::json::getInt(yyjson_obj_get(longDoc.root(), "result"), "total"), 1);

    client.write(R"({"id":12,"method":"clipboard.search","params":{"type":"image","limit":100}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto imgDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    ASSERT_EQ(dms::ipc::json::getInt(yyjson_obj_get(imgDoc.root(), "result"), "total"), 1);

    // deleteMatching with empty query + type="image" removes only images
    client.write(R"({"id":13,"method":"clipboard.deleteMatching","params":{"query":"","type":"image"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto delDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(delDoc.root(), "result"), "deleted"), 1);
    EXPECT_EQ(reopened.getState().historyCount, 3);

    // JsonMutDoc::toNdjson fallback must never return empty string even on raw non-UTF-8 strings.
    dms::ipc::JsonMutDoc mdoc;
    yyjson_mut_val* root = mdoc.setRootObj();
    mdoc.addStr(root, "bad", std::string_view("abc\xE4\xB8", 5));
    EXPECT_FALSE(mdoc.toNdjson().empty());
}

}  // namespace

TEST(ClipboardManagerTest, CopiesSeveralFilesAndRejectsMissingPathsAtomically) {
    QTemporaryDir dir;
    dms::clipboard::ClipboardManager mgr(nullptr, (dir.path() + "/cfg.json").toStdString(),
                                        (dir.path() + "/clip.db").toStdString());
    const auto first = (dir.path() + "/a space.txt").toStdString();
    const auto second = (dir.path() + "/b.txt").toStdString();
    for (const auto& path : {first, second}) {
        QFile file(QString::fromStdString(path));
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write("content");
    }
    std::string error;
    ASSERT_TRUE(mgr.copyFiles({first, second}, true, &error)) << error;
    auto state = mgr.getState();
    ASSERT_TRUE(state.current.has_value());
    EXPECT_EQ(state.current->mimeType, "text/uri-list");
    EXPECT_NE(mgr.getEntry(state.current->id)->data.find("a%20space.txt"), std::string::npos);
    EXPECT_NE(mgr.getEntry(state.current->id)->data.find("b.txt"), std::string::npos);
    EXPECT_FALSE(mgr.copyFiles({first, second + ".missing"}, false, &error));
    EXPECT_EQ(mgr.getState().current->id, state.current->id);
    EXPECT_FALSE(mgr.copyFiles({}, false, &error));
}

TEST(ClipboardTransferTest, SendsEntireImageThroughBackpressure) {
    int fds[2];
    ASSERT_EQ(::pipe2(fds, O_NONBLOCK | O_CLOEXEC), 0);
    ASSERT_GT(::fcntl(fds[1], F_SETPIPE_SZ, 4096), 0);
    QObject owner;
    std::string image(128 * 1024, '\0');
    for (size_t i = 0; i < image.size(); ++i) image[i] = static_cast<char>(i % 251);
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    dms::clipboard::ClipboardManager manager(nullptr, (dir.path() + "/cfg.json").toStdString(),
                                             (dir.path() + "/clipboard.db").toStdString());
    ASSERT_TRUE(manager.storeEntry(image, "image/png").has_value());
    const std::string expected = image;
    dms::clipboard::sendClipboardData(fds[1], image, &owner);
    image.clear();
    std::string received;
    bool eof = false;
    auto drain = [&] {
        QCoreApplication::processEvents();
        char buf[8192];
        while (true) {
            const ssize_t n = ::read(fds[0], buf, sizeof(buf));
            if (n > 0) received.append(buf, static_cast<size_t>(n));
            else { eof = n == 0; break; }
        }
        return eof;
    };
    ASSERT_TRUE(QTest::qWaitFor(drain, 2000));
    ::close(fds[0]);
    EXPECT_EQ(received.size(), expected.size());
    EXPECT_TRUE(received == expected);
    ASSERT_TRUE(manager.storeEntry(received, "image/png").has_value());
    EXPECT_EQ(manager.getState().historyCount, 1);
}

TEST(ClipboardTransferTest, OwnerDestructionClosesPendingWrite) {
    int fds[2];
    ASSERT_EQ(::pipe2(fds, O_NONBLOCK | O_CLOEXEC), 0);
    {
        QObject owner;
        dms::clipboard::sendClipboardData(fds[1], std::string(128 * 1024, 'x'), &owner);
    }
    EXPECT_EQ(::fcntl(fds[1], F_GETFD), -1);
    EXPECT_EQ(errno, EBADF);
    ::close(fds[0]);
}

TEST(ClipboardTransferTest, ReaderCancellationClosesPendingWrite) {
    int fds[2];
    ASSERT_EQ(::pipe2(fds, O_NONBLOCK | O_CLOEXEC), 0);
    QObject owner;
    dms::clipboard::sendClipboardData(fds[1], std::string(128 * 1024, 'x'), &owner);
    ::close(fds[0]);
    auto closed = [&] {
        QCoreApplication::processEvents();
        return ::fcntl(fds[1], F_GETFD) == -1 && errno == EBADF;
    };
    ASSERT_TRUE(QTest::qWaitFor(closed, 2000));
}
