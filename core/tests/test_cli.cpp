#include "cli/cli_commands.hpp"
#include "iconfolders/iconfolders.hpp"
#include "cli/config_commands.hpp"
#include "install/installer.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "launcher/qtbase_runner.hpp"
#include "screenshot/screenshot_image.hpp"
#include "screenshot/screenshot_state.hpp"
#include "screenshot/screenshot_types.hpp"

#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

namespace {

TEST(CliCommandsTest, RendersQrCodeAndGeneratesDank16Palette) {
    std::ostringstream qrOut, qrErr;
    ASSERT_TRUE(dms::cli::renderQrTerminal("https://duxlabs.dev", 'M', false, qrOut));
    EXPECT_NE(qrOut.str().find("\xE2\x96"), std::string::npos);

    auto pal = dms::cli::generateDank16("#7aa2f7", false);
    EXPECT_EQ(pal.colors[0].size(), 7U);
    EXPECT_EQ(pal.colors[0][0], '#');
    EXPECT_NE(pal.colors[0], pal.colors[15]);

    std::ostringstream out, err;
    auto rc = dms::cli::dispatchSubcommand({"dank16", "#ff6b6b", "--json"}, {}, out, err);
    ASSERT_TRUE(rc.has_value());
    EXPECT_EQ(*rc, 0);
    auto doc = dms::ipc::JsonDoc::parse(out.str());
    ASSERT_TRUE(doc.valid());
    EXPECT_NE(yyjson_obj_get(doc.root(), "color4"), nullptr);
}

TEST(CliCommandsTest, DoctorAndLiveSocketPingCallAndRandr) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sock = (dir.path() + "/cli.sock").toStdString();

    dms::ipc::IpcServer server;
    ASSERT_TRUE(server.listen(sock));

    std::ostringstream pingOut, pingErr;
    auto pingRc = dms::cli::dispatchSubcommand({"ping"}, sock, pingOut, pingErr);
    ASSERT_TRUE(pingRc.has_value());
    EXPECT_EQ(*pingRc, 0);
    auto pingDoc = dms::ipc::JsonDoc::parse(pingOut.str());
    ASSERT_TRUE(pingDoc.valid());
    EXPECT_NE(yyjson_obj_get(pingDoc.root(), "result"), nullptr);

    std::ostringstream infoOut, infoErr;
    auto infoRc = dms::cli::dispatchSubcommand({"call", "getServerInfo"}, sock, infoOut, infoErr);
    ASSERT_TRUE(infoRc.has_value());
    EXPECT_EQ(*infoRc, 0);
    auto infoDoc = dms::ipc::JsonDoc::parse(infoOut.str());
    ASSERT_TRUE(infoDoc.valid());
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(infoDoc.root(), "result"), "apiVersion"), dms::ipc::kApiVersion);

    std::ostringstream docOut, docErr;
    auto docRc = dms::cli::dispatchSubcommand({"doctor", "--json"}, {}, docOut, docErr);
    ASSERT_TRUE(docRc.has_value());
    EXPECT_EQ(*docRc, 0);
    auto docJson = dms::ipc::JsonDoc::parse(docOut.str());
    ASSERT_TRUE(docJson.valid());
    EXPECT_NE(yyjson_obj_get(docJson.root(), "qtVersion"), nullptr);
    EXPECT_NE(yyjson_obj_get(docJson.root(), "libduxQtRuntime"), nullptr);
}

TEST(CliCommandsTest, RuntimeLoaderTriesEachLocationWithTheRenamedLibraryThenTheOldOne) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string exe = dir.filePath("bin").toStdString();
    ASSERT_TRUE(QDir().mkpath(QString::fromStdString(exe)));
    ASSERT_TRUE(QDir().mkpath(dir.filePath("lib")));

    const auto resolved = [](const std::string& exe) {
        return std::filesystem::path(dms::launcher::findQtBaseLibrary(exe)).lexically_normal().string();
    };

    QFile oldInLib(dir.filePath("lib/libdux-qt-base.so.0"));
    ASSERT_TRUE(oldInLib.open(QIODevice::WriteOnly));
    oldInLib.close();
    EXPECT_EQ(resolved(exe), oldInLib.fileName().toStdString());

    QFile renamed(dir.filePath("bin/libdux-qt-runtime.so.0"));
    ASSERT_TRUE(renamed.open(QIODevice::WriteOnly));
    renamed.close();
    EXPECT_EQ(resolved(exe), renamed.fileName().toStdString());
    EXPECT_TRUE(dms::launcher::qtBaseLibraryAvailable(exe));

    ASSERT_TRUE(QFile::remove(renamed.fileName()));
    QFile old(dir.filePath("bin/libdux-qt-base.so.0"));
    ASSERT_TRUE(old.open(QIODevice::WriteOnly));
    old.close();
    EXPECT_EQ(resolved(exe), old.fileName().toStdString());
}

