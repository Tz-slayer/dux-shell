import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const glow = loadScript(new URL("../Common/EdgeGlowPolicy.js", import.meta.url));

// The script runs inside a vm context, so returned objects live in another
// realm; clone them into plain host objects before deep comparisons.
const plain = value => JSON.parse(JSON.stringify(value));

const focused = { focusedScreen: true, minIntervalMs: 420 };

const timed = {
    intensity: 0.6,
    animated: true,
    critical: false,
    maxPulses: 3,
    inhaleMs: 220,
    holdMs: 100,
    exhaleMs: 440,
    staticMs: 1100
};

test("only the focused screen fires", () => {
    assert.equal(glow.canFire({ ...focused, nowMs: 1000, lastFiredMs: 0 }), true);
    assert.equal(glow.canFire({ ...focused, focusedScreen: false, nowMs: 1000, lastFiredMs: 0 }), false);
});

test("the first burst fires and floods are throttled", () => {
    assert.equal(glow.canFire({ ...focused, nowMs: 1000, lastFiredMs: 0 }), true);
    assert.equal(glow.canFire({ ...focused, nowMs: 1000, lastFiredMs: 581 }), false);
    assert.equal(glow.canFire({ ...focused, nowMs: 1000, lastFiredMs: 580 }), true);
    assert.equal(glow.canFire({ ...focused, nowMs: 1000, lastFiredMs: 900 }), false);
});

test("critical breathes repeatedly, everything else once", () => {
    assert.equal(plain(glow.plan({ ...timed, critical: true })).pulses, 3);
    assert.equal(plain(glow.plan({ ...timed, critical: false })).pulses, 1);
    assert.equal(plain(glow.plan({ ...timed, critical: true, maxPulses: 1 })).pulses, 1);
});

test("an animated burst keeps the themed breath timings", () => {
    const burst = plain(glow.plan(timed));
    assert.equal(burst.inhaleMs, 220);
    assert.equal(burst.holdMs, 100);
    assert.equal(burst.exhaleMs, 440);
});

test("motion reduction and zero animation speed both fall back to one slow breath", () => {
    const reduced = plain(glow.plan({ ...timed, animated: false }));
    assert.equal(reduced.pulses, 1);
    assert.equal(reduced.holdMs, 0);
    assert.equal(reduced.inhaleMs, timed.staticMs);
    assert.equal(reduced.exhaleMs, timed.staticMs);

    const frozen = plain(glow.plan({ ...timed, inhaleMs: 0, exhaleMs: 0 }));
    assert.equal(frozen.pulses, 1);
    assert.ok(frozen.inhaleMs > 0 && frozen.exhaleMs > 0);
});

test("alpha rises with intensity and stays bounded", () => {
    const dark = plain(glow.plan({ ...timed, intensity: 0 })).alpha;
    const bright = plain(glow.plan({ ...timed, intensity: 1 })).alpha;
    const over = plain(glow.plan({ ...timed, intensity: 2 })).alpha;
    const junk = plain(glow.plan({ ...timed, intensity: undefined })).alpha;
    assert.ok(dark < bright);
    assert.equal(bright, 1);
    assert.equal(over, 1);
    assert.equal(junk, dark);
});
