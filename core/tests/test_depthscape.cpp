#include "depthscape/depthscape_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QDir>
#include <QFile>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

class ScopedEnvVar {
public:
    ScopedEnvVar(const char* name, const char* value) : name_(name) {
        if (const char* old = std::getenv(name)) {
            hadOld_ = true;
            oldValue_ = old;
        }
        if (value != nullptr) {
            ::setenv(name, value, 1);
        } else {
            ::unsetenv(name);
        }
    }

    ~ScopedEnvVar() {
        if (hadOld_) {
            ::setenv(name_.c_str(), oldValue_.c_str(), 1);
        } else {
            ::unsetenv(name_.c_str());
        }
    }

private:
    std::string name_;
    bool hadOld_ = false;
    std::string oldValue_;
};

void writeExecutableScript(const QString& path, const QByteArray& content, bool executable = true) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_EQ(f.write(content), content.size());
    f.close();
    if (executable) {
        ASSERT_TRUE(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    } else {
        ASSERT_TRUE(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
    }
}

void writeRegularFile(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_EQ(f.write(content), content.size());
}

std::string sendIpc(const QString& sockPath, const std::string& line) {
    QLocalSocket sock;
    sock.connectToServer(sockPath);
    if (!QTest::qWaitFor([&]() { return sock.state() == QLocalSocket::ConnectedState; }, 2000)) {
        return {};
    }
    sock.write(line.data(), static_cast<qint64>(line.size()));
    sock.write("\n", 1);
    sock.flush();
    if (!QTest::qWaitFor([&]() { return sock.canReadLine(); }, 2000)) {
        return {};
    }
    return sock.readLine().trimmed().toStdString();
}

}  // namespace

TEST(DepthscapeManagerTest, ResolveEngineHonoursOverrideAndSpatialProbe) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());

    const QString spatialEngine = tmp.path() + "/depthscape-engine-spatial";
    writeExecutableScript(spatialEngine, "#!/bin/sh\necho 'Usage: depthscape-engine analyze [--spatial]'\n");
    ScopedEnvVar envEngine("DEPTHSCAPE_ENGINE", spatialEngine.toUtf8().constData());
    ScopedEnvVar envHelper("DEPTHSCAPE_SPATIAL_HELPER", nullptr);

    std::string err;
    const auto resolved = dms::depthscape::DepthscapeManager::resolveEngine(&err);
    ASSERT_TRUE(resolved.has_value()) << err;
    EXPECT_EQ(resolved->path, spatialEngine.toStdString());
    EXPECT_TRUE(resolved->spatialSupported);
    EXPECT_TRUE(dms::depthscape::DepthscapeManager::engineAvailable());
    EXPECT_TRUE(dms::depthscape::DepthscapeManager::spatialAvailable());
}

TEST(DepthscapeManagerTest, ResolveEngineRejectsNonExecutableOverride) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());

    const QString nonExec = tmp.path() + "/depthscape-engine";
    writeExecutableScript(nonExec, "#!/bin/sh\n", false);
    ScopedEnvVar envEngine("DEPTHSCAPE_ENGINE", nonExec.toUtf8().constData());

    std::string err;
    const auto resolved = dms::depthscape::DepthscapeManager::resolveEngine(&err);
    EXPECT_FALSE(resolved.has_value());
    EXPECT_FALSE(err.empty());
    EXPECT_FALSE(dms::depthscape::DepthscapeManager::engineAvailable());
}

TEST(DepthscapeManagerTest, ResolveEnginePrefersSpatialCapableCandidate) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());

    const QString xdgData = tmp.path() + "/data";
    const QString xdgConfig = tmp.path() + "/config";
    const QString homeDir = tmp.path() + "/home";

    const QString depthOnly = xdgData + "/dms/depthscape/bin/depthscape-engine";
    const QString spatialRepo = homeDir + "/Downloads/github/depthscape/bin/depthscape-engine";
    writeExecutableScript(depthOnly, "#!/bin/sh\necho 'Usage: analyze --model'\n");
    writeExecutableScript(spatialRepo, "#!/bin/sh\necho 'Usage: analyze --spatial --spatial-model'\n");

    ScopedEnvVar envEngine("DEPTHSCAPE_ENGINE", nullptr);
    ScopedEnvVar envHelper("DEPTHSCAPE_SPATIAL_HELPER", nullptr);
    ScopedEnvVar envData("XDG_DATA_HOME", xdgData.toUtf8().constData());
    ScopedEnvVar envCfg("XDG_CONFIG_HOME", xdgConfig.toUtf8().constData());
    ScopedEnvVar envHome("HOME", homeDir.toUtf8().constData());

    const auto resolved = dms::depthscape::DepthscapeManager::resolveEngine();
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(resolved->path, spatialRepo.toStdString());
    EXPECT_TRUE(resolved->spatialSupported);
}