TEST(CliCommandsTest, QsEnvironmentPutsTheGivenShellDirBeforeTheInheritedImportPath) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ASSERT_TRUE(QDir().mkpath(dir.filePath("native")));
    const std::string shell = dir.path().toStdString();
    std::vector<char> shellArg(shell.begin(), shell.end());
    shellArg.push_back('\0');
    char name[] = "qs";
    char flag[] = "--path";
    char inherited[] = "/inherited";
    char* argv[] = {name, flag, shellArg.data(), nullptr};
    ::setenv("QML_IMPORT_PATH", inherited, 1);

    dms::launcher::prepareQsEnvironment(3, argv);

    EXPECT_EQ(std::string(std::getenv("QML_IMPORT_PATH")), shell + ':' + dir.filePath("native").toStdString() + ":/inherited");
}

TEST(CliCommandsTest, CompletionsColorKeybindsWindowrulesAndInstaller) {
    std::ostringstream bashOut, err;
    auto compRc = dms::cli::dispatchSubcommand({"completion", "bash"}, {}, bashOut, err);
    ASSERT_TRUE(compRc.has_value());
    EXPECT_EQ(*compRc, 0);
    EXPECT_NE(bashOut.str().find("complete -F"), std::string::npos);

    std::ostringstream colOut;
    auto colRc = dms::cli::dispatchSubcommand({"color", "#112233", "--json"}, {}, colOut, err);
    ASSERT_TRUE(colRc.has_value());
    EXPECT_EQ(*colRc, 0);
    auto colDoc = dms::ipc::JsonDoc::parse(colOut.str());
    ASSERT_TRUE(colDoc.valid());
    EXPECT_EQ(dms::ipc::json::getStr(colDoc.root(), "rgb"), "17 34 51");

    std::ostringstream wrOut;
    auto wrRc = dms::cli::dispatchSubcommand({"windowrules", "list", "niri"}, {}, wrOut, err);
    ASSERT_TRUE(wrRc.has_value());
    EXPECT_EQ(*wrRc, 0);
    auto wrDoc = dms::ipc::JsonDoc::parse(wrOut.str());
    ASSERT_TRUE(wrDoc.valid());
    EXPECT_EQ(dms::ipc::json::getStr(wrDoc.root(), "compositor"), "niri");

    // Installer validation: headless-only flags without --compositor/--term must fail
    dms::install::InstallOptions badOpts;
    int parseRc = 0;
    std::ostringstream instOut, instErr;
    EXPECT_FALSE(dms::install::parseInstallArgs({"--yes"}, badOpts, parseRc, instOut, instErr));
    EXPECT_EQ(parseRc, 1);

    // Valid headless options + dry-run plan
    dms::install::InstallOptions okOpts;
    EXPECT_TRUE(dms::install::parseInstallArgs(
        {"--compositor", "niri", "--term", "ghostty", "--all-features", "--dry-run", "-y"},
        okOpts,
        parseRc,
        instOut,
        instErr));
    const auto pkgs = dms::install::buildPackageList(dms::install::detectDistroProfile(), okOpts);
    EXPECT_NE(std::find(pkgs.begin(), pkgs.end(), "niri"), pkgs.end());
    EXPECT_NE(std::find(pkgs.begin(), pkgs.end(), "ghostty"), pkgs.end());
    EXPECT_NE(std::find(pkgs.begin(), pkgs.end(), "dux-greeter"), pkgs.end());

    // Reject running duxinstall as root (uid 0), accept non-root dry-run
    std::istringstream emptyIn;
    EXPECT_EQ(dms::install::runInstaller(okOpts, emptyIn, instOut, instErr, 0), 1);
    EXPECT_EQ(dms::install::runInstaller(okOpts, emptyIn, instOut, instErr, 1000), 0);
}

