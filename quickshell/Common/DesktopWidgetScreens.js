.pragma library
.import "LayoutResolver.js" as LayoutResolver

// QV4 supports map/concat but does not implement Array.prototype.flatMap.
function flatMap(items, mapper) {
    return [].concat(...items.map(mapper));
}

function copy(value) {
    return JSON.parse(JSON.stringify(value));
}

function preference(screen, screens) {
    const modelIndex = LayoutResolver.screenModelIndex(screen, screens);
    return Object.assign({ name: screen.name, model: screen.model || "" }, modelIndex >= 0 ? { modelIndex } : {});
}

function displayName(screen, screens, mode) {
    if (mode !== "model" || !screen.model)
        return screen.name;
    const index = LayoutResolver.screenModelIndex(screen, screens);
    return screen.model + (index >= 0 ? "-" + index : "");
}

function connectorName(value) {
    return /^(?:DP|HDMI(?:-A)?|eDP|DVI(?:-[AID])?|VGA|LVDS|DSI|Virtual|HEADLESS|WL|X11)-\d+(?:-\d+)*$/i.test(value);
}

function screensForKey(key, screens) {
    return screens.filter(screen => key === screen.name || key === displayName(screen, screens, "model"));
}

function unresolvedKeys(instance, positions, screens) {
    const prefs = instance.config?.displayPreferences;
    const all = !Array.isArray(prefs) || prefs.length === 0 || prefs.includes("all");
    const keys = all ? Object.keys(positions || {}) : prefs.filter(pref => typeof pref === "string");
    return keys.filter(key => key !== "_synced" && key !== "all" && !connectorName(key) && !screensForKey(key, screens).length);
}

function targets(instance, positions, screens, mode) {
    const prefs = instance.config?.displayPreferences;
    const all = !Array.isArray(prefs) || prefs.length === 0 || prefs.includes("all");
    if (all && screens.length === 0)
        return [];
    const found = all ? screens.map(screen => preference(screen, screens)) : flatMap(prefs, pref => {
        const matches = screens.filter(screen => LayoutResolver.screenMatches(screen, [pref], screens, mode));
        if (matches.length)
            return matches.map(screen => preference(screen, screens));
        if (pref && typeof pref === "object" && pref.name)
            return [copy(pref)];
        return typeof pref === "string" && connectorName(pref) ? [{ name: pref, model: "" }] : [];
    });
    if (all) {
        for (const key of Object.keys(positions || {})) {
            if (key === "_synced")
                continue;
            const matches = screensForKey(key, screens);
            if (matches.length)
                found.push(...matches.map(screen => preference(screen, screens)));
            else if (connectorName(key))
                found.push({ name: key, model: "" });
        }
    }
    return found.filter((pref, index) => found.findIndex(other => other.name === pref.name) === index);
}

function ownerPreference(instance, screens) {
    const existing = instance.config?.displayPreferences;
    const matching = Array.isArray(existing) ? existing.find(pref => pref?.name === instance.screenName) : null;
    if (matching)
        return copy(matching);
    const screen = screens.find(screen => screen.name === instance.screenName);
    return screen ? preference(screen, screens) : { name: instance.screenName, model: "" };
}

function unusedId(sourceId, screenName, used) {
    const base = sourceId + "_screen_" + encodeURIComponent(screenName);
    let id = base;
    let suffix = 2;
    while (used.has(id))
        id = base + "_" + suffix++;
    used.add(id);
    return id;
}

function ownedCopy(instance, owner, id) {
    const cloned = copy(instance);
    if (id !== instance.id) {
        for (const key of ["pendingScreenKeys", "pendingScreenConfig", "pendingScreenPositions"])
            delete cloned[key];
    }
    return Object.assign(cloned, {
        id, screenName: owner.name,
        config: Object.assign(copy(instance.config || {}), { displayPreferences: [copy(owner)] })
    }, id !== instance.id ? { positionSourceId: instance.id } : {});
}

function positionsForOwner(positions, owner, screens, mode) {
    if (!positions)
        return positions;
    const screen = screens.find(screen => screen.name === owner.name) || owner;
    const key = displayName(screen, screens, mode);
    if (positions[key])
        return copy(positions);
    const modelKey = owner.model + (owner.modelIndex >= 0 ? "-" + owner.modelIndex : "");
    const source = positions[owner.name] || positions[modelKey] || positions[displayName(screen, screens, "model")];
    return source ? Object.assign(copy(positions), { [key]: copy(source) }) : copy(positions);
}

