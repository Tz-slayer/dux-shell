.pragma library

var LEGACY_GLOBALS = {
    effectEnabled: "occlusion",
    threshold: "threshold",
    feather: "feather",
    modelType: "model"
};

// Depth Anything estimates a depth field; BiRefNet cuts a subject matte.
// The engine runs exactly one of them per analysis.
var MODELS = [
    { id: "small", label: "Depth Anything V2 Small", source: "depth" },
    { id: "base", label: "Depth Anything V2 Base", source: "depth" },
    { id: "large", label: "Depth Anything V2 Large", source: "depth" },
    { id: "v3-small", label: "Depth Anything V3 Small", source: "depth" },
    { id: "v3-base", label: "Depth Anything V3 Base", source: "depth" },
    { id: "v3-large", label: "Depth Anything V3 Large", source: "depth" },
    { id: "birefnet-lite", label: "BiRefNet Lite", source: "subject" },
    { id: "birefnet", label: "BiRefNet", source: "subject" },
    { id: "isnet-anime", label: "IS-Net Anime", source: "subject" }
];

function sourceFor(modelId) {
    for (const model of MODELS) {
        if (model.id === modelId)
            return model.source;
    }
    return "depth";
}

function modelsFor(source) {
    return MODELS.filter(model => model.source === source);
}

var LEGACY_SCOPED_KEYS = ["effectEnabled", "threshold", "feather"];

function _scopedKey(key) {
    const legacyPrefix = "effect_enabled_";
    if (key.startsWith(legacyPrefix) && key.length > legacyPrefix.length)
        return {
            key: "effectEnabled",
            screen: key.slice(legacyPrefix.length),
            legacy: true
        };
    for (const base of LEGACY_SCOPED_KEYS) {
        const prefix = base + "_";
        if (key.startsWith(prefix) && key.length > prefix.length)
            return {
                key: base,
                screen: key.slice(prefix.length),
                legacy: false
            };
    }
    return null;
}

// Splits the depthscape plugin settings blob into native values, per-screen
// overrides and the keys that can be dropped once applied.
function legacyPlan(data) {
    const plan = {
        values: {},
        monitors: {},
        consumed: []
    };
    if (!data)
        return plan;

    for (const key of Object.keys(data)) {
        const value = data[key];
        if (value === undefined)
            continue;

        const globalKey = LEGACY_GLOBALS[key];
        if (globalKey) {
            // Subject models belong to spatial wallpaper, not to depth occlusion.
            if (key === "modelType" && sourceFor(value) !== "depth")
                continue;
            plan.values[globalKey] = value;
            plan.consumed.push(key);
            continue;
        }

        const scoped = _scopedKey(key);
        if (!scoped)
            continue;
        plan.consumed.push(key);

        if (!plan.monitors[scoped.screen])
            plan.monitors[scoped.screen] = {};
        const entry = plan.monitors[scoped.screen];
        const field = scoped.key === "effectEnabled" ? "occlusion" : scoped.key;
        if (field === "occlusion" && entry.occlusion !== undefined && !scoped.legacy)
            continue;
        entry[field] = value;
    }

    return plan;
}