TEST(CliCommandsTest, QuickshellIpcTargetDiscoveryAndDisplayScoping) {
    EXPECT_FALSE(dms::cli::hasQuickshellTargetArg({"ipc", "call", "spotlight", "toggle"}));
    EXPECT_FALSE(dms::cli::hasQuickshellTargetArg({"ipc", "show"}));
    EXPECT_TRUE(dms::cli::hasQuickshellTargetArg({"ipc", "--pid", "712805", "call", "spotlight", "toggle"}));
    EXPECT_TRUE(dms::cli::hasQuickshellTargetArg({"ipc", "-p", "/tmp/shell", "show"}));
    EXPECT_TRUE(dms::cli::hasQuickshellTargetArg({"ipc", "--id=abc", "show"}));

    EXPECT_EQ(
        dms::cli::buildQuickshellIpcArgs({"ipc", "call", "spotlight", "toggle"}, 712805, "/fallback/qs"),
        (std::vector<std::string>{"ipc", "--pid", "712805", "call", "spotlight", "toggle"}));
    EXPECT_EQ(
        dms::cli::buildQuickshellIpcArgs({"ipc", "call", "spotlight", "toggle"}, std::nullopt, "/fallback/qs"),
        (std::vector<std::string>{"ipc", "-p", "/fallback/qs", "call", "spotlight", "toggle"}));
    EXPECT_EQ(
        dms::cli::buildQuickshellIpcArgs({"ipc", "-p", "/explicit", "show"}, 712805, "/fallback/qs"),
        (std::vector<std::string>{"ipc", "-p", "/explicit", "show"}));

    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString rtDir = tmp.path() + "/rt";
    const QString procRoot = tmp.path() + "/proc";

    auto makeNullFile = [](const QString& path, const std::vector<std::string>& items) {
        std::ofstream f(path.toStdString(), std::ios::binary);
        for (const auto& it : items) {
            f.write(it.data(), static_cast<std::streamsize>(it.size()));
            f.put('\0');
        }
    };
    auto addFakeProc = [&](int pid,
                           int ppid,
                           const std::string& parentComm,
                           const std::vector<std::string>& cmdline,
                           const std::string& display,
                           QLocalServer* sockServer) {
        const QString pDir = procRoot + "/" + QString::number(pid);
        const QString ppDir = procRoot + "/" + QString::number(ppid);
        ASSERT_TRUE(QDir().mkpath(pDir));
        ASSERT_TRUE(QDir().mkpath(ppDir));
        {
            std::ofstream comm(ppDir.toStdString() + "/comm");
            comm << parentComm << "\n";
        }
        {
            std::ofstream st(pDir.toStdString() + "/status");
            st << "Name:\tqs\nPPid:\t" << ppid << "\n";
        }
        makeNullFile(pDir + "/cmdline", cmdline);
        makeNullFile(pDir + "/environ", {"WAYLAND_DISPLAY=" + display});

        const QString byPid = rtDir + "/quickshell/by-pid/" + QString::number(pid);
        ASSERT_TRUE(QDir().mkpath(byPid));
        if (sockServer != nullptr) {
            ASSERT_TRUE(sockServer->listen(byPid + "/ipc.sock"));
        }
    };

    // Unrelated qs instance (e.g. dfiles-shell), higher PID 500 on wayland-1 -> must be ignored.
    QLocalServer srvUnrelated;
    addFakeProc(500, 10, "dfiles", {"qs", "-p", "/run/user/1000/dfiles-shell/x"}, "wayland-1", &srvUnrelated);

    // Host DMS instance via `dms qs`, PID 303 on wayland-1.
    QLocalServer srvHost;
    addFakeProc(303, 300, "dms", {"/usr/bin/dms", "qs", "-p", "/opt/dms/quickshell"}, "wayland-1", &srvHost);

    // Nested seat DMS instance via `--qs-child` (`qs` child of `dms`), PID 202 on wayland-2.
    QLocalServer srvSeat;
    addFakeProc(202, 200, "dms", {"qs", "-p", "/worktree/quickshell"}, "wayland-2", &srvSeat);

    // Stale registration without ipc.sock -> must be ignored.
    addFakeProc(404, 400, "dms", {"/usr/bin/dms", "qs", "-p", "/opt/dms/quickshell"}, "wayland-2", nullptr);

    const auto hostPid =
        dms::cli::discoverQuickshellUiPid(rtDir.toStdString(), "wayland-1", {}, procRoot.toStdString());
    ASSERT_TRUE(hostPid.has_value());
    EXPECT_EQ(*hostPid, 303);

    const auto seatPid =
        dms::cli::discoverQuickshellUiPid(rtDir.toStdString(), "wayland-2", {}, procRoot.toStdString());
    ASSERT_TRUE(seatPid.has_value());
    EXPECT_EQ(*seatPid, 202);
}

TEST(CliCommandsTest, ScreenshotFinishTrimsFractionalScalePadding) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto filePath = dir.filePath("capture.ppm");
    dms::screenshot::ImageBuffer source{.width = 3, .height = 2,
        .rgba = {1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255,
                 10, 11, 12, 255, 13, 14, 15, 255, 16, 17, 18, 255}};
    std::string writeError;
    ASSERT_TRUE(dms::screenshot::writeImageToFile(
        source, filePath.toStdString(), dms::screenshot::Format::Ppm, 90, writeError)) << writeError;

    std::ostringstream output, errors;
    EXPECT_EQ(dms::cli::dispatchSubcommand(
        {"screenshot", "finish", "confirm", filePath.toStdString(), "--size=2,2", "--format=ppm", "--stdout"},
        {}, output, errors), std::optional<int>{0}) << errors.str();
    const std::string expected = "P6\n2 2\n255\n" + std::string("\x01\x02\x03\x04\x05\x06\x0a\x0b\x0c\x0d\x0e\x0f", 12);
    EXPECT_EQ(output.str(), expected);
    EXPECT_FALSE(QFile::exists(filePath));
}

