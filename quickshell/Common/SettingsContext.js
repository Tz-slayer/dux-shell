.pragma library

function _screenByName(screens, name) {
    if (!Array.isArray(screens) || !name)
        return null;
    for (let i = 0; i < screens.length; i++) {
        if (screens[i]?.name === name)
            return screens[i];
    }
    return null;
}

function screenModelIndex(screen, screens) {
    if (!screen?.model || !Array.isArray(screens))
        return -1;
    const matches = screens.filter(candidate => candidate?.model === screen.model).slice().sort((a, b) => (a.x ?? 0) - (b.x ?? 0) || (a.y ?? 0) - (b.y ?? 0));
    return matches.length > 1 ? matches.findIndex(candidate => candidate?.name === screen.name) : -1;
}

function displayNameForScreen(screen, screens, displayNameMode) {
    if (!screen)
        return "";
    if (displayNameMode === "model" && screen.model) {
        const modelIndex = screenModelIndex(screen, screens);
        return modelIndex >= 0 ? screen.model + "-" + modelIndex : screen.model;
    }
    return screen.name ?? "";
}

function screenNameForDisplayName(displayName, screens, displayNameMode) {
    if (!displayName || !Array.isArray(screens))
        return "";
    for (let i = 0; i < screens.length; i++) {
        const candidate = screens[i];
        if (!candidate)
            continue;
        if (candidate.name === displayName || displayNameForScreen(candidate, screens, displayNameMode) === displayName)
            return candidate.name;
    }
    return "";
}

function hasExplicitScreenContext(context) {
    if (typeof context === "string")
        return context !== "";
    return !!(context && (context.screen || context.screenName || context.barId || context.dockId));
}

function normalizeScreenName(context, screens, focusedScreenName) {
    if (!Array.isArray(screens) || screens.length === 0)
        return "";
    const explicit = typeof context === "string"
        ? context
        : (context?.screen?.name || context?.screenName || "");
    if (_screenByName(screens, explicit))
        return explicit;
    if (_screenByName(screens, focusedScreenName))
        return focusedScreenName;
    return screens[0]?.name ?? "";
}

function resolveBarIdForScreen(barConfigs, screen, preferredBarId, coversScreenFn) {
    const nonDot = (barConfigs || []).filter(cfg => cfg && cfg.dot !== true);
    if (nonDot.length === 0)
        return "default";
    if (preferredBarId && nonDot.some(cfg => cfg.id === preferredBarId))
        return preferredBarId;
    if (screen && typeof coversScreenFn === "function") {
        const activeVisible = nonDot.find(cfg => cfg.enabled !== false && cfg.visible !== false && coversScreenFn(cfg, screen));
        if (activeVisible)
            return activeVisible.id;
        const active = nonDot.find(cfg => cfg.enabled !== false && coversScreenFn(cfg, screen));
        if (active)
            return active.id;
        const anyCovering = nonDot.find(cfg => coversScreenFn(cfg, screen));
        if (anyCovering)
            return anyCovering.id;
    }
    return nonDot.find(cfg => cfg.id === "default")?.id ?? nonDot[0].id;
}

function resolveDockIdForScreen(dockConfigs, screen, preferredDockId, dockForScreenFn, inPrefsFn) {
    const docks = dockConfigs || [];
    if (docks.length === 0)
        return "";
    if (preferredDockId && docks.some(cfg => cfg?.id === preferredDockId))
        return preferredDockId;
    if (screen) {
        const resolved = typeof dockForScreenFn === "function" ? dockForScreenFn(screen) : null;
        if (resolved?.id)
            return resolved.id;
        if (typeof inPrefsFn === "function") {
            const matches = cfg => {
                const prefs = cfg?.screenPreferences ?? ["all"];
                return prefs.includes("all") || inPrefsFn(screen, prefs);
            };
            const enabledMatch = docks.find(cfg => cfg?.enabled && matches(cfg));
            if (enabledMatch)
                return enabledMatch.id;
            const anyMatch = docks.find(cfg => cfg && matches(cfg));
            if (anyMatch)
                return anyMatch.id;
        }
    }
    return docks[0]?.id ?? "";
}

function singleScreenPreferences(screen, screens, displayNameMode) {
    const name = displayNameForScreen(screen, screens, displayNameMode);
    return name ? [name] : [];
}

function remainingScreenPreferences(currentPrefs, excludedScreen, screens, displayNameMode, inPrefsFn) {
    if (!Array.isArray(screens) || !excludedScreen)
        return [];
    const prefs = Array.isArray(currentPrefs) && currentPrefs.length > 0 ? currentPrefs : ["all"];
    const all = prefs.includes("all");
    const out = [];
    for (let i = 0; i < screens.length; i++) {
        const candidate = screens[i];
        if (!candidate || candidate.name === excludedScreen.name)
            continue;
        if (!all && typeof inPrefsFn === "function" && !inPrefsFn(candidate, prefs))
            continue;
        const label = displayNameForScreen(candidate, screens, displayNameMode);
        if (label && !out.includes(label))
            out.push(label);
    }
    return out;
}

function scopeKindForPage(pageId) {
    switch (pageId) {
    case "personalization":
    case "wallpaper":
    case "wallpaper_cycling":
    case "wallpaper_folders":
    case "wallpaper_folder":
        return "wallpaper";
    case "dankbar":
    case "dankbar_settings":
    case "dankbar_appearance":
    case "dankbar_widgets":
    case "bar_widget":
        return "bar";
    case "dock":
    case "dock_general":
    case "dock_widgets":
    case "dock_appearance":
    case "dock_advanced":
        return "dock";
    case "desktop_widgets":
        return "widgets";
    case "display_config":
        return "displays";
    default:
        return "";
    }
}
