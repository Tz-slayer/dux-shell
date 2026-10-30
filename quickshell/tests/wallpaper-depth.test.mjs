import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";
import test from "node:test";

const depth = vm.createContext({});
vm.runInContext(readFileSync(new URL("../Common/WallpaperDepth.js", import.meta.url), "utf8").replace(".pragma library", ""), depth);

test("legacy globals become native values and are consumed", () => {
    const plan = depth.legacyPlan({
        modelType: "large",
        effectEnabled: true,
        threshold: 45,
        feather: 12
    });
    assert.deepEqual({ ...plan.values }, {
        model: "large",
        occlusion: true,
        threshold: 45,
        feather: 12
    });
    assert.equal(plan.consumed.length, 4);
    assert.deepEqual({ ...plan.monitors }, {});
});

test("per-display keys become overrides and keep the legacy enable key on top", () => {
    const plan = depth.legacyPlan({
        effectEnabled: true,
        effect_enabled_DP1: false,
        effectEnabled_DP1: true,
        threshold_DP1: 60,
        feather_DP2: 4
    });
    assert.equal(plan.values.occlusion, true);
    assert.equal(plan.monitors.DP1.occlusion, false);
    assert.equal(plan.monitors.DP1.threshold, 60);
    assert.equal(plan.monitors.DP2.feather, 4);
    assert.ok(plan.consumed.includes("effect_enabled_DP1"));
    assert.ok(plan.consumed.includes("effectEnabled_DP1"));
});

test("unknown keys stay in the plugin namespace", () => {
    const plan = depth.legacyPlan({ spatialEnabled: true, autoGenerate: false, threshold: 30 });
    assert.equal(plan.values.threshold, 30);
    assert.deepEqual([...plan.consumed], ["threshold"]);
});

test("models are split by what they produce", () => {
    assert.equal(depth.sourceFor("large"), "depth");
    assert.equal(depth.sourceFor("v3-large"), "depth");
    assert.equal(depth.sourceFor("birefnet"), "subject");
    assert.equal(depth.sourceFor("unknown"), "depth");

    const depthModels = [...depth.modelsFor("depth").map(model => model.id)];
    const subjectModels = [...depth.modelsFor("subject").map(model => model.id)];
    assert.deepEqual(depthModels, ["small", "base", "large", "v3-small", "v3-base", "v3-large"]);
    assert.deepEqual(subjectModels, ["birefnet-lite", "birefnet", "isnet-anime"]);
});

test("a legacy subject model stays out of the depth settings", () => {
    const plan = depth.legacyPlan({ modelType: "birefnet", threshold: 30 });
    assert.equal(plan.values.model, undefined);
    assert.deepEqual([...plan.consumed], ["threshold"]);
});

test("an absent plugin blob migrates nothing", () => {
    const plan = depth.legacyPlan(null);
    assert.deepEqual(Object.keys(plan.values), []);
    assert.deepEqual(Object.keys(plan.monitors), []);
    assert.deepEqual([...plan.consumed], []);
});