TEST(CliCommandsTest, ScreenshotFinishRejectsInvalidTrimBeforeReadingCapture) {
    for (const auto* size : {"0,1", "-1,2", "1", "2,2,2", "2px,3"}) {
        dms::screenshot::ScreenshotOptions opts;
        std::string error;
        EXPECT_FALSE(dms::screenshot::parseScreenshotArgs(
            {"screenshot", "finish", "confirm", "capture.ppm", std::string("--size=") + size}, opts, error));
        EXPECT_NE(error.find("width,height"), std::string::npos);
    }
}

TEST(CliCommandsTest, ScreenshotArgsPixelsAndState) {
    dms::screenshot::ScreenshotOptions opts;
    std::string err;
    ASSERT_TRUE(dms::screenshot::parseScreenshotArgs(
        {"screenshot", "region", "--no-clipboard", "--dir", "/tmp", "--filename", "cap.png",
         "--format", "png", "--cursor", "on", "--no-notify", "--json", "--no-confirm", "--reset", "--hud", "2"},
        opts,
        err))
        << err;
    EXPECT_EQ(opts.mode, dms::screenshot::Mode::Region);
    EXPECT_FALSE(opts.clipboard);
    EXPECT_EQ(opts.outputDir, "/tmp");
    EXPECT_EQ(opts.filename, "cap.png");
    EXPECT_EQ(opts.format, dms::screenshot::Format::Png);
    EXPECT_TRUE(opts.cursor);
    EXPECT_FALSE(opts.notify);
    EXPECT_TRUE(opts.json);
    EXPECT_TRUE(opts.noConfirm);
    EXPECT_TRUE(opts.reset);
    EXPECT_EQ(opts.hud, "2");

    // 2x2 BGRA (WL_SHM_FORMAT_ARGB8888 = 0) with yInverted=true -> top-down RGBA
    const uint8_t raw[16] = {
        // row 0 (bottom when yInverted): (10,20,30,255), (40,50,60,255)
        30, 20, 10, 255, 60, 50, 40, 255,
        // row 1 (top when yInverted): (200,100,50,255), (1,2,3,255)
        50, 100, 200, 255, 3, 2, 1, 255,
    };
    const auto img = dms::screenshot::normalizeShmPixels(raw, 2, 2, 8, 0 /*ARGB8888*/, true);
    ASSERT_TRUE(img.valid());
    EXPECT_EQ(img.rgba[0], 200);
    EXPECT_EQ(img.rgba[1], 100);
    EXPECT_EQ(img.rgba[2], 50);
    EXPECT_EQ(img.rgba[8], 10);

    const auto cropped = dms::screenshot::cropImage(img, 1, 0, 1, 1);
    ASSERT_EQ(cropped.width, 1);
    ASSERT_EQ(cropped.height, 1);
    EXPECT_EQ(cropped.rgba[0], 1);
    EXPECT_EQ(cropped.rgba[1], 2);
    EXPECT_EQ(cropped.rgba[2], 3);

    // 2x3 raw buffer captured under WL_OUTPUT_TRANSFORM_270 (3) and WL_OUTPUT_TRANSFORM_90 (1).
    // Upright 3x2 pixels have R channel [10,20,30 / 40,50,60].
    auto makeBuffer = [](int w, int h, std::initializer_list<uint8_t> reds) {
        dms::screenshot::ImageBuffer b;
        b.width = w;
        b.height = h;
        b.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4U, 255);
        int i = 0;
        for (uint8_t r : reds) {
            b.rgba[static_cast<size_t>(i) * 4U] = r;
            ++i;
        }
        return b;
    };
    const auto expectUpright = [&](const dms::screenshot::ImageBuffer& out) {
        ASSERT_EQ(out.width, 3);
        ASSERT_EQ(out.height, 2);
        const uint8_t expected[6] = {10, 20, 30, 40, 50, 60};
        for (int i = 0; i < 6; ++i) {
            EXPECT_EQ(out.rgba[static_cast<size_t>(i) * 4U], expected[i]);
        }
    };
    // Physical 270 CCW (90 CW) of [10,20,30 / 40,50,60]: [40,10 / 50,20 / 60,30]
    expectUpright(dms::screenshot::applyInverseTransform(makeBuffer(2, 3, {40, 10, 50, 20, 60, 30}), 3));
    // Physical 90 CCW of [10,20,30 / 40,50,60]: [30,60 / 20,50 / 10,40]
    expectUpright(dms::screenshot::applyInverseTransform(makeBuffer(2, 3, {30, 60, 20, 50, 10, 40}), 1));
    // Physical 180 of [10,20,30 / 40,50,60]: [60,50,40 / 30,20,10]
    expectUpright(dms::screenshot::applyInverseTransform(makeBuffer(3, 2, {60, 50, 40, 30, 20, 10}), 2));

    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const std::string pngPath = (tmp.path() + "/out.png").toStdString();
    ASSERT_TRUE(dms::screenshot::writeImageToFile(img, pngPath, dms::screenshot::Format::Png, 90, err)) << err;
    dms::screenshot::ImageBuffer decoded;
    ASSERT_TRUE(dms::screenshot::decodePngFile(pngPath, decoded, err)) << err;
    EXPECT_EQ(decoded.width, 2);
    EXPECT_EQ(decoded.height, 2);
    EXPECT_EQ(decoded.rgba[0], 200);

    std::vector<uint8_t> jpgBytes;
    ASSERT_TRUE(
        dms::screenshot::encodeImageBytes(img, dms::screenshot::Format::Jpeg, 85, jpgBytes, err))
        << err;
    ASSERT_GT(jpgBytes.size(), 10U);
    EXPECT_EQ(jpgBytes[0], 0xFF);
    EXPECT_EQ(jpgBytes[1], 0xD8);

    const std::string statePath = (tmp.path() + "/last_region.json").toStdString();
    const dms::screenshot::Region reg{2560, 120, 640, 480, "DP-3"};
    ASSERT_TRUE(dms::screenshot::saveLastRegion(statePath, reg));
    const auto loaded = dms::screenshot::loadLastRegion(statePath);
    EXPECT_EQ(loaded.x, 2560);
    EXPECT_EQ(loaded.y, 120);
    EXPECT_EQ(loaded.width, 640);
    EXPECT_EQ(loaded.height, 480);
    EXPECT_EQ(loaded.output, "DP-3");
    ASSERT_TRUE(dms::screenshot::resetLastRegion(statePath));
    EXPECT_TRUE(dms::screenshot::loadLastRegion(statePath).isEmpty());

    // Verify notify/clipboard flag validation paths match Go CLI compatibility.
    std::ostringstream nOut, nErr;
    EXPECT_EQ(
        dms::cli::dispatchSubcommand(
            {"notify", "--app", "Quick Capture", "--timeout", "5000", "--file", "/tmp/a.png", "-A", "open=Open", "Title"},
            "",
            nOut,
            nErr),
        std::optional<int>{2});
    EXPECT_NE(nErr.str().find("--file and --action cannot be combined"), std::string::npos);

    std::ostringstream cOut, cErr;
    EXPECT_EQ(dms::cli::dispatchSubcommand({"cl", "copy", "--bogus-flag"}, "", cOut, cErr), std::optional<int>{2});
}

