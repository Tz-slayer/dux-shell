#include "cli/cli_commands.hpp"
#include "install/installer.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QTemporaryDir>
#include <gtest/gtest.h>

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
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(infoDoc.root(), "result"), "apiVersion"), 41);

    std::ostringstream docOut, docErr;
    auto docRc = dms::cli::dispatchSubcommand({"doctor", "--json"}, {}, docOut, docErr);
    ASSERT_TRUE(docRc.has_value());
    EXPECT_EQ(*docRc, 0);
    auto docJson = dms::ipc::JsonDoc::parse(docOut.str());
    ASSERT_TRUE(docJson.valid());
    EXPECT_NE(yyjson_obj_get(docJson.root(), "qtVersion"), nullptr);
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

}  // namespace
