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

const geo = {
    screenH: 1080,
    sigmaMinPx: 140,
    sigmaIslandMul: 1.2,
    sigmaScreenCap: 0.45
};

test("the light pool centres beside the island's y", () => {
    const plan = plain(glow.edgePlan({ ...geo, island: { cx: 960, cy: 900, w: 400, h: 200 } }));
    assert.equal(plan.originY, 900);
});

test("the vertical falloff scales with the island height, floored and capped", () => {
    const at = h => plain(glow.edgePlan({ ...geo, island: { cx: 960, cy: 900, w: 400, h } })).sigmaAlongPx;
    assert.ok(at(50) < at(200));
    assert.equal(Math.round(at(200)), 240);
    assert.equal(Math.round(at(50)), 140);
    assert.equal(Math.round(at(1000)), 486);
});

test("no island falls back to the screen centre height", () => {
    const plan = plain(glow.edgePlan({ ...geo, island: null }));
    assert.equal(plan.originY, 540);
    assert.equal(plan.sigmaAlongPx, 140);
});

test("a stale anchor never pushes the light off-screen", () => {
    const low = plain(glow.edgePlan({ ...geo, island: { cx: 960, cy: -50, w: 400, h: 200 } }));
    const high = plain(glow.edgePlan({ ...geo, island: { cx: 960, cy: 2000, w: 400, h: 200 } }));
    assert.equal(low.originY, 0);
    assert.equal(high.originY, 1080);
});

test("shimmer rides animated bursts only", () => {
    assert.equal(plain(glow.plan({ ...timed, shimmerAmp: 0.07 })).shimmerAmp, 0.07);
    assert.equal(plain(glow.plan({ ...timed, shimmerAmp: 0.07, animated: false })).shimmerAmp, 0);
    assert.equal(plain(glow.plan({ ...timed, shimmerAmp: -1 })).shimmerAmp, 0);
});

test("five styles, each a distinct shader mechanism", () => {
    assert.deepEqual(plain(glow.styleIds()), ["shimmer", "sweep", "particles", "iridescent", "neon"]);
    for (const id of glow.styleIds()) {
        const st = plain(glow.style(id));
        assert.ok(st.file.endsWith(".frag.qsb"), id + " carries a shader file");
        assert.equal(typeof st.inhaleMul, "number");
        assert.equal(typeof st.holdMul, "number");
        assert.equal(typeof st.exhaleMul, "number");
        assert.equal(st.needsTime, true);
    }
    assert.ok(plain(glow.style("sweep")).file !== plain(glow.style("neon")).file);
});

test("an unknown style falls back to shimmer", () => {
    assert.deepEqual(plain(glow.style("junk")), plain(glow.style("shimmer")));
    assert.deepEqual(plain(glow.style(undefined)), plain(glow.style("shimmer")));
});

test("style timing multipliers reshape the animated burst only", () => {
    const swept = glow.plan({ ...timed, inhaleMul: 0.8, holdMul: 0.4, exhaleMul: 1.4 });
    assert.equal(swept.inhaleMs, Math.round(timed.inhaleMs * 0.8));
    assert.equal(swept.holdMs, Math.round(timed.holdMs * 0.4));
    assert.equal(swept.exhaleMs, Math.round(timed.exhaleMs * 1.4));

    const static_ = glow.plan({ ...timed, animated: false, exhaleMul: 2.4 });
    assert.equal(static_.inhaleMs, timed.staticMs);
    assert.equal(static_.exhaleMs, timed.staticMs);
});