struct EnvGuard {
    std::string name;
    std::optional<std::string> prev;
    explicit EnvGuard(std::string n) : name(std::move(n)) {
        if (const char* v = std::getenv(name.c_str()); v != nullptr) {
            prev = v;
        }
    }
    ~EnvGuard() {
        if (prev.has_value()) {
            ::setenv(name.c_str(), prev->c_str(), 1);
        } else {
            ::unsetenv(name.c_str());
        }
    }
};

TEST(CliCommandsTest, AutostartEntriesRespectXdgPrecedenceAndKeepLiteralArguments) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ASSERT_TRUE(QDir(dir.path()).mkpath("user/autostart"));
    ASSERT_TRUE(QDir(dir.path()).mkpath("system/autostart"));
    const auto write = [&](const QString& path, const QByteArray& content) {
        QFile file(dir.filePath(path));
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        ASSERT_EQ(file.write(content), content.size());
    };
    write("system/autostart/disabled.desktop", "[Desktop Entry]\nType=Application\nExec=/bin/true\n");
    write("user/autostart/disabled.desktop", "[Desktop Entry]\nHidden=true\n");
    write("system/autostart/other.desktop", "[Desktop Entry]\nType=Application\nOnlyShowIn=KDE;\nExec=/bin/true\n");
    write("system/autostart/wrong-tryexec.desktop", "[Desktop Entry]\nType=Application\nTryExec=/no/such/bin\nExec=/bin/true\n");
    write("system/autostart/run.desktop",
          "[Desktop Entry]\nType=Application\nName=Test\\sApp\nPath=/tmp\nOnlyShowIn=niri;\n"
          "Exec=/bin/echo 'one word' %U 100%% '$(literal)'\n"
          "[Desktop Action Other]\nExec=/bin/false\n");

    EnvGuard configHome("XDG_CONFIG_HOME");
    EnvGuard configDirs("XDG_CONFIG_DIRS");
    EnvGuard desktop("XDG_CURRENT_DESKTOP");
    qputenv("XDG_CONFIG_HOME", dir.filePath("user").toUtf8());
    qputenv("XDG_CONFIG_DIRS", dir.filePath("system").toUtf8());
    qputenv("XDG_CURRENT_DESKTOP", "niri");

    std::ostringstream output, errors;
    ASSERT_EQ(dms::cli::dispatchSubcommand({"autostart", "entries", "--json"}, {}, output, errors),
              std::optional<int>{0}) << errors.str();
    const auto json = dms::ipc::JsonDoc::parse(output.str());
    ASSERT_TRUE(json.valid());
    ASSERT_EQ(yyjson_arr_size(json.root()), 1U);
    auto* entry = yyjson_arr_get(json.root(), 0);
    EXPECT_EQ(dms::ipc::json::getStr(entry, "id"), "run");
    EXPECT_EQ(dms::ipc::json::getStr(entry, "name"), "Test App");
    EXPECT_EQ(dms::ipc::json::getStr(entry, "workingDirectory"), "/tmp");
    const auto* argv = yyjson_obj_get(entry, "command");
    ASSERT_EQ(yyjson_arr_size(argv), 4U);
    EXPECT_STREQ(yyjson_get_str(yyjson_arr_get(argv, 1)), "one word");
    EXPECT_STREQ(yyjson_get_str(yyjson_arr_get(argv, 2)), "100%");
    EXPECT_STREQ(yyjson_get_str(yyjson_arr_get(argv, 3)), "$(literal)");
}


