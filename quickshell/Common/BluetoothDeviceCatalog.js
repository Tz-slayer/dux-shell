.pragma library

var FORM_IN_EAR = "inEar";
var FORM_OVER_EAR = "overEar";

var FORM_ASSET_SLOTS = {
    "inEar": ["earbud_l", "earbud_r", "case"],
    "overEar": ["steady"]
};

var FORM_GENERIC_MODEL = {
    "inEar": "wf1000xm4",
    "overEar": "wh1000xm4"
};

var IN_EAR_MARKERS = ["wf-", "wf1000", "linkbuds", "airpod", "buds", "earbud", "freebud", "enco", "oppo", "tws"];
var NOT_IN_EAR_MARKERS = ["airpods max"];
var OVER_EAR_MARKERS = ["airpods max", "wh-", "wh1000", "mdr-", "headphone", "quietcomfort", "qc35", "qc45", "over-ear", "overear"];

var MODELS = {
    "wf1000xm4": { "form": FORM_IN_EAR, "markers": ["wf-", "wf1000", "linkbuds", "sony"] },
    "wh1000xm4": { "form": FORM_OVER_EAR, "markers": ["wh-1000xm4", "wh1000xm4"] }
};

var NO_LEVEL = -1;

function isValidForm(form) {
    return form === FORM_IN_EAR || form === FORM_OVER_EAR;
}

function hasMarker(name, markers) {
    const lower = (name || "").toLowerCase();
    if (!lower)
        return false;
    for (let i = 0; i < markers.length; i++) {
        if (lower.indexOf(markers[i]) !== -1)
            return true;
    }
    return false;
}

function normalizeHint(hint) {
    if (hint === true || hint === "tws")
        return FORM_IN_EAR;
    if (hint === false || hint === "single")
        return FORM_OVER_EAR;
    if (isValidForm(hint))
        return hint;
    return null;
}

function resolveForm(name, hint) {
    if (hasMarker(name, IN_EAR_MARKERS) && !hasMarker(name, NOT_IN_EAR_MARKERS))
        return FORM_IN_EAR;
    if (hasMarker(name, OVER_EAR_MARKERS))
        return FORM_OVER_EAR;
    const normalized = normalizeHint(hint);
    return normalized ? normalized : FORM_OVER_EAR;
}

function resolveModelKey(name, form) {
    const resolvedForm = isValidForm(form) ? form : resolveForm(name, null);
    const lower = (name || "").toLowerCase();
    for (const key in MODELS) {
        const model = MODELS[key];
        if (model.form !== resolvedForm)
            continue;
        for (let i = 0; i < model.markers.length; i++) {
            if (lower.indexOf(model.markers[i]) !== -1)
                return key;
        }
    }
    return FORM_GENERIC_MODEL[resolvedForm];
}

function assetSlots(form) {
    return FORM_ASSET_SLOTS[isValidForm(form) ? form : FORM_OVER_EAR];
}

function modelForm(key) {
    return MODELS[key] ? MODELS[key].form : null;
}

function modelBelongsToForm(key, form) {
    return modelForm(key) === (isValidForm(form) ? form : FORM_OVER_EAR);
}

function level(value) {
    if (typeof value === "number" && isFinite(value) && value >= 0)
        return Math.max(0, Math.min(100, Math.round(value)));
    return NO_LEVEL;
}

function levelOr(value, fallback) {
    const resolved = level(value);
    return resolved !== NO_LEVEL ? resolved : level(fallback);
}

function flag(value) {
    return value === true;
}

function hasReading(value) {
    return typeof value === "number" && isFinite(value) && value >= 0;
}

function batteryTone(pct) {
    const n = level(pct);
    if (n === NO_LEVEL)
        return "neutral";
    if (n <= 20)
        return "error";
    if (n <= 40)
        return "warning";
    return "normal";
}

function codecTone(codecName) {
    const key = String(codecName || "").toUpperCase();
    if (!key)
        return "neutral";
    if (key.indexOf("LDAC") !== -1 || key.indexOf("LHDC") !== -1 || key.indexOf("APTX HD") !== -1 || key.indexOf("APTX ADAPTIVE") !== -1 || key.indexOf("LC3PLUS") !== -1 || key.indexOf("OPUS") !== -1)
        return "high";
    if (key.indexOf("AAC") !== -1 || key.indexOf("APTX") !== -1 || key.indexOf("SBC-XQ") !== -1 || key.indexOf("LC3") !== -1)
        return "standard";
    return "basic";
}
