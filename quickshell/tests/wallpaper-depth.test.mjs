import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";
import test from "node:test";

const depth = vm.createContext({});
vm.runInContext(
    readFileSync(new URL("../Common/WallpaperDepth.js", import.meta.url), "utf8").replace(".pragma library", ""),
    depth
);

test("legacyPlan migrates global and per-screen depth and spatial settings", () => {
    const plan = depth.legacyPlan({
        enabled: true,
        effectEnabled: false,
        threshold: 35,
        feather: 12,
        modelType: "base",
        spatialEnabled: true,
        spatialModel: "isnet",
        spatialTravel: 4,
        effect_enabled_DP1: true,
        effectEnabled_DP1: false,
        "effectEnabled_DP-3": true,
        "threshold_DP-3": 30,
        "feather_DP-3": 8,
        "spatialEnabled_DP-3": false,
        "spatialTravel_DP-3": 1
    });

    assert.deepEqual({ ...plan.values }, {
        occlusion: false,
        threshold: 35,
        feather: 12,
        model: "base",
        spatial: true,
        spatialModel: "isnet",
        spatialTravel: 4
    });

    assert.equal(plan.monitors.DP1.occlusion, false);
    assert.deepEqual({ ...plan.monitors["DP-3"] }, {
        occlusion: true,
        threshold: 30,
        feather: 8,
        spatial: false,
        spatialTravel: 1
    });

    assert.equal([...plan.consumed].includes("enabled"), false);
});

test("legacyPlan ignores subject modelType when migrating depth model", () => {
    const plan = depth.legacyPlan({
        modelType: "birefnet-lite",
        spatialModel: "isnet-anime"
    });
    assert.equal(plan.values.model, undefined);
    assert.equal(plan.values.spatialModel, "isnet-anime");
});

test("modelsFor partitions depth and subject models", () => {
    assert.equal(depth.sourceFor("large"), "depth");
    assert.equal(depth.sourceFor("birefnet"), "subject");
    assert.equal(depth.sourceFor("unknown"), "depth");

    const depthIds = [...depth.modelsFor("depth").map(m => m.id)];
    const subjectIds = [...depth.modelsFor("subject").map(m => m.id)];
    assert.deepEqual(depthIds, ["small", "base", "large"]);
    assert.deepEqual(subjectIds, ["isnet-anime", "isnet", "birefnet-lite", "birefnet"]);
});