TEST(CliCommandsTest, PrepareShellEnvironmentSetsDefaultLaunchPrefixForSession) {
    EnvGuard pathGuard("PATH");
    EnvGuard prefixGuard("DMS_DEFAULT_LAUNCH_PREFIX");
    EnvGuard sockGuard("DMS_SOCKET");
    EnvGuard shellGuard("DMS_SHELL_DIR");
    EnvGuard importGuard("QML_IMPORT_PATH");

    QTemporaryDir binDir;
    ASSERT_TRUE(binDir.isValid());
    const QString fakeSystemdRun = binDir.path() + "/systemd-run";
    {
        QFile f(fakeSystemdRun);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        ASSERT_GE(f.write("#!/bin/sh\nexit 0\n"), 0);
        ASSERT_TRUE(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }

    QTemporaryDir emptyBinDir;
    ASSERT_TRUE(emptyBinDir.isValid());

    dms::launcher::LaunchOptions opts;
    opts.socketPath = "/tmp/test-dms.sock";

    // Non-session runs must not inject systemd-run wrapper.
    ::setenv("PATH", binDir.path().toUtf8().constData(), 1);
    ::unsetenv("DMS_DEFAULT_LAUNCH_PREFIX");
    opts.sessionManaged = false;
    dms::launcher::prepareShellEnvironment(opts, "", "");
    EXPECT_EQ(std::getenv("DMS_DEFAULT_LAUNCH_PREFIX"), nullptr);
    EXPECT_STREQ(std::getenv("DMS_SOCKET"), "/tmp/test-dms.sock");

    // Session runs inject systemd-run --user --scope when systemd-run is in PATH.
    opts.sessionManaged = true;
    dms::launcher::prepareShellEnvironment(opts, "", "");
    EXPECT_STREQ(std::getenv("DMS_DEFAULT_LAUNCH_PREFIX"), "systemd-run --user --scope");

    // Explicit non-empty override must be preserved.
    ::setenv("DMS_DEFAULT_LAUNCH_PREFIX", "uwsm app --", 1);
    dms::launcher::prepareShellEnvironment(opts, "", "");
    EXPECT_STREQ(std::getenv("DMS_DEFAULT_LAUNCH_PREFIX"), "uwsm app --");

    // Without systemd-run in PATH, do not inject anything.
    ::setenv("PATH", emptyBinDir.path().toUtf8().constData(), 1);
    ::unsetenv("DMS_DEFAULT_LAUNCH_PREFIX");
    dms::launcher::prepareShellEnvironment(opts, "", "");
    EXPECT_EQ(std::getenv("DMS_DEFAULT_LAUNCH_PREFIX"), nullptr);
}

TEST(CliCommandsTest, ConfigResolveIncludeWalksCompositorConfigs) {
    const auto write = [](const QString& path, const QByteArray& content) {
        QFile f(path);
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        EXPECT_GE(f.write(content), 0);
    };
    const auto statusOf = [&](const char* compositor, const char* filename, const std::string& root) {
        return dms::cli::resolveInclude(compositor, filename, root);
    };

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.path();
    for (const QString& sub : {QStringLiteral("niri/dms"), QStringLiteral("hypr/dms"), QStringLiteral("mango/dms"), QStringLiteral("parts")})
        ASSERT_TRUE(QDir(root).mkpath(sub));

    // niri: fragment present but unreferenced, commented include does not count.
    write(root + "/niri/dms/outputs.kdl", "output \"DP-1\" {}\n");
    write(root + "/niri/config.kdl", "// include \"dms/outputs.kdl\"\n");
    auto st = statusOf("niri", "outputs.kdl", root.toStdString());
    EXPECT_TRUE(st.exists);
    EXPECT_FALSE(st.included);

    write(root + "/niri/config.kdl", "include \"dms/outputs.kdl\"\n");
    st = statusOf("niri", "outputs.kdl", root.toStdString());
    EXPECT_TRUE(st.included);

    // niri: transitive include through sibling files, ~ and relative path resolution.
    {
        QFile f(root + "/parts/a.kdl");
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        ASSERT_GE(f.write(QByteArrayLiteral("include \"~/parts/b.kdl\"\n")), 0);
    }
    {
        QFile f(root + "/parts/b.kdl");
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        ASSERT_GE(f.write("include \"" + root.toUtf8() + "/niri/dms/outputs.kdl\"\n"), 0);
    }
    {
        EnvGuard homeGuard("HOME");
        ::setenv("HOME", root.toUtf8().constData(), 1);
        write(root + "/niri/config.kdl", "include \"../parts/a.kdl\"\n");
        st = statusOf("niri", "outputs.kdl", root.toStdString());
    }
    EXPECT_TRUE(st.included);

    // niri: missing fragment and missing main config.
    st = statusOf("niri", "binds.kdl", root.toStdString());
    EXPECT_FALSE(st.exists);
    EXPECT_FALSE(st.included);

    // hyprland: require chain with comments and single quotes.
    write(root + "/hypr/dms/binds.lua", "dms.bind()\n");
    write(root + "/hypr/dms/binds-user.lua", "dms.bindUser()\n");
    write(root + "/hypr/extra.lua", "require('dms.binds-user')\n");
    write(root + "/hypr/hyprland.lua", "-- require(\"dms.binds\")\nrequire(\"dms.binds\")\nrequire(\"extra\")\n");
    st = statusOf("hyprland", "binds.lua", root.toStdString());
    EXPECT_TRUE(st.exists);
    EXPECT_TRUE(st.included);
    st = statusOf("hyprland", "binds-user.lua", root.toStdString());
    EXPECT_TRUE(st.included);

    // mangowc: conf source, nested source, var expansion; commented TOML source does not count.
    write(root + "/mango/dms/outputs.conf", "tile=false\n");
    write(root + "/mango/extra.conf", "source=./dms/outputs.conf\n");
    {
        QFile f(root + "/mango/config.conf");
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        const QByteArray body = "var=scr," + root.toUtf8() + "/mango\nsource=./extra.conf\nsource=${scr}/dms/outputs.conf\n";
        ASSERT_GE(f.write(body), 0);
    }
    st = statusOf("mangowc", "outputs.conf", root.toStdString());
    EXPECT_TRUE(st.exists);
    EXPECT_TRUE(st.included);

    QFile::remove(root + "/mango/config.conf");
    write(root + "/mango/config.toml", "[global]\n# source = \"./dms/outputs.conf\"\n");
    st = statusOf("mango", "outputs.conf", root.toStdString());
    EXPECT_FALSE(st.included);

    write(root + "/mango/config.toml", "[global]\nsource = \"./dms/outputs.conf\"\n# source = \"./other.conf\"\n");
    st = statusOf("mango", "outputs.conf", root.toStdString());
    EXPECT_TRUE(st.included);

    // CLI end-to-end: JSON output, arg validation, unknown compositor.
    EnvGuard xdgGuard("XDG_CONFIG_HOME");
    EnvGuard homeGuard("HOME");
    ::setenv("XDG_CONFIG_HOME", root.toUtf8().constData(), 1);
    ::setenv("HOME", root.toUtf8().constData(), 1);
    std::ostringstream incOut, incErr;
    auto rc = dms::cli::dispatchSubcommand({"config", "resolve-include", "niri", "outputs.kdl"}, {}, incOut, incErr);
    ASSERT_TRUE(rc.has_value());
    EXPECT_EQ(*rc, 0);
    auto doc = dms::ipc::JsonDoc::parse(incOut.str());
    ASSERT_TRUE(doc.valid());
    EXPECT_TRUE(yyjson_get_bool(yyjson_obj_get(doc.root(), "exists")));
    EXPECT_TRUE(yyjson_get_bool(yyjson_obj_get(doc.root(), "included")));

    std::ostringstream badOut, badErr;
    EXPECT_EQ(dms::cli::dispatchSubcommand({"config", "resolve-include", "sway", "outputs.kdl"}, {}, badOut, badErr), std::optional<int>{1});
    std::ostringstream usageOut, usageErr;
    EXPECT_EQ(dms::cli::dispatchSubcommand({"config", "resolve-include"}, {}, usageOut, usageErr), std::optional<int>{2});
}

}  // namespace

