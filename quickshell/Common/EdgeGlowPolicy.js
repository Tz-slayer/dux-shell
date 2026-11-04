// Pure decisions for the notification edge glow, kept free of QML so the
// logic suite can exercise them directly.
//
// The glow is an attention cue, not a content surface: it only says
// "something arrived, and how loud". Callers pass urgency-derived flags and
// themed durations in, and get a burst plan back; edgePlan turns the island's
// on-screen position into one side edge's glow geometry.

// Throttle and screen gate. Callers wire the enable switch through the
// Connections target, so it is not repeated here.
function canFire(state) {
    const s = state || {};
    if (!s.focusedScreen)
        return false;
    const last = s.lastFiredMs > 0 ? s.lastFiredMs : 0;
    // Floods must not strobe: the first burst (last 0) always passes.
    if (last > 0 && s.nowMs - last < s.minIntervalMs)
        return false;
    return true;
}

// Maps urgency plus the shell's motion settings onto one breath burst.
// `inhaleMul/holdMul/exhaleMul` come from the selected style; the static
// fallback ignores them because reduced motion overrides every rhythm.
function plan(state) {
    const s = state || {};
    const alpha = 0.25 + clamp(s.intensity, 0, 1) * 0.75;
    // A zero animation speed would collapse every duration and hide the cue
    // entirely; the static fallback keeps one slow breath.
    if (!s.animated || s.inhaleMs <= 0 || s.exhaleMs <= 0)
        return {
            "pulses": 1,
            "alpha": alpha,
            "inhaleMs": s.staticMs,
            "holdMs": 0,
            "exhaleMs": s.staticMs,
            "shimmerAmp": 0
        };
    return {
        "pulses": s.critical ? Math.max(1, s.maxPulses) : 1,
        "alpha": alpha,
        "inhaleMs": Math.round(s.inhaleMs * (s.inhaleMul || 1)),
        "holdMs": Math.round(s.holdMs * (s.holdMul || 1)),
        "exhaleMs": Math.round(s.exhaleMs * (s.exhaleMul || 1)),
        "shimmerAmp": s.animated ? Math.max(0, Number(s.shimmerAmp) || 0) : 0
    };
}

// Style presets: each one is a self-contained shader look (shape constants are
// baked into the .frag source), so the table only carries which fragment file
// to load and how the style reshapes the breath timing.
const STYLES = {
    "shimmer": {
        "file": "edge_glow.frag.qsb",
        "inhaleMul": 1.0,
        "holdMul": 1.0,
        "exhaleMul": 1.0,
        "needsTime": true
    },
    "sweep": {
        "file": "edge_glow_sweep.frag.qsb",
        "inhaleMul": 0.8,
        "holdMul": 0.4,
        "exhaleMul": 1.4,
        "needsTime": true
    },
    "particles": {
        "file": "edge_glow_particles.frag.qsb",
        "inhaleMul": 0.9,
        "holdMul": 0.8,
        "exhaleMul": 1.5,
        "needsTime": true
    },
    "iridescent": {
        "file": "edge_glow_iridescent.frag.qsb",
        "inhaleMul": 1.1,
        "holdMul": 1.2,
        "exhaleMul": 1.5,
        "needsTime": true
    },
    "neon": {
        "file": "edge_glow_neon.frag.qsb",
        "inhaleMul": 0.9,
        "holdMul": 1.0,
        "exhaleMul": 1.3,
        "needsTime": true
    }
};

function styleIds() {
    return Object.keys(STYLES);
}

function style(id) {
    return STYLES[id] || STYLES.shimmer;
}

// Maps the notification island's on-screen position onto one side edge's glow
// geometry. Popups always regrow from the same corner, so a stale island is
// better than no island; the caller passes null and gets the screen-centre
// fallback. The light pool sits beside the island: its centre follows the
// island's y and its vertical falloff scales with the island's height.
function edgePlan(state) {
    const s = state || {};
    const screenH = Math.max(1, s.screenH || 0);
    if (!s.island || !(s.island.h > 0))
        return {
            "originY": screenH / 2,
            "sigmaAlongPx": s.sigmaMinPx || 0
        };

    const sigmaMin = s.sigmaMinPx || 0;
    const sigmaCap = screenH * (s.sigmaScreenCap || 1);
    return {
        // Clamped: a stale anchor after a resolution change must not push the
        // light off-screen.
        "originY": Math.min(screenH, Math.max(0, s.island.cy)),
        "sigmaAlongPx": Math.min(sigmaCap, Math.max(sigmaMin, s.island.h * (s.sigmaIslandMul || 1)))
    };
}

function clamp(value, low, high) {
    const n = Number(value);
    if (!isFinite(n))
        return low;
    return Math.min(Math.max(n, low), high);
}
