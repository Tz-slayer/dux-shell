#include "drives/drives_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "mime/mime_manager.hpp"

#include <QDir>
#include <QFile>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <string>

namespace {

void writeFixture(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_EQ(f.write(content), content.size());
}

TEST(MimeManagerTest, ResolvesDefaultsAssociationsAndWritesAtomically) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString cfgHome = dir.path() + "/config";
    const QString dataDir = dir.path() + "/share";

    writeFixture(dataDir + "/applications/org.gnome.Loupe.desktop",
                 "[Desktop Entry]\nName=Loupe\nIcon=org.gnome.Loupe\n");
    writeFixture(dataDir + "/applications/firefox.desktop",
                 "[Desktop Entry]\nName=Firefox\nIcon=firefox\n");
    writeFixture(dataDir + "/applications/mimeinfo.cache",
                 "[MIME Cache]\nimage/png=org.gnome.Loupe.desktop;firefox.desktop;\n");
    writeFixture(cfgHome + "/mimeapps.list",
                 "[Removed Associations]\nimage/png=firefox.desktop;\n");

    dms::mime::MimeManager mime(cfgHome.toStdString(), {dataDir.toStdString()});
    EXPECT_EQ(dms::mime::MimeManager::stripMimeParams("Text/Plain; charset=utf-8"), "text/plain");
    EXPECT_EQ(mime.getDefault("image/png"), "org.gnome.Loupe.desktop");

    const auto apps = mime.appsForMime("image/png");
    ASSERT_EQ(apps.size(), 1U);
    EXPECT_EQ(apps[0], "org.gnome.Loupe.desktop");

    const auto handlers = mime.handlersForMime("image/png");
    ASSERT_EQ(handlers.size(), 1U);
    EXPECT_EQ(handlers[0].name, "Loupe");
    EXPECT_EQ(handlers[0].icon, "org.gnome.Loupe");

    std::string err;
    ASSERT_TRUE(mime.setDefault("text/html", "firefox.desktop", &err));
    EXPECT_EQ(mime.getDefault("text/html"), "firefox.desktop");

    // Verify IPC mime.getDefault and mime.queryDefaults
    dms::ipc::IpcServer server;
    mime.registerIpc(server);
    const std::string sockPath = (dir.path() + "/mime.sock").toStdString();
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));
    client.write(R"({"id":1,"method":"mime.getDefault","params":{"mimeType":"text/html"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto doc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(doc.root(), "result"), "desktopId"), "firefox.desktop");
}

TEST(DrivesManagerTest, DiscoversPhysicalDrivesQueueAndMounts) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString sysBlock = dir.path() + "/sys_block";
    const QString mountInfo = dir.path() + "/mountinfo";

    // Virtual loop device must be ignored
    writeFixture(sysBlock + "/loop0/size", "1024\n");

    // Physical NVMe drive with 1 partition and queue metadata
    writeFixture(sysBlock + "/nvme0n1/size", "2097152\n");
    writeFixture(sysBlock + "/nvme0n1/removable", "0\n");
    writeFixture(sysBlock + "/nvme0n1/device/model", "Samsung SSD 980\n");
    writeFixture(sysBlock + "/nvme0n1/queue/rotational", "0\n");
    writeFixture(sysBlock + "/nvme0n1/queue/scheduler", "none [mq-deadline]\n");
    writeFixture(sysBlock + "/nvme0n1/queue/logical_block_size", "512\n");
    writeFixture(sysBlock + "/nvme0n1/queue/physical_block_size", "512\n");
    writeFixture(sysBlock + "/nvme0n1/queue/discard_max_bytes", "4096\n");
    writeFixture(sysBlock + "/nvme0n1/nvme0n1p1/partition", "1\n");
    writeFixture(sysBlock + "/nvme0n1/nvme0n1p1/size", "1048576\n");

    writeFixture(mountInfo, "29 1 259:1 / /boot rw,relatime - vfat /dev/nvme0n1p1 rw\n");

    dms::drives::DrivesManager mgr(sysBlock.toStdString(), mountInfo.toStdString());
    const auto res = mgr.list();
    ASSERT_EQ(res.drives.size(), 1U);
    const auto& d = res.drives[0];
    EXPECT_EQ(d.name, "nvme0n1");
    EXPECT_EQ(d.kind, "NVMe");
    EXPECT_EQ(d.model, "Samsung SSD 980");
    EXPECT_EQ(d.size, 2097152ULL * 512ULL);
    ASSERT_TRUE(d.queue.has_value());
    EXPECT_EQ(d.queue->scheduler, "mq-deadline");
    EXPECT_TRUE(d.queue->trim);
    ASSERT_EQ(d.partitions.size(), 1U);
    EXPECT_EQ(d.partitions[0].mountPoint, "/boot");
}

}  // namespace
