// Pure decisions for the notification edge glow, kept free of QML so the
// logic suite can exercise them directly.
//
// The glow is an attention cue, not a content surface: it only says
// "something arrived, and how loud". Callers pass urgency-derived flags and
// themed durations in, and get a burst plan back.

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
            "exhaleMs": s.staticMs
        };
    return {
        "pulses": s.critical ? Math.max(1, s.maxPulses) : 1,
        "alpha": alpha,
        "inhaleMs": s.inhaleMs,
        "holdMs": s.holdMs,
        "exhaleMs": s.exhaleMs
    };
}

function clamp(value, low, high) {
    const n = Number(value);
    if (!isFinite(n))
        return low;
    return Math.min(Math.max(n, low), high);
}
