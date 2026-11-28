.pragma library

var LEGACY_GLOBALS = {
    effectEnabled: "occlusion",
    threshold: "threshold",
    feather: "feather",
    modelType: "model",
    spatialEnabled: "spatial",
    spatialModel: "spatialModel",
    spatialTravel: "spatialTravel"
};

// Depth Anything estimates a depth field; IS-Net / BiRefNet cut a subject matte.
var MODELS = [
    { id: "small", label: "Depth Anything V2 Small", source: "depth" },
    { id: "base", label: "Depth Anything V2 Base", source: "depth" },
    { id: "large", label: "Depth Anything V2 Large", source: "depth" },
    { id: "isnet-anime", label: "IS-Net Anime", source: "subject" },
    { id: "isnet", label: "IS-Net General", source: "subject" },
    { id: "birefnet-lite", label: "BiRefNet Lite", source: "subject" },
    { id: "birefnet", label: "BiRefNet", source: "subject" }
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

var LEGACY_SCOPED_FIELDS = {
    effectEnabled: "occlusion",
    threshold: "threshold",
    feather: "feather",
    spatialEnabled: "spatial",
    spatialTravel: "spatialTravel"
};

function _scopedKey(key) {
    const legacyPrefix = "effect_enabled_";
    if (key.startsWith(legacyPrefix) && key.length > legacyPrefix.length)
        return {
            field: "occlusion",
            screen: key.slice(legacyPrefix.length),
            legacy: true
        };
    for (const base of Object.keys(LEGACY_SCOPED_FIELDS)) {
        const prefix = base + "_";
        if (key.startsWith(prefix) && key.length > prefix.length)
            return {
                field: LEGACY_SCOPED_FIELDS[base],
                screen: key.slice(prefix.length),
                legacy: false
            };
    }
    return null;
}

// Normalises legacy depthscape plugin settings into native values and per-screen overrides.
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
        if (scoped.field === "occlusion" && entry.occlusion !== undefined && scoped.legacy)
            continue;
        entry[scoped.field] = value;
    }

    return plan;
}
