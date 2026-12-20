import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const analysis = loadScript(new URL("../Services/AudioAnalysis.js", import.meta.url));

test("aggregates inactive and legacy-only demands cleanly", () => {
    const empty = analysis.aggregateDemands({
        a: { active: false, bands: 48, fps: 60, sensitivity: 150 }
    });
    assert.equal(empty.active, false);
    assert.equal(empty.count, 0);

    const legacy = analysis.aggregateDemands({
        builtin: { active: true, bands: 6, fps: 25, sensitivity: 30, legacy6: true }
    });
    assert.equal(legacy.active, true);
    assert.equal(legacy.legacyOnly, true);
    assert.equal(legacy.bands, 6);
    assert.equal(legacy.fps, 25);
    assert.equal(legacy.sensitivity, 30);
    assert.equal(legacy.needLegacy6, true);
    assert.equal(legacy.needLevels, false);
});

test("aggregates mixed built-in and plugin consumers into one high-water capture demand", () => {
    const combined = analysis.aggregateDemands({
        builtin: { active: true, bands: 6, fps: 25, sensitivity: 30, legacy6: true },
        glow: { active: true, bands: 16, fps: 30, sensitivity: 100, needLevels: true },
        visualizer: { active: true, bands: 48, fps: 60, sensitivity: 140 }
    });

    assert.equal(combined.active, true);
    assert.equal(combined.count, 3);
    assert.equal(combined.legacyOnly, false);
    assert.equal(combined.needLegacy6, true);
    assert.equal(combined.needLevels, true);
    assert.equal(combined.bands, 48);
    assert.equal(combined.fps, 60);
    assert.equal(combined.sensitivity, 140);
    assert.equal(combined.levelsSensitivity, 100);
});

test("forces at least 16 bands when a levels consumer requests fewer", () => {
    const levels = analysis.aggregateDemands({
        ring: { active: true, bands: 8, fps: 30, sensitivity: 100, needLevels: true }
    });

    assert.equal(levels.bands, 16);
    assert.equal(levels.needLevels, true);
});

test("builds distinct cava configs for legacyOnly vs shared capture", () => {
    const legacyCfg = analysis.buildCavaConfig({ active: true, legacyOnly: true, bands: 6, fps: 25, sensitivity: 30 });
    assert.ok(legacyCfg.includes("bars=6"));
    assert.ok(legacyCfg.includes("integral=90"));
    assert.ok(legacyCfg.includes("gravity=95"));

    const sharedCfg = analysis.buildCavaConfig({ active: true, legacyOnly: false, bands: 48, fps: 60, sensitivity: 120 });
    assert.ok(sharedCfg.includes("bars=48"));
    assert.ok(sharedCfg.includes("framerate=60"));
    assert.ok(sharedCfg.includes("sensitivity=120"));
    assert.ok(sharedCfg.includes("monstercat=0"));
});

test("parses ascii cava frames and rejects truncated lines", () => {
    assert.equal(analysis.parseAsciiFrame("", 6), null);
    assert.equal(analysis.parseAsciiFrame("100;200;", 4), null);
    assert.deepEqual(Array.from(analysis.parseAsciiFrame("0;500;1000;1500;", 4)), [0, 0.5, 1, 1]);
});

test("resamples bands with weighted bucket averaging and gain compensation", () => {
    const src = [0.2, 0.4, 0.6, 0.8];
    assert.deepEqual(Array.from(analysis.resampleBands(src, 4, 1)), src);
    assert.deepEqual(Array.from(analysis.resampleBands(src, 2, 1)), [0.30000000000000004, 0.7]);
    assert.deepEqual(Array.from(analysis.resampleBands([0.5, 1.0], 2, 0.5)), [0.25, 0.5]);
    assert.deepEqual(Array.from(analysis.resampleBands([], 4, 1)), [0, 0, 0, 0]);
});

test("smoothBands tracks transitions and detects silence", () => {
    const first = analysis.smoothBands([], [0.005, 0.008, 0.002], 0.5);
    assert.equal(first.silent, true);

    const hit = analysis.smoothBands([0, 0, 0], [0.8, 0.4, 0], 0.5);
    assert.equal(hit.silent, false);
    assert.deepEqual(Array.from(hit.bands), [0.4, 0.2, 0]);
});

test("scales shared capture back down to legacy 6-band sensitivity range", () => {
    const direct = analysis.stepLegacy6([0, 0, 0, 0, 0, 0], [0.1, 0.2, 0.3, 0.4, 0.5, 0.6], 30, true);
    assert.deepEqual(Array.from(direct), [100, 200, 300, 400, 500, 600]);

    const shared = analysis.stepLegacy6([0, 0, 0, 0, 0, 0], [1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1], 100, false);
    // Target is 300 (30/100 * 1000), smoothed upward from 0 at attack 0.5 -> 150.
    assert.deepEqual(Array.from(shared), [150, 150, 150, 150, 150, 150]);
});

test("computes 16-band level and onset beat with cooldown", () => {
    const state = analysis.createLevelState();
    const quiet = analysis.zeroArray(16);
    const baseline = analysis.stepLevels(state, quiet, 30);
    assert.equal(baseline.beatStrength, 0);

    const bassHit = analysis.zeroArray(16);
    bassHit[0] = 0.9;
    bassHit[1] = 0.8;
    bassHit[2] = 0.7;

    const hit = analysis.stepLevels(state, bassHit, 30);
    assert.ok(hit.beatStrength >= 0.35 && hit.beatStrength <= 1);
    assert.ok(hit.level > 0.2);

    // Next frame is inside beat cooldown so beat must not re-fire immediately.
    const nextFrame = analysis.stepLevels(state, bassHit, 30);
    assert.equal(nextFrame.beatStrength, 0);
});