TEST(IconFoldersTest, ReadsDistinctNominalCursorSizesAndLeavesHyprcursorContinuous) {
    QTemporaryDir dir;
    const auto previous = qgetenv("XDG_DATA_HOME");
    struct Restore { QByteArray previous; ~Restore() {
        if (previous.isNull()) qunsetenv("XDG_DATA_HOME"); else qputenv("XDG_DATA_HOME", previous);
    }} restore{previous};
    qputenv("XDG_DATA_HOME", dir.path().toUtf8());
    const auto theme = dir.path() + "/icons/dms-test-cursor";
    ASSERT_TRUE(QDir().mkpath(theme + "/cursors"));
    QByteArray data;
    auto append = [&data](uint32_t value) {
        for (int i = 0; i < 4; ++i) data.append(static_cast<char>((value >> (8 * i)) & 255));
    };
    for (uint32_t value : {0x72756358U, 16U, 1U, 4U}) append(value);
    for (uint32_t size : {48U, 24U, 48U, 0U}) {
        append(0xfffd0002U); append(size); append(64U);
    }
    QFile cursor(theme + "/cursors/left_ptr");
    ASSERT_TRUE(cursor.open(QIODevice::WriteOnly));
    ASSERT_EQ(cursor.write(data), data.size());
    cursor.close();
    auto find = [](const auto& cursors) {
        for (const auto& item : cursors) if (item.name == "dms-test-cursor") return item.sizes;
        return std::vector<int>{};
    };
    EXPECT_EQ(find(dms::iconfolders::listCursors({})), (std::vector<int>{24, 48}));
    ASSERT_TRUE(QDir().mkpath(theme + "/hyprcursors"));
    EXPECT_TRUE(find(dms::iconfolders::listCursors({})).empty());
}

