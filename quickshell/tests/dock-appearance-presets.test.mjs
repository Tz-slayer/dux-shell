import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const config = vm.createContext({});
vm.runInContext(readFileSync(new URL("../Common/settings/DockConfig.js", import.meta.url), "utf8").replace(/^\.pragma.*$/m, ""), config);
const plain = value => JSON.parse(JSON.stringify(value));

test("unknown preset falls back to goodui defaults", () => {
    assert.equal(config.resolveAppearancePreset("unknown"), "goodui");
    assert.equal(config.resolveAppearancePreset("native"), "native");
    const [normalized] = plain(config.normalize([{ id: "d", appearancePreset: "bogus" }]));
    assert.equal(normalized.appearancePreset, "goodui");
    assert.equal(normalized.magnification, true);
    assert.equal(normalized.magnificationScale, 150);
    assert.equal(normalized.pressFeedback, true);
    assert.equal(normalized.notificationBadges, true);
});

test("native and goodui presets provide distinct recommended defaults", () => {
    const nativeDefaults = plain(config.appearancePresetDefaults("native"));
    const goodUiDefaults = plain(config.appearancePresetDefaults("goodui"));

    assert.equal(nativeDefaults.appearancePreset, "native");
    assert.equal(nativeDefaults.magnification, false);
    assert.equal(nativeDefaults.magnificationScale, 130);
    assert.equal(nativeDefaults.magnificationExpand, false);
    assert.equal(nativeDefaults.hoverLift, true);
    assert.equal(nativeDefaults.pressFeedback, false);
    assert.equal(nativeDefaults.launchBounce, false);
    assert.equal(nativeDefaults.tooltipDelayMs, 250);
    assert.equal(nativeDefaults.notificationBadges, false);
    assert.equal(nativeDefaults.notificationBadgePulse, false);

    assert.equal(goodUiDefaults.appearancePreset, "goodui");
    assert.equal(goodUiDefaults.magnification, true);
    assert.equal(goodUiDefaults.magnificationScale, 150);
    assert.equal(goodUiDefaults.magnificationProfile, "cosine");
    assert.equal(goodUiDefaults.magnificationExpand, true);
    assert.equal(goodUiDefaults.hoverLift, false);
    assert.equal(goodUiDefaults.pressFeedback, true);
    assert.equal(goodUiDefaults.launchBounce, true);
    assert.equal(goodUiDefaults.tooltipDelayMs, 120);
    assert.equal(goodUiDefaults.notificationBadges, true);
    assert.equal(goodUiDefaults.notificationBadgeStyle, "count");
    assert.equal(goodUiDefaults.notificationBadgeColor, "primary");
    assert.equal(goodUiDefaults.notificationBadgePulse, true);
});

test("normalize applies preset defaults for missing keys and bounds tooltipDelayMs and badge style", () => {
    const [nativeDock] = plain(config.normalize([{ id: "d", appearancePreset: "native", tooltipDelayMs: -50, notificationBadgeStyle: "invalid", notificationBadgeColor: "invalid" }]));
    assert.equal(nativeDock.hoverLift, true);
    assert.equal(nativeDock.pressFeedback, false);
    assert.equal(nativeDock.tooltipDelayMs, 0);
    assert.equal(nativeDock.notificationBadgeStyle, "count");
    assert.equal(nativeDock.notificationBadgeColor, "primary");

    const [dotDock] = plain(config.normalize([{ id: "d2", appearancePreset: "goodui", tooltipDelayMs: 5000, notificationBadgeStyle: "dot", notificationBadgeColor: "primaryContainer" }]));
    assert.equal(dotDock.tooltipDelayMs, 1000);
    assert.equal(dotDock.notificationBadgeStyle, "dot");
    assert.equal(dotDock.notificationBadgeColor, "primaryContainer");
});