TEST(DepthscapeManagerTest, ValidateRequestRejectsOutOfRangeInputs) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString wallpaper = tmp.path() + "/wall.png";
    writeRegularFile(wallpaper, "png");

    dms::depthscape::AnalyzeRequest req;
    req.output = "DP-1";
    req.wallpaper = wallpaper.toStdString();
    req.threshold = 0.3;
    req.feather = 0.08;
    req.model = "small";
    req.spatial = true;
    req.spatialModel = "isnet-anime";

    std::string err;
    EXPECT_TRUE(dms::depthscape::DepthscapeManager::validateRequest(req, &err)) << err;

    auto bad = req;
    bad.wallpaper = "relative/wall.png";
    EXPECT_FALSE(dms::depthscape::DepthscapeManager::validateRequest(bad, &err));

    bad = req;
    bad.threshold = 1.5;
    EXPECT_FALSE(dms::depthscape::DepthscapeManager::validateRequest(bad, &err));

    bad = req;
    bad.feather = 0.6;
    EXPECT_FALSE(dms::depthscape::DepthscapeManager::validateRequest(bad, &err));

    bad = req;
    bad.spatialModel = "../bad";
    EXPECT_FALSE(dms::depthscape::DepthscapeManager::validateRequest(bad, &err));
}

TEST(DepthscapeManagerTest, SubmitSupersedesInFlightRequestAndCompletesLatestOverIpc) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString wp1 = tmp.path() + "/one.png";
    const QString wp2 = tmp.path() + "/two.png";
    writeRegularFile(wp1, "one");
    writeRegularFile(wp2, "two");

    std::mutex mu;
    std::condition_variable cv;
    bool firstStarted = false;
    bool firstCanceled = false;
    std::vector<std::string> seenWallpapers;

    dms::depthscape::DepthscapeManager mgr(
        [&](const dms::depthscape::AnalyzeRequest& req,
            const std::atomic<bool>& canceled,
            int,
            std::string* resultJsonOut,
            std::string* errOut) {
            {
                std::lock_guard lock(mu);
                seenWallpapers.push_back(req.wallpaper);
                if (seenWallpapers.size() == 1) {
                    firstStarted = true;
                    cv.notify_all();
                }
            }
            if (req.wallpaper == wp1.toStdString()) {
                for (int i = 0; i < 200; ++i) {
                    if (canceled.load()) {
                        std::lock_guard lock(mu);
                        firstCanceled = true;
                        cv.notify_all();
                        *errOut = "canceled";
                        return false;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            *resultJsonOut = R"({"maskPath":"/tmp/mask.png","width":1920,"height":1080})";
            return true;
        });

    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    const QString sockPath = tmp.path() + "/ipc.sock";
    ASSERT_TRUE(server.listen(sockPath.toStdString()));

    const std::string req1 = std::string(R"({"id":1,"method":"depthscape.analyze","params":{"output":"DP-1","wallpaper":")") +
                             wp1.toStdString() + R"(","threshold":0.3,"feather":0.08}})";
    const std::string resp1 = sendIpc(sockPath, req1);
    ASSERT_NE(resp1.find("\"result\""), std::string::npos);

    {
        std::unique_lock lock(mu);
        ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(2), [&]() { return firstStarted; }));
    }

    const std::string req2 = std::string(R"({"id":2,"method":"depthscape.analyze","params":{"output":"DP-1","wallpaper":")") +
                             wp2.toStdString() + R"(","threshold":0.4,"feather":0.1}})";
    const std::string resp2 = sendIpc(sockPath, req2);
    ASSERT_NE(resp2.find("\"result\""), std::string::npos);

    EXPECT_TRUE(QTest::qWaitFor([&]() {
        const auto st = mgr.getState();
        const auto it = st.outputs.find("DP-1");
        return it != st.outputs.end() && it->second.status == "ready" &&
               it->second.request.wallpaper == wp2.toStdString();
    }, 3000));

    {
        std::lock_guard lock(mu);
        EXPECT_TRUE(firstCanceled);
    }

    const std::string cancelResp = sendIpc(sockPath, R"({"id":3,"method":"depthscape.cancel","params":{"output":"DP-1"}})");
    ASSERT_NE(cancelResp.find("\"outputs\":{}"), std::string::npos);
    mgr.stop();
}
