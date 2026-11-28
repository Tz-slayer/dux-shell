import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";
import test from "node:test";

const ctx = vm.createContext({});
vm.runInContext(
    readFileSync(new URL("../Common/SettingsContext.js", import.meta.url), "utf8").replace(".pragma library", ""),
    ctx
);

const screens = [
    { name: "HDMI-1", model: "Dell U2723QE", x: 0, y: 0 },
    { name: "DP-3", model: "Dell U2723QE", x: 2560, y: 0 }
];

test("normalizeScreenName prefers explicit screen, then focused output, then first screen", () => {
    assert.equal(ctx.normalizeScreenName({ screen: screens[1] }, screens, "HDMI-1"), "DP-3");
    assert.equal(ctx.normalizeScreenName("DP-3", screens, "HDMI-1"), "DP-3");
    assert.equal(ctx.normalizeScreenName(null, screens, "DP-3"), "DP-3");
    assert.equal(ctx.normalizeScreenName({ screenName: "MISSING" }, screens, "DP-3"), "DP-3");
    assert.equal(ctx.normalizeScreenName(null, screens, "MISSING"), "HDMI-1");
    assert.equal(ctx.normalizeScreenName(null, [], "DP-3"), "");
});

test("displayNameForScreen and screenNameForDisplayName round-trip identical models by coordinates", () => {
    assert.equal(ctx.displayNameForScreen(screens[0], screens, "model"), "Dell U2723QE-0");
    assert.equal(ctx.displayNameForScreen(screens[1], screens, "model"), "Dell U2723QE-1");
    assert.equal(ctx.screenNameForDisplayName("Dell U2723QE-1", screens, "model"), "DP-3");
    assert.equal(ctx.screenNameForDisplayName("DP-3", screens, "system"), "DP-3");
    assert.equal(ctx.screenNameForDisplayName("Unknown", screens, "model"), "");
});

test("resolveBarIdForScreen skips dot bars and selects the enabled bar covering the screen", () => {
    const bars = [
        { id: "dot", dot: true, enabled: true, screenPreferences: ["all"] },
        { id: "default", enabled: true, visible: true, screenPreferences: ["HDMI-1"] },
        { id: "bar_dp3_off", enabled: false, visible: true, screenPreferences: ["DP-3"] },
        { id: "bar_dp3", enabled: true, visible: true, screenPreferences: ["DP-3"] }
    ];
    const covers = (cfg, screen) => cfg.screenPreferences.includes("all") || cfg.screenPreferences.includes(screen.name);

    assert.equal(ctx.resolveBarIdForScreen(bars, screens[1], "", covers), "bar_dp3");
    assert.equal(ctx.resolveBarIdForScreen(bars, screens[0], "bar_dp3", covers), "bar_dp3");
    assert.equal(ctx.resolveBarIdForScreen(bars, screens[1], "dot", covers), "bar_dp3");
});

test("resolveDockIdForScreen selects active dock for target screen unless preferredDockId is given", () => {
    const docks = [
        { id: "dock_hdmi", enabled: true, screenPreferences: ["HDMI-1"] },
        { id: "dock_dp3", enabled: true, screenPreferences: ["DP-3"] }
    ];
    const dockForScreen = screen => docks.find(d => d.enabled && d.screenPreferences.includes(screen.name)) ?? null;

    assert.equal(ctx.resolveDockIdForScreen(docks, screens[1], "", dockForScreen), "dock_dp3");
    assert.equal(ctx.resolveDockIdForScreen(docks, screens[1], "dock_hdmi", dockForScreen), "dock_hdmi");
});

test("remainingScreenPreferences excludes target screen when splitting shared profiles", () => {
    const inPrefs = (screen, prefs) => prefs.includes(screen.name) || prefs.includes(ctx.displayNameForScreen(screen, screens, "model"));

    assert.deepEqual(
        Array.from(ctx.remainingScreenPreferences(["all"], screens[1], screens, "system", inPrefs)),
        ["HDMI-1"]
    );
    assert.deepEqual(
        Array.from(ctx.remainingScreenPreferences(["all"], screens[1], screens, "model", inPrefs)),
        ["Dell U2723QE-0"]
    );
    assert.deepEqual(
        Array.from(ctx.singleScreenPreferences(screens[1], screens, "model")),
        ["Dell U2723QE-1"]
    );
});

test("scopeKindForPage distinguishes screen-scoped pages from global pages", () => {
    assert.equal(ctx.scopeKindForPage("personalization"), "wallpaper");
    assert.equal(ctx.scopeKindForPage("wallpaper_cycling"), "wallpaper");
    assert.equal(ctx.scopeKindForPage("dankbar_settings"), "bar");
    assert.equal(ctx.scopeKindForPage("dock_widgets"), "dock");
    assert.equal(ctx.scopeKindForPage("desktop_widgets"), "widgets");
    assert.equal(ctx.scopeKindForPage("display_config"), "displays");
    assert.equal(ctx.scopeKindForPage("display_gamma"), "");
    assert.equal(ctx.scopeKindForPage("theme"), "");
    assert.equal(ctx.scopeKindForPage("keybinds"), "");
});
