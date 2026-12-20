.pragma library

function clampBands(value, fallback = 16) {
    const n = Number(value);
    if (!isFinite(n) || n <= 0)
        return fallback;
    return Math.max(4, Math.min(128, Math.round(n)));
}

function clampFps(value, fallback = 30) {
    const n = Number(value);
    if (!isFinite(n) || n <= 0)
        return fallback;
    return Math.max(10, Math.min(60, Math.round(n)));
}

function clampSensitivity(value, fallback = 100) {
    const n = Number(value);
    if (!isFinite(n) || n <= 0)
        return fallback;
    return Math.max(10, Math.min(300, Math.round(n)));
}

function clampNoiseReduction(value, fallback = 80) {
    const n = Number(value);
    if (!isFinite(n))
        return fallback;
    return Math.max(0, Math.min(100, Math.round(n)));
}

function zeroArray(count) {
    const out = [];
    for (let i = 0; i < count; i++)
        out.push(0);
    return out;
}

function aggregateDemands(consumers) {
    const entries = [];
    if (consumers) {
        const list = Array.isArray(consumers) ? consumers : Object.values(consumers);
        for (let i = 0; i < list.length; i++) {
            const c = list[i];
            if (!c || c.active === false)
                continue;
            entries.push({
                bands: clampBands(c.bands, c.legacy6 ? 6 : 16),
                fps: clampFps(c.fps, c.legacy6 ? 25 : 30),
                sensitivity: clampSensitivity(c.sensitivity, c.legacy6 ? 30 : 100),
                legacy6: !!c.legacy6,
                needLevels: !!c.needLevels
            });
        }
    }

    if (entries.length === 0) {
        return {
            active: false,
            count: 0,
            bands: 6,
            fps: 25,
            sensitivity: 30,
            levelsSensitivity: 100,
            legacyOnly: false,
            needLevels: false,
            needLegacy6: false
        };
    }

    let needLegacy6 = false;
    let needLevels = false;
    let hasCustom = false;
    let maxBands = 6;
    let maxFps = 10;
    let maxSens = 10;
    let levelsSens = 0;

    for (let i = 0; i < entries.length; i++) {
        const e = entries[i];
        if (e.legacy6)
            needLegacy6 = true;
        else
            hasCustom = true;
        if (e.needLevels) {
            needLevels = true;
            levelsSens = Math.max(levelsSens, e.sensitivity);
        }
        maxBands = Math.max(maxBands, e.bands);
        maxFps = Math.max(maxFps, e.fps);
        maxSens = Math.max(maxSens, e.sensitivity);
    }

    const legacyOnly = needLegacy6 && !hasCustom;
    if (needLevels)
        maxBands = Math.max(16, maxBands);

    return {
        active: true,
        count: entries.length,
        bands: legacyOnly ? 6 : Math.max(6, Math.min(128, maxBands)),
        fps: legacyOnly ? 25 : maxFps,
        sensitivity: legacyOnly ? 30 : maxSens,
        levelsSensitivity: levelsSens > 0 ? levelsSens : 100,
        legacyOnly,
        needLevels,
        needLegacy6
    };
}

function buildCavaConfig(demand) {
    if (!demand)
        return "";
    const bands = demand.legacyOnly ? 6 : Math.max(6, Math.min(128, Math.round(demand.bands || 16)));
    const fps = demand.legacyOnly ? 25 : clampFps(demand.fps, 30);
    const sensitivity = demand.legacyOnly ? 30 : clampSensitivity(demand.sensitivity, 100);
    const smoothing = demand.legacyOnly
        ? "noise_reduction=35\nintegral=90\ngravity=95\nignore=2\nmonstercat=1.5"
        : "noise_reduction=40\nmonstercat=0";

    return "[general]\n"
        + "framerate=" + fps + "\n"
        + "bars=" + bands + "\n"
        + "autosens=0\n"
        + "sensitivity=" + sensitivity + "\n"
        + "sleep_timer=3\n"
        + "lower_cutoff_freq=50\n"
        + "higher_cutoff_freq=12000\n\n"
        + "[output]\n"
        + "method=raw\n"
        + "raw_target=/dev/stdout\n"
        + "data_format=ascii\n"
        + "ascii_max_range=1000\n"
        + "bar_delimiter=59\n"
        + "frame_delimiter=10\n"
        + "channels=mono\n"
        + "mono_option=average\n\n"
        + "[smoothing]\n"
        + smoothing;
}

function parseAsciiFrame(line, expectedCount) {
    if (!line || typeof line !== "string")
        return null;
    const target = Math.max(1, Math.round(expectedCount || 1));
    const parts = line.split(";");
    const out = [];
    for (let i = 0; i < parts.length && out.length < target; i++) {
        if (parts[i] === "")
            continue;
        const n = parseInt(parts[i], 10);
        if (isNaN(n))
            continue;
        out.push(Math.max(0, Math.min(1, n / 1000)));
    }
    if (out.length < target)
        return null;
    return out;
}

