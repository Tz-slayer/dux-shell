.pragma library

function settingKey(screenName, key) {
    if (!screenName || key === "modelType")
        return key;
    return key + "_" + screenName;
}

function resolve(settings, screenName, key, fallback) {
    const data = settings || {};
    if (screenName && key === "effectEnabled" && data["effect_enabled_" + screenName] !== undefined)
        return data["effect_enabled_" + screenName];
    const scopedKey = settingKey(screenName, key);
    if (data[scopedKey] !== undefined)
        return data[scopedKey];
    return data[key] !== undefined ? data[key] : fallback;
}