function expandPending(instance, screens, instances, positions, used, mode) {
    if (!Array.isArray(instance.pendingScreenKeys) || !instance.pendingScreenKeys.length)
        return [instance];
    const matching = flatMap(instance.pendingScreenKeys, key => screensForKey(key, screens));
    const pending = instance.pendingScreenKeys.filter(key => !screensForKey(key, screens).length);
    const existingOwners = instances.filter(other => other.id === instance.id || other.positionSourceId === instance.id).map(other => other.screenName);
    const owners = matching.filter((screen, index) => !existingOwners.includes(screen.name) && matching.findIndex(other => other.name === screen.name) === index);
    const original = copy(instance);
    if (pending.length)
        original.pendingScreenKeys = pending;
    else {
        for (const key of ["pendingScreenKeys", "pendingScreenConfig", "pendingScreenPositions"])
            delete original[key];
    }
    const archivedConfig = instance.pendingScreenConfig || instance.config;
    const archivedPositions = instance.pendingScreenPositions || positions[instance.id];
    const source = Object.assign({}, instance, { config: archivedConfig });
    const additions = owners.map(screen => {
        const id = unusedId(instance.id, screen.name, used);
        const pref = preference(screen, screens);
        if (archivedPositions)
            positions[id] = positionsForOwner(archivedPositions, pref, screens, mode);
        return ownedCopy(source, pref, id);
    });
    return [original].concat(additions);
}

function split(instances, positions, backgroundOrder, screens, displayNameMode) {
    const validScreens = (screens || []).filter(screen => !!screen?.name);
    const sourceInstances = instances || [];
    const nextPositions = copy(positions || {});
    const used = new Set(sourceInstances.filter(instance => !!instance?.id).map(instance => instance.id));
    const replacements = {};
    let changed = false;
    const nextInstances = flatMap(sourceInstances, instance => {
        if (!instance?.id)
            return [copy(instance)];
        if (instance.screenName) {
            const pref = ownerPreference(instance, validScreens);
            const owned = ownedCopy(instance, pref, instance.id);
            const sourcePositions = nextPositions[instance.positionSourceId];
            // Settings and session use separate files; retain the source so an interrupted save is repairable.
            if (!(instance.id in nextPositions) && sourcePositions) {
                nextPositions[instance.id] = copy(sourcePositions);
                changed = true;
            }
            if (nextPositions[instance.id])
                nextPositions[instance.id] = positionsForOwner(nextPositions[instance.id], pref, validScreens, displayNameMode);
            const copies = expandPending(owned, validScreens, sourceInstances, nextPositions, used, displayNameMode);
            if (copies.length > 1)
                replacements[instance.id] = copies.map(copy => copy.id);
            if (copies.length > 1 || JSON.stringify(copies[0]) !== JSON.stringify(instance))
                changed = true;
            return copies;
        }
        const owners = targets(instance, nextPositions[instance.id], validScreens, displayNameMode);
        if (!owners.length)
            return [copy(instance)];
        changed = true;
        const pending = unresolvedKeys(instance, nextPositions[instance.id], validScreens);
        const copies = owners.map((owner, index) => {
            const id = index === 0 ? instance.id : unusedId(instance.id, owner.name, used);
            if (nextPositions[instance.id])
                nextPositions[id] = positionsForOwner(nextPositions[instance.id], owner, validScreens, displayNameMode);
            const owned = ownedCopy(instance, owner, id);
            return index === 0 && pending.length ? Object.assign(owned, {
                pendingScreenKeys: pending,
                pendingScreenConfig: copy(instance.config || {}),
                pendingScreenPositions: copy(positions?.[instance.id] || {})
            }) : owned;
        });
        replacements[instance.id] = copies.map(instance => instance.id);
        return copies;
    });
    if (!changed && JSON.stringify(nextPositions) === JSON.stringify(positions || {}))
        return null;
    return {
        instances: nextInstances,
        positions: nextPositions,
        backgroundOrder: flatMap(backgroundOrder || [], id => replacements[id] || [id])
    };
}