function resampleBands(src, targetCount, gainScale = 1) {
    const n = Math.max(1, Math.round(targetCount || 1));
    const gain = gainScale > 0 ? gainScale : 1;
    if (!src || src.length === 0)
        return zeroArray(n);

    const m = src.length;
    if (m === n && gain === 1)
        return src.slice();

    const out = [];
    if (m === n) {
        for (let i = 0; i < n; i++) {
            const v = (src[i] || 0) * gain;
            out.push(v <= 0 ? 0 : v >= 1 ? 1 : v);
        }
        return out;
    }

    const ratio = m / n;
    for (let i = 0; i < n; i++) {
        const start = i * ratio;
        const end = (i + 1) * ratio;
        const firstIdx = Math.floor(start);
        const lastIdx = Math.min(m - 1, Math.floor(Math.max(start, end - 1e-9)));
        let weighted = 0;
        let weightSum = 0;
        for (let j = firstIdx; j <= lastIdx; j++) {
            const overlap = Math.min(end, j + 1) - Math.max(start, j);
            if (overlap <= 0)
                continue;
            weighted += (src[j] || 0) * overlap;
            weightSum += overlap;
        }
        const v = (weightSum > 0 ? weighted / weightSum : 0) * gain;
        out.push(v <= 0 ? 0 : v >= 1 ? 1 : v);
    }
    return out;
}

function smoothingAlpha(noiseReduction) {
    const nr = clampNoiseReduction(noiseReduction, 80);
    return Math.max(0.15, Math.min(1, 1 - (nr / 100) * 0.7));
}

function smoothBands(prev, target, alpha = 1) {
    const n = target ? target.length : 0;
    if (n === 0)
        return { bands: [], silent: true };

    const a = Math.max(0.05, Math.min(1, alpha));
    const hasPrev = prev && prev.length === n && a < 0.999;
    const out = [];
    let quiet = true;
    for (let i = 0; i < n; i++) {
        const t = target[i] || 0;
        const v = hasPrev ? prev[i] + (t - prev[i]) * a : t;
        const clamped = v <= 0.0005 ? 0 : v >= 1 ? 1 : v;
        out.push(clamped);
        if (clamped > 0.01)
            quiet = false;
    }
    return { bands: out, silent: quiet };
}

function stepLegacy6(prevValues, normBands, captureSensitivity, directScale) {
    const gain = directScale ? 1 : 30 / Math.max(1, captureSensitivity || 30);
    const six = resampleBands(normBands, 6, gain);
    const hasPrev = prevValues && prevValues.length >= 6 && !directScale;
    const out = [];
    for (let i = 0; i < 6; i++) {
        const targetInt = Math.max(0, Math.min(1000, Math.round(six[i] * 1000)));
        if (hasPrev) {
            const prevInt = prevValues[i] || 0;
            const alpha = targetInt > prevInt ? 0.5 : 0.25;
            out.push(Math.round(prevInt + (targetInt - prevInt) * alpha));
        } else {
            out.push(targetInt);
        }
    }
    return out;
}

function arraysEqual(a, b) {
    if (!a || !b || a.length !== b.length)
        return false;
    for (let i = 0; i < a.length; i++) {
        if (a[i] !== b[i])
            return false;
    }
    return true;
}

function createLevelState() {
    return {
        smooth: zeroArray(16),
        peak: 0.4,
        bassAvg: 0.1,
        kick: 0,
        levelSmooth: 0,
        cooldown: 0
    };
}

function resetLevelState(state) {
    if (!state)
        return createLevelState();
    state.smooth = zeroArray(16);
    state.peak = 0.4;
    state.bassAvg = 0.1;
    state.kick = 0;
    state.levelSmooth = 0;
    state.cooldown = 0;
    return state;
}

function stepLevels(state, raw16, fps) {
    const safeFps = clampFps(fps, 30);
    let loudest = 0;
    for (let i = 0; i < raw16.length; i++)
        loudest = Math.max(loudest, raw16[i] || 0);

    const decay = Math.pow(0.5, 1 / (8 * safeFps));
    state.peak = Math.max(loudest, state.peak * decay, 0.22);

    const next = state.smooth.slice();
    let sum = 0;
    for (let i = 0; i < 16; i++) {
        const v = Math.min(1, (raw16[i] || 0) / state.peak);
        next[i] = v > next[i] ? next[i] + (v - next[i]) * 0.7 : next[i] + (v - next[i]) * 0.22;
        sum += next[i];
    }
    state.smooth = next;

    const bass = Math.min(1, ((raw16[0] || 0) + (raw16[1] || 0) + (raw16[2] || 0)) / 3 / state.peak);
    if (state.cooldown > 0)
        state.cooldown--;

    let beatStrength = 0;
    if (state.cooldown === 0 && bass > state.bassAvg * 1.35 + 0.08) {
        beatStrength = Math.max(0.35, Math.min(1, (bass - state.bassAvg) * 2.2));
        state.kick = Math.max(state.kick, beatStrength);
        state.cooldown = Math.max(1, Math.round(safeFps * 0.17));
    }

    state.bassAvg = state.bassAvg * 0.92 + bass * 0.08;
    state.kick *= Math.pow(0.5, 1 / (0.12 * safeFps));

    const target = bass * 0.6 + (sum / 16) * 0.4;
    state.levelSmooth += (target - state.levelSmooth) * (target > state.levelSmooth ? 0.6 : 0.2);
    const level = Math.min(1.5, state.levelSmooth * 0.85 + state.kick * 0.55);

    return {
        bands: next,
        level,
        beatStrength
    };
}