TEST(IconFoldersTest, UsesUserLocalGeneratorOrKeepsExistingDuxTheme) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QByteArray home = dir.path().toUtf8();
    const auto cleanupEnv = [](const char* key, const QByteArray& previous) {
        if (previous.isNull()) qunsetenv(key); else qputenv(key, previous);
    };
    struct Restore {
        QByteArray home = qgetenv("HOME"), data = qgetenv("XDG_DATA_HOME"), path = qgetenv("PATH");
        void (*restore)(const char*, const QByteArray&);
        ~Restore() {
            restore("HOME", home);
            restore("XDG_DATA_HOME", data);
            restore("PATH", path);
        }
    } restore{.restore = cleanupEnv};
    qputenv("HOME", home);
    qputenv("XDG_DATA_HOME", home);
    qputenv("PATH", home + "/no-path");
    const auto generatorDir = dir.filePath(".local/bin");
    ASSERT_TRUE(QDir().mkpath(generatorDir));
    QFile generator(generatorDir + "/dux-icons");
    ASSERT_TRUE(generator.open(QIODevice::WriteOnly));
    generator.close();
    ASSERT_TRUE(generator.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    dms::iconfolders::Options options;
    options.iconTheme = "dux-icons";
    options.stateDir = home.toStdString();
    ASSERT_TRUE(dms::iconfolders::probeTheme(options).supported);
    ASSERT_TRUE(generator.remove());

    const std::filesystem::path root(home.toStdString());
    const auto theme = root / "icons" / "dux-icons-dms-ababacab";
    std::filesystem::create_directories(theme);
    std::ofstream(theme / "index.theme") << "[Icon Theme]\nName=Dux Icons\n";
    std::ofstream(root / "icon-folders.json") <<
        R"({"base":"dux-icons","applied":"dux-icons-dms-ababacab","key":"previous","bare":true})";
    EXPECT_EQ(dms::iconfolders::probeTheme(options).code, "self-colored");
    dms::iconfolders::ApplyState result;
    std::string error;
    ASSERT_TRUE(dms::iconfolders::runIconFolders(options, false, result, error)) << error;
    EXPECT_EQ(result.dir, theme.string());
    EXPECT_EQ(result.applied, "dux-icons-dms-ababacab");
    EXPECT_TRUE(result.bare);
}
