#include "brightness/brightness_manager.hpp"
#include "brightness/sysfs_backend.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QDir>
#include <QFile>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace {

void writeTextFile(const QString& path, const QByteArray& data) {
    QFileInfo info(path);
    QDir().mkpath(info.absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_EQ(f.write(data), data.size());
}

class FakeLogind final : public dms::brightness::ILogindClient {
public:
    bool available = true;
    bool shouldFail = false;
    std::string lastSubsystem;
    std::string lastName;
    uint32_t lastValue = 0;
    int calls = 0;

    [[nodiscard]] bool isAvailable() const override { return available; }
    bool setBrightness(
        const std::string& subsystem, const std::string& name, uint32_t value, std::string* errOut) override {
        ++calls;
        lastSubsystem = subsystem;
        lastName = name;
        lastValue = value;
        if (shouldFail) {
            if (errOut != nullptr) {
                *errOut = "simulated dbus failure";
            }
            return false;
        }
        return true;
    }
};

TEST(BrightnessSysfsTest, PercentConversionsMatchGoParity) {
    const dms::brightness::SysfsDeviceInfo backlight{
        .deviceClass = dms::brightness::kClassBacklight,
        .id = "backlight:intel_backlight",
        .name = "intel_backlight",
        .maxBrightness = 100,
        .minValue = 1,
    };
    EXPECT_EQ(dms::brightness::SysfsBackend::percentToValueWithExponent(0, backlight, false), 1);
    EXPECT_EQ(dms::brightness::SysfsBackend::percentToValueWithExponent(100, backlight, false), 100);
    EXPECT_NEAR(dms::brightness::SysfsBackend::percentToValueWithExponent(50, backlight, false), 50, 1);

    EXPECT_EQ(dms::brightness::SysfsBackend::valueToPercentWithExponent(1, backlight, false), 1);
    EXPECT_EQ(dms::brightness::SysfsBackend::valueToPercentWithExponent(100, backlight, false), 100);

    const dms::brightness::SysfsDeviceInfo led{
        .deviceClass = dms::brightness::kClassLed,
        .id = "leds:kbd_backlight",
        .name = "kbd_backlight",
        .maxBrightness = 255,
        .minValue = 0,
    };
    EXPECT_EQ(dms::brightness::SysfsBackend::percentToValueWithExponent(0, led, false), 0);
    EXPECT_NEAR(dms::brightness::SysfsBackend::percentToValueWithExponent(50, led, false), 127, 2);
    EXPECT_EQ(dms::brightness::SysfsBackend::valueToPercentWithExponent(0, led, false), 0);

    // Exponential curve produces lower raw hardware value at mid percentage than linear
    const int linearMid = dms::brightness::SysfsBackend::percentToValueWithExponent(50, led, false);
    const int expMid = dms::brightness::SysfsBackend::percentToValueWithExponent(50, led, true, 1.5);
    EXPECT_LT(expMid, linearMid);
}

TEST(BrightnessSysfsTest, SuppressesIndicatorAndKeyboardLockLeds) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.path();

    // Valid backlight
    writeTextFile(root + "/backlight/amdgpu_bl0/max_brightness", "255\n");
    writeTextFile(root + "/backlight/amdgpu_bl0/brightness", "128\n");

    // Valid user-controlled keyboard backlight LED ([none] trigger)
    writeTextFile(root + "/leds/tpacpi::kbd_backlight/max_brightness", "2\n");
    writeTextFile(root + "/leds/tpacpi::kbd_backlight/brightness", "1\n");
    writeTextFile(root + "/leds/tpacpi::kbd_backlight/trigger", "[none] rfkill-any\n");

    // Suppressed kernel indicator LED ([mmc0] trigger)
    writeTextFile(root + "/leds/mmc0::/max_brightness", "1\n");
    writeTextFile(root + "/leds/mmc0::/brightness", "0\n");
    writeTextFile(root + "/leds/mmc0::/trigger", "none [mmc0] timer\n");

    // Suppressed capslock/lan LEDs
    writeTextFile(root + "/leds/input3::capslock/max_brightness", "1\n");
    writeTextFile(root + "/leds/input3::capslock/brightness", "0\n");
    writeTextFile(root + "/leds/phy0::lan/max_brightness", "1\n");
    writeTextFile(root + "/leds/phy0::lan/brightness", "1\n");

    dms::brightness::SysfsBackend backend(root.toStdString());
    auto devices = backend.getDevices();
    dms::brightness::BrightnessManager::sortDevices(devices);

    ASSERT_EQ(devices.size(), 2U);
    EXPECT_EQ(devices[0].id, "backlight:amdgpu_bl0");
    EXPECT_EQ(devices[1].id, "leds:tpacpi::kbd_backlight");
}

TEST(BrightnessManagerTest, LogindFallbackToSysfsAndIpcCommands) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.path();
    writeTextFile(root + "/backlight/test_bl/max_brightness", "100\n");
    writeTextFile(root + "/backlight/test_bl/brightness", "40\n");

    auto fakeLogind = std::make_unique<FakeLogind>();
    FakeLogind* rawLogind = fakeLogind.get();

    dms::brightness::BrightnessManager mgr(root.toStdString(), std::move(fakeLogind));
    const std::string sockPath = (root + "/brightness.sock").toStdString();

    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    // 1) Set via logind succeeds
    client.write(R"({"id":1,"method":"brightness.setBrightness","params":{"device":"backlight:test_bl","percent":80}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto r1 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(rawLogind->calls, 1);
    EXPECT_EQ(rawLogind->lastSubsystem, "backlight");
    EXPECT_EQ(rawLogind->lastName, "test_bl");
    EXPECT_EQ(yyjson_obj_get(r1.root(), "error"), nullptr);

    // 2) Increment when logind fails falls back to writing sysfs directly
    rawLogind->shouldFail = true;
    client.write(R"({"id":2,"method":"brightness.increment","params":{"device":"backlight:test_bl","step":10}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto r2 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(rawLogind->calls, 2);
    EXPECT_EQ(yyjson_obj_get(r2.root(), "error"), nullptr);

    QFile written(root + "/backlight/test_bl/brightness");
    ASSERT_TRUE(written.open(QIODevice::ReadOnly));
    EXPECT_EQ(written.readAll().trimmed().toInt(), 90);

    // 3) Negative percent rejected
    client.write(R"({"id":3,"method":"brightness.setBrightness","params":{"device":"backlight:test_bl","percent":-5}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto r3 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_TRUE(dms::ipc::json::getStr(r3.root(), "error").has_value());
}

}  // namespace
