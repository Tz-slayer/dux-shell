import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";
import test from "node:test";

const settings = vm.createContext({});
vm.runInContext(readFileSync(new URL("../Common/DepthscapeSettings.js", import.meta.url), "utf8").replace(".pragma library", ""), settings);

test("global mode ignores display overrides and uses the saved global value", () => {
    const data = { effectEnabled: true, effect_enabled_DP1: false, threshold: 30, threshold_DP1: 60 };
    assert.equal(settings.resolve(data, "", "effectEnabled", false), true);
    assert.equal(settings.resolve(data, "", "threshold", 0), 30);
});

test("per-display settings preserve legacy effect key precedence and fall back to global", () => {
    const data = { effectEnabled: true, effect_enabled_DP1: false, effectEnabled_DP1: true, threshold: 30 };
    assert.equal(settings.resolve(data, "DP1", "effectEnabled", true), false);
    assert.equal(settings.resolve(data, "DP1", "threshold", 0), 30);
    assert.equal(settings.resolve(data, "DP2", "feather", 8), 8);
    assert.equal(settings.settingKey("DP1", "effectEnabled"), "effectEnabled_DP1");
    assert.equal(settings.settingKey("DP1", "modelType"), "modelType");
});
