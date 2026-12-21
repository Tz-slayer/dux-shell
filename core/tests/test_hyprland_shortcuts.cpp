#include "globalshortcuts/hyprland_shortcuts.hpp"

#include <gtest/gtest.h>

using namespace dms::globalshortcuts;

TEST(HyprlandShortcutsTest, MatchesOnlyTheRequestedApplicationAndSkipsRecordedShortcuts) {
    const QByteArray entries = R"([
        {"name":"org.test.alpha:mute","description":"Mute"},
        {"name":"org.test.alpha:talk","description":"Talk"},
        {"name":"org.test.beta:mute"},
        {"name":"quickshell:mute"},
        {"name":"bad\u200b:mute"}
    ])";
    const std::vector<Shortcut> request{
        {.id = "mute", .description = {}, .triggers = {"Ctrl+Alt+m"}, .preferred = {}},
        {.id = "talk", .description = {}, .triggers = {}, .preferred = {}},
    };
    const auto apps = matchHyprlandShortcuts(entries, "org.test.alpha", request);
    ASSERT_EQ(apps.size(), 1u);
    EXPECT_EQ(apps.front().id, "org.test.alpha");
    ASSERT_EQ(apps.front().shortcuts.size(), 2u);
    EXPECT_EQ(apps.front().shortcuts.front().description, "Mute");
    EXPECT_EQ(apps.front().shortcuts.front().triggers, (std::vector<std::string>{"Ctrl+Alt+m"}));
    EXPECT_TRUE(matchHyprlandShortcuts(entries, "", request).empty());
    EXPECT_EQ(matchHyprlandShortcuts(entries, "org.test.beta", request).size(), 1u);
}

TEST(HyprlandShortcutsTest, ReplacesAppBindingsAndKeepsOtherLua) {
    const QByteArray initial =
        "-- desktop shortcuts\n"
        "hl.bind(\"SUPER + T\", hl.dsp.exec_cmd(\"kitty\"))\n"
        "hl.unbind(\"CTRL + ALT + M\")\n"
        "hl.bind(\"CTRL + ALT + M\", hl.dsp.global(\"org.test.alpha:old\"))\n"
        "hl.bind(\"CTRL + ALT + N\", hl.dsp.global(\"org.test.beta:keep\"))\n";
    const App app{.id = "org.test.alpha", .shortcuts = {
        {.id = "mute", .description = "Quoted \"title\"\nnext", .triggers = {"Ctrl+Alt+m"}, .preferred = {}},
    }};
    const auto updated = replaceHyprlandShortcuts(initial, app);
    ASSERT_TRUE(updated.has_value());
    EXPECT_TRUE(updated->startsWith("-- desktop shortcuts\nhl.bind(\"SUPER + T\", hl.dsp.exec_cmd(\"kitty\"))\n"));
    EXPECT_TRUE(updated->contains("hl.dsp.global(\"org.test.beta:keep\")"));
    EXPECT_TRUE(updated->contains("hl.dsp.global(\"org.test.alpha:mute\")"));
    EXPECT_TRUE(updated->contains("description = \"Quoted \\\"title\\\" next\""));
    EXPECT_FALSE(updated->contains("org.test.alpha:old"));
    EXPECT_EQ(updated->count("hl.unbind(\"CTRL + ALT + M\")"), 1);
    const auto removed = replaceHyprlandShortcuts(*updated, App{.id = app.id, .shortcuts = {}});
    ASSERT_TRUE(removed.has_value());
    EXPECT_FALSE(removed->contains("org.test.alpha"));
    EXPECT_FALSE(removed->contains("hl.unbind(\"CTRL + ALT + M\")"));
    EXPECT_TRUE(removed->contains("org.test.beta:keep"));
}

TEST(HyprlandShortcutsTest, NormalizesPortalAccelerators) {
    EXPECT_EQ(triggerFromPortalAccelerator("<Logo>m"), "Super+m");
    EXPECT_EQ(triggerFromPortalAccelerator("CTRL+ALT+m"), "Ctrl+Alt+m");
    EXPECT_EQ(triggerFromPortalAccelerator("NUM+m"), "m");
    EXPECT_EQ(triggerFromPortalAccelerator("CTRL++"), "Ctrl++");
}
