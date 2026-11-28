import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";
import test from "node:test";

function extractFunctions(qmlPath, names, scope) {
    const src = readFileSync(new URL(qmlPath, import.meta.url), "utf8");
    const ctx = vm.createContext(scope);
    for (const match of src.matchAll(/^    function (\w+)\([^\n]*\) \{\n[\s\S]*?^    \}/gm)) {
        if (names.includes(match[1]))
            vm.runInContext(match[0], ctx);
    }
    return ctx;
}

test("SettingsData mainDisplay resolution and per-display independence respect legacy fallback and main screen", () => {
    const saved = {};
    const screens = [{ name: "HDMI-1" }, { name: "DP-3" }];
    const SessionData = { perMonitorWallpaper: true };
    const scope = {
        mainDisplay: "",
        matugenTargetMonitor: "DP-3",
        independentThemeDisplays: {},
        ShellLayout: { realScreens: screens },
        Quickshell: { screens },
        SessionData,
        set(k, v) {
            ctx[k] = v;
            saved[k] = v;
        }
    };
    const ctx = extractFunctions(
        "../Common/SettingsData.qml",
        ["effectiveMainDisplay", "setMainDisplay", "isDisplayThemeIndependent", "setDisplayThemeIndependent"],
        scope
    );

    assert.equal(ctx.effectiveMainDisplay(screens), "DP-3");

    ctx.setMainDisplay("HDMI-1");
    assert.equal(ctx.effectiveMainDisplay(screens), "HDMI-1");
    assert.equal(saved.mainDisplay, "HDMI-1");

    // Main display is never treated as independent even if toggled in map.
    ctx.setDisplayThemeIndependent("HDMI-1", true);
    assert.equal(ctx.isDisplayThemeIndependent("HDMI-1"), false);

    // Secondary display defaults to inheriting main display, then toggles independent when perMonitorWallpaper is true.
    assert.equal(ctx.isDisplayThemeIndependent("DP-3"), false);
    ctx.setDisplayThemeIndependent("DP-3", true);
    assert.equal(ctx.isDisplayThemeIndependent("DP-3"), true);

    SessionData.perMonitorWallpaper = false;
    assert.equal(ctx.isDisplayThemeIndependent("DP-3"), false);
});

test("Theme skips allocations for inherited screens and cleanly creates/destroys per-screen palettes", () => {
    const screens = [{ name: "HDMI-1" }, { name: "DP-3" }];
    let independent = { "DP-3": false };
    let wallpaperByScreen = { "HDMI-1": "/a.png", "DP-3": "/b.png" };
    const extractCalls = [];
    const createdPalettes = [];

    const SettingsData = {
        matugenScheme: "scheme-tonal-spot",
        matugenContrast: 0,
        matugenSourceMode: "dominant",
        matugenSpec: "2021",
        matugenSeedColor: "",
        isDisplayThemeIndependent(name) {
            return name === "DP-3" && Boolean(independent[name]);
        }
    };
    const SessionData = {
        perMonitorWallpaper: true,
        isLightMode: false,
        getMonitorWallpaper(name) {
            return wallpaperByScreen[name] ?? "";
        },
        getMonitorMaterialWallpaper() {
            return { seed: "#6750A4" };
        }
    };
    const DMSService = {
        isConnected: true,
        extractMatugenPalette(params, cb) {
            extractCalls.push({ params, cb });
        }
    };

    const scope = {
        currentTheme: "dynamic",
        dynamic: "dynamic",
        matugenAvailable: true,
        matugenColors: { colors: { dark: { primary: "#111111" } } },
        stateDir: "/tmp/state",
        shellDir: "/tmp/shell",
        configDir: "/tmp/cfg",
        _screenPalettes: {},
        _screenPaletteKeys: {},
        _screenPaletteSeqs: {},
        _screenAwaitsFrame: {},
        screenPaletteRevision: 0,
        Quickshell: { screens },
        SettingsData,
        SessionData,
        VideoWallpaperService: {
            imageFor: p => p,
            framePending: () => false
        },
        DMSService,
        log: { warn() {} },
        screenPaletteComponent: {
            createObject(_parent, props) {
                const obj = {
                    screenName: props.screenName,
                    matugenColors: props.matugenColors,
                    destroyed: false,
                    destroy() {
                        this.destroyed = true;
                    }
                };
                createdPalettes.push(obj);
                return obj;
            }
        }
    };
    const ctx = extractFunctions(
        "../Common/Theme.qml",
        ["forScreen", "ofWindow", "syncAllScreenPalettes", "syncScreenPalette"],
        scope
    );
    vm.runInContext("var root = this;", ctx);

    // Inherit mode: zero objects created, zero extract IPC calls, returns root singleton.
    ctx.syncAllScreenPalettes();
    assert.equal(createdPalettes.length, 0);
    assert.equal(extractCalls.length, 0);
    assert.equal(ctx.forScreen("HDMI-1"), ctx.root);
    assert.equal(ctx.forScreen("DP-3"), ctx.root);
    assert.equal(ctx.ofWindow(null), ctx.root);

    // Enable independent palette for DP-3: creates 1 palette and extracts once.
    independent["DP-3"] = true;
    ctx.syncAllScreenPalettes();
    assert.equal(createdPalettes.length, 1);
    assert.equal(extractCalls.length, 1);
    assert.equal(extractCalls[0].params.value, "/b.png");
    const dp3Pal = ctx.forScreen("DP-3");
    assert.equal(dp3Pal, createdPalettes[0]);
    assert.equal(ctx.forScreen("HDMI-1"), ctx.root);
    assert.equal(ctx.ofWindow({ dmsPalette: dp3Pal }), dp3Pal);

    // Switching wallpaper twice: older extract response must be ignored as stale.
    wallpaperByScreen["DP-3"] = "/c.png";
    ctx.syncScreenPalette("DP-3");
    assert.equal(extractCalls.length, 2);
    extractCalls[0].cb({ result: { colors: JSON.stringify({ colors: { dark: { primary: "#222222" } } }) } });
    assert.equal(dp3Pal.matugenColors.colors.dark.primary, "#111111");
    extractCalls[1].cb({ result: { colors: JSON.stringify({ colors: { dark: { primary: "#333333" } } }) } });
    assert.equal(dp3Pal.matugenColors.colors.dark.primary, "#333333");

    // Re-running with unchanged wallpaper must skip IPC.
    ctx.syncScreenPalette("DP-3");
    assert.equal(extractCalls.length, 2);

    // Returning to inherit mode destroys DP-3 palette and returns root singleton.
    independent["DP-3"] = false;
    ctx.syncAllScreenPalettes();
    assert.equal(dp3Pal.destroyed, true);
    assert.equal(ctx.forScreen("DP-3"), ctx.root);
});
