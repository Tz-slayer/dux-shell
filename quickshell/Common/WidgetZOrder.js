.pragma library

function normalizeLayer(config) {
    const raw = config?.layer;
    if (raw === "wallpaper")
        return "background";
    if (raw === "background" || raw === "bottom" || raw === "overlay")
        return raw;
    return (config?.showOnOverlay ?? false) ? "overlay" : "bottom";
}

function resolveDisplayName(inst, getNameFn) {
    if (!inst)
        return "";
    if (typeof getNameFn === "function") {
        const name = getNameFn(inst);
        if (name)
            return name;
    }
    return inst.name || inst.widgetType || inst.id || "";
}

function collectPeers(instances, targetId, options) {
    if (!Array.isArray(instances) || !targetId)
        return null;
    const target = instances.find(inst => inst && inst.id === targetId);
    if (!target)
        return null;

    const opts = options || {};
    const isDesktop = opts.isDesktop !== false;
    const targetLayer = isDesktop ? normalizeLayer(target.config) : "";
    const showsOnScreenFn = typeof opts.showsOnScreenFn === "function" ? opts.showsOnScreenFn : null;

    const peers = instances.filter(inst => {
        if (!inst || inst.enabled === false)
            return false;
        if (showsOnScreenFn && !showsOnScreenFn(inst.config?.displayPreferences))
            return false;
        if (isDesktop && normalizeLayer(inst.config) !== targetLayer)
            return false;
        return true;
    });

    return { targetLayer, peers };
}

function getZOrderInfo(instances, targetId, options) {
    const collected = collectPeers(instances, targetId, options);
    if (!collected)
        return null;

    const { targetLayer, peers } = collected;
    const getNameFn = options?.getNameFn;
    const bgPlugins = Array.isArray(options?.backgroundPlugins) ? options.backgroundPlugins : [];
    const bgOrder = Array.isArray(options?.backgroundStackOrder) ? options.backgroundStackOrder : [];

    if (options?.isDesktop !== false && targetLayer === "background" && (bgPlugins.length > 0 || bgOrder.length > 0)) {
        const stackIds = resolveBackgroundStack(bgOrder, bgPlugins, peers);
        const pos = stackIds.indexOf(targetId);
        if (pos === -1)
            return null;
        const namesById = {};
        for (const p of peers)
            namesById[p.id] = resolveDisplayName(p, getNameFn);
        for (const pl of bgPlugins) {
            if (pl && pl.stackId)
                namesById[pl.stackId] = pl.title || pl.stackId;
        }
        const aboveId = pos > 0 ? stackIds[pos - 1] : "";
        const belowId = pos < stackIds.length - 1 ? stackIds[pos + 1] : "";
        return {
            layer: targetLayer,
            position: pos,
            total: stackIds.length,
            canMoveUp: pos > 0,
            canMoveDown: pos < stackIds.length - 1,
            aboveId: aboveId,
            aboveName: aboveId ? (namesById[aboveId] || aboveId) : "",
            belowId: belowId,
            belowName: belowId ? (namesById[belowId] || belowId) : ""
        };
    }

    const pos = peers.findIndex(inst => inst.id === targetId);
    const aboveInst = pos > 0 ? peers[pos - 1] : null;
    const belowInst = pos >= 0 && pos < peers.length - 1 ? peers[pos + 1] : null;

    return {
        layer: targetLayer,
        position: pos,
        total: peers.length,
        canMoveUp: pos > 0,
        canMoveDown: pos >= 0 && pos < peers.length - 1,
        aboveId: aboveInst?.id ?? "",
        aboveName: resolveDisplayName(aboveInst, getNameFn),
        belowId: belowInst?.id ?? "",
        belowName: resolveDisplayName(belowInst, getNameFn)
    };
}

function reorderBackgroundAction(instances, savedOrder, targetId, action, options) {
    const collected = collectPeers(instances, targetId, options);
    if (!collected || collected.targetLayer !== "background")
        return null;

    const { peers } = collected;
    const bgPlugins = Array.isArray(options?.backgroundPlugins) ? options.backgroundPlugins : [];
    const stackIds = resolveBackgroundStack(savedOrder, bgPlugins, peers);
    const pos = stackIds.indexOf(targetId);
    if (pos === -1)
        return null;

    const nextStack = stackIds.slice();
    switch (action) {
    case "up":
        if (pos <= 0)
            return null;
        [nextStack[pos - 1], nextStack[pos]] = [nextStack[pos], nextStack[pos - 1]];
        break;
    case "down":
        if (pos >= nextStack.length - 1)
            return null;
        [nextStack[pos], nextStack[pos + 1]] = [nextStack[pos + 1], nextStack[pos]];
        break;
    case "top": {
        if (pos <= 0)
            return null;
        const [item] = nextStack.splice(pos, 1);
        nextStack.unshift(item);
        break;
    }
    case "bottom": {
        if (pos >= nextStack.length - 1)
            return null;
        const [item] = nextStack.splice(pos, 1);
        nextStack.push(item);
        break;
    }
    default:
        return null;
    }

    const peerIds = new Set(peers.map(p => p.id));
    const orderedWidgetIds = nextStack.filter(id => peerIds.has(id));
    return {
        instances: reorderLayerWidgets(instances, orderedWidgetIds),
        backgroundStackOrder: mergeBackgroundOrder(savedOrder, nextStack)
    };
}

function reorderAction(instances, targetId, action, options) {
    const collected = collectPeers(instances, targetId, options);
    if (!collected)
        return null;

    const { peers } = collected;
    const pos = peers.findIndex(inst => inst.id === targetId);
    if (pos === -1)
        return null;

    const next = instances.slice();
    const srcIdx = next.findIndex(inst => inst && inst.id === targetId);
    if (srcIdx === -1)
        return null;

    switch (action) {
    case "up": {
        if (pos <= 0)
            return null;
        const aboveIdx = next.findIndex(inst => inst && inst.id === peers[pos - 1].id);
        if (aboveIdx === -1)
            return null;
        const tmp = next[srcIdx];
        next[srcIdx] = next[aboveIdx];
        next[aboveIdx] = tmp;
        return next;
    }
    case "down": {
        if (pos >= peers.length - 1)
            return null;
        const belowIdx = next.findIndex(inst => inst && inst.id === peers[pos + 1].id);
        if (belowIdx === -1)
            return null;
        const tmp = next[srcIdx];
        next[srcIdx] = next[belowIdx];
        next[belowIdx] = tmp;
        return next;
    }
    case "top": {
        if (pos <= 0)
            return null;
        const [item] = next.splice(srcIdx, 1);
        const frontIdx = next.findIndex(inst => inst && inst.id === peers[0].id);
        next.splice(frontIdx === -1 ? 0 : frontIdx, 0, item);
        return next;
    }
    case "bottom": {
        if (pos >= peers.length - 1)
            return null;
        const [item] = next.splice(srcIdx, 1);
        const backIdx = next.findIndex(inst => inst && inst.id === peers[peers.length - 1].id);
        next.splice(backIdx === -1 ? next.length : backIdx + 1, 0, item);
        return next;
    }
    default:
        return null;
    }
}

function buildLayerTree(instances, liveSurfaces, options) {
    const opts = options || {};
    const list = Array.isArray(instances) ? instances : [];
    const surfaces = Array.isArray(liveSurfaces) ? liveSurfaces : [];
    const showsOnScreenFn = typeof opts.showsOnScreenFn === "function" ? opts.showsOnScreenFn : null;
    const includeDisabled = opts.includeDisabled === true;
    const getGeometryFn = typeof opts.getGeometryFn === "function" ? opts.getGeometryFn : null;

    const liveByWidget = {};
    const extrasByLayer = { overlay: [], bottom: [], background: [] };
    for (const s of surfaces) {
        if (!s)
            continue;
        if (s.instanceId) {
            liveByWidget[s.instanceId] = s;
        } else {
            const l = (s.layer === "overlay" || s.layer === "bottom" || s.layer === "background") ? s.layer : "background";
            extrasByLayer[l].push(s);
        }
    }

    const peerOpts = {
        isDesktop: true,
        showsOnScreenFn: showsOnScreenFn,
        getNameFn: opts.getNameFn
    };

    const layerOrder = ["overlay", "bottom", "background"];
    const sections = [];

    for (const layer of layerOrder) {
        const enabledWidgets = [];
        const disabledWidgets = [];

        for (let i = 0; i < list.length; i++) {
            const inst = list[i];
            if (!inst)
                continue;
            if (normalizeLayer(inst.config) !== layer)
                continue;
            if (showsOnScreenFn && !showsOnScreenFn(inst.config?.displayPreferences))
                continue;

            const isEnabled = inst.enabled !== false;
            if (!isEnabled && !includeDisabled)
                continue;

            const live = liveByWidget[inst.id] || null;
            const zInfo = isEnabled ? getZOrderInfo(list, inst.id, peerOpts) : null;
            const fallbackGeom = !live && getGeometryFn ? getGeometryFn(inst) : null;
            const node = {
                key: live?.key || ("widget-cfg:" + inst.id),
                kind: "widget",
                stackId: inst.id,
                canReorder: isEnabled,
                defaultRole: "widget",
                widgetType: inst.widgetType || "",
                instanceId: inst.id,
                title: resolveDisplayName(inst, opts.getNameFn),
                layer: layer,
                hostKind: live ? live.hostKind : ((layer === "background" && opts.subsurfaceSupported) ? "subsurface" : "panel"),
                namespace: live ? live.namespace : "",
                z: live ? live.z : (isEnabled ? (list.length - i) : 0),
                x: live ? live.x : Math.round(fallbackGeom?.x ?? 0),
                y: live ? live.y : Math.round(fallbackGeom?.y ?? 0),
                width: live ? live.width : Math.round(fallbackGeom?.width ?? 0),
                height: live ? live.height : Math.round(fallbackGeom?.height ?? 0),
                visible: live ? !!live.visible : false,
                backingVisible: live ? !!live.backingVisible : false,
                enabled: isEnabled,
                aboveName: zInfo?.aboveName ?? "",
                belowName: zInfo?.belowName ?? "",
                canMoveUp: isEnabled && (zInfo?.canMoveUp ?? false),
                canMoveDown: isEnabled && (zInfo?.canMoveDown ?? false)
            };

            if (isEnabled)
                enabledWidgets.push(node);
            else
                disabledWidgets.push(node);
        }

        const extras = (extrasByLayer[layer] || []).map(s => {
            const isWallpaper = s.kind === "wallpaper";
            const sid = isWallpaper ? "" : (s.stackId || s.key || "");
            const role = s.defaultRole || ((sid.indexOf("foreground") !== -1 || (s.z ?? 0) >= 1000) ? "front" : "back");
            return {
                key: s.key || ("surface:" + s.title),
                kind: s.kind || "plugin",
                stackId: sid,
                canReorder: !isWallpaper && sid !== "",
                defaultRole: role,
                widgetType: "",
                instanceId: "",
                title: s.title || s.namespace || s.key,
                layer: layer,
                hostKind: s.hostKind || "panel",
                namespace: s.namespace || "",
                z: s.z ?? 0,
                x: Math.round(s.x ?? 0),
                y: Math.round(s.y ?? 0),
                width: Math.round(s.width ?? 0),
                height: Math.round(s.height ?? 0),
                visible: !!s.visible,
                backingVisible: !!s.backingVisible,
                enabled: true,
                aboveName: "",
                belowName: "",
                canMoveUp: false,
                canMoveDown: false
            };
        });

        let items;
        if (layer === "background") {
            const wallpapers = extras.filter(e => e.kind === "wallpaper").sort((a, b) => b.z - a.z);
            const pluginExtras = extras.filter(e => e.kind !== "wallpaper");
            const byStackId = {};
            for (const p of pluginExtras) {
                if (p.stackId)
                    byStackId[p.stackId] = p;
            }
            for (const w of enabledWidgets)
                byStackId[w.stackId] = w;
            const resolvedIds = resolveBackgroundStack(
                opts.backgroundStackOrder || [],
                pluginExtras.map(p => ({ stackId: p.stackId, defaultRole: p.defaultRole })),
                enabledWidgets.map(w => ({ id: w.stackId }))
            );
            const orderedActive = resolvedIds.map(id => byStackId[id]).filter(Boolean);
            items = orderedActive.concat(wallpapers, disabledWidgets);
        } else {
            items = extras.concat(enabledWidgets, disabledWidgets);
        }

        const subsurfaceCount = items.filter(it => it.hostKind === "subsurface" && it.enabled).length;

        sections.push({
            layer: layer,
            hasSharedParent: layer === "background" && !!opts.subsurfaceSupported,
            parentNamespace: (layer === "background" && opts.subsurfaceSupported) ? "dms:background" : "",
            subsurfaceCount: subsurfaceCount,
            items: items
        });
    }

    return { sections: sections };
}

function reorderLayerWidgets(instances, orderedWidgetIds) {
    if (!Array.isArray(instances) || !Array.isArray(orderedWidgetIds) || orderedWidgetIds.length < 2)
        return null;

    const want = new Set(orderedWidgetIds.filter(Boolean));
    if (want.size < 2)
        return null;

    const byId = {};
    for (const inst of instances) {
        if (inst && want.has(inst.id))
            byId[inst.id] = inst;
    }

    const ordered = orderedWidgetIds.map(id => byId[id]).filter(Boolean);
    if (ordered.length < 2)
        return null;

    let cursor = 0;
    let changed = false;
    const next = instances.map(inst => {
        if (!inst || !want.has(inst.id))
            return inst;
        const replacement = ordered[cursor++];
        if (replacement.id !== inst.id)
            changed = true;
        return replacement;
    });
    return changed ? next : null;
}

function moveWidgetToLayerOrder(instances, targetId, targetLayer, orderedTargetWidgetIds) {
    if (!Array.isArray(instances) || !targetId)
        return null;

    const normLayer = normalizeLayer({ layer: targetLayer });
    const next = JSON.parse(JSON.stringify(instances));
    const idx = next.findIndex(inst => inst && inst.id === targetId);
    if (idx === -1)
        return null;

    if (!next[idx].config || typeof next[idx].config !== "object")
        next[idx].config = {};
    next[idx].config.layer = normLayer;
    next[idx].config.showOnOverlay = normLayer === "overlay";

    if (Array.isArray(orderedTargetWidgetIds) && orderedTargetWidgetIds.length >= 2) {
        const reordered = reorderLayerWidgets(next, orderedTargetWidgetIds);
        if (reordered)
            return reordered;
    }
    return next;
}

function resolveBackgroundStack(savedOrder, pluginSurfaces, enabledBgWidgets) {
    const plugins = Array.isArray(pluginSurfaces) ? pluginSurfaces : [];
    const widgets = Array.isArray(enabledBgWidgets) ? enabledBgWidgets : [];
    const activePlugins = {};
    const activeWidgets = new Set();

    for (const p of plugins) {
        if (p && p.stackId)
            activePlugins[p.stackId] = p;
    }
    for (const w of widgets) {
        if (w && w.id)
            activeWidgets.add(w.id);
    }

    const isActive = id => (id in activePlugins) || activeWidgets.has(id);

    const savedActive = [];
    const seen = new Set();
    if (Array.isArray(savedOrder)) {
        for (const id of savedOrder) {
            if (typeof id === "string" && id && !seen.has(id) && isActive(id)) {
                seen.add(id);
                savedActive.push(id);
            }
        }
    }

    const unplacedFront = [];
    const unplacedBack = [];
    for (const p of plugins) {
        if (!p || !p.stackId || seen.has(p.stackId))
            continue;
        seen.add(p.stackId);
        if (p.defaultRole === "front")
            unplacedFront.push(p.stackId);
        else
            unplacedBack.push(p.stackId);
    }

    const unplacedWidgets = [];
    for (const w of widgets) {
        if (!w || !w.id || seen.has(w.id))
            continue;
        seen.add(w.id);
        unplacedWidgets.push(w.id);
    }

    if (savedActive.length === 0)
        return unplacedFront.concat(unplacedWidgets, unplacedBack);

    const out = unplacedFront.concat(savedActive);
    if (unplacedWidgets.length > 0) {
        let insertAt = -1;
        for (let i = out.length - 1; i >= 0; i--) {
            if (activeWidgets.has(out[i])) {
                insertAt = i + 1;
                break;
            }
        }
        if (insertAt === -1) {
            const firstBack = out.findIndex(id => (id in activePlugins) && activePlugins[id].defaultRole !== "front");
            insertAt = firstBack === -1 ? out.length : firstBack;
        }
        out.splice(insertAt, 0, ...unplacedWidgets);
    }
    return out.concat(unplacedBack);
}

function backgroundZMap(orderedStackIds) {
    const map = {};
    if (!Array.isArray(orderedStackIds))
        return map;
    const n = orderedStackIds.length;
    for (let i = 0; i < n; i++) {
        const id = orderedStackIds[i];
        if (id)
            map[id] = (n - i) * 10;
    }
    return map;
}

function mergeBackgroundOrder(savedOrder, reorderedActiveIds) {
    const activeList = Array.isArray(reorderedActiveIds) ? reorderedActiveIds.filter(Boolean) : [];
    const activeSet = new Set(activeList);
    const saved = Array.isArray(savedOrder) ? savedOrder.filter(Boolean) : [];
    if (saved.length === 0)
        return activeList.slice();

    const presentInSaved = new Set(saved.filter(id => activeSet.has(id)));
    if (presentInSaved.size === 0)
        return saved.concat(activeList);

    const orderedKnown = activeList.filter(id => presentInSaved.has(id));
    let cursor = 0;
    const next = saved.map(id => activeSet.has(id) ? orderedKnown[cursor++] : id);

    // Insert any newly active items right before the next active item that follows them in reorderedActiveIds
    for (let i = activeList.length - 1; i >= 0; i--) {
        const id = activeList[i];
        if (presentInSaved.has(id))
            continue;
        let insertAt = next.length;
        for (let j = i + 1; j < activeList.length; j++) {
            const afterIdx = next.indexOf(activeList[j]);
            if (afterIdx !== -1) {
                insertAt = afterIdx;
                break;
            }
        }
        next.splice(insertAt, 0, id);
    }
    return next;
}

function syncWidgetsInBackgroundOrder(savedOrder, orderedWidgetIds) {
    if (!Array.isArray(savedOrder) || savedOrder.length === 0)
        return null;
    const want = new Set((orderedWidgetIds || []).filter(Boolean));
    if (want.size < 2)
        return null;
    const ordered = orderedWidgetIds.filter(id => savedOrder.includes(id));
    if (ordered.length < 2)
        return null;
    let cursor = 0;
    let changed = false;
    const next = savedOrder.map(id => {
        if (!want.has(id))
            return id;
        const replacement = ordered[cursor++];
        if (replacement !== id)
            changed = true;
        return replacement;
    });
    return changed ? next : null;
}

function removeFromBackgroundOrder(savedOrder, targetId) {
    if (!Array.isArray(savedOrder) || !targetId || !savedOrder.includes(targetId))
        return null;
    return savedOrder.filter(id => id !== targetId);
}

// Coalesces consecutive declared wallpaper layers that sit above at least one visible
// background widget into minimal overlay slice groups (rendered back-to-front).
function coalesceWallpaperLayers(orderedStackIds, zMap, layerEntries, visibleWidgetIds, inOverview) {
    if (inOverview || !Array.isArray(orderedStackIds) || !Array.isArray(layerEntries) || layerEntries.length === 0)
        return { splitLayerIds: [], slices: [] };

    const visibleWidgets = visibleWidgetIds instanceof Set
        ? visibleWidgetIds
        : new Set(Array.isArray(visibleWidgetIds) ? visibleWidgetIds.filter(Boolean) : []);
    if (visibleWidgets.size === 0)
        return { splitLayerIds: [], slices: [] };

    const byStackId = {};
    for (const entry of layerEntries) {
        if (entry && entry.id && entry.stackId)
            byStackId[entry.stackId] = entry;
    }

    const splitLayerIds = [];
    const slices = [];
    let seenVisibleWidget = false;
    let currentGroup = null;

    for (let i = orderedStackIds.length - 1; i >= 0; i--) {
        const sid = orderedStackIds[i];
        if (!sid)
            continue;
        if (visibleWidgets.has(sid)) {
            seenVisibleWidget = true;
            if (currentGroup) {
                currentGroup.sliceKey = currentGroup.layerIds.join("+");
                slices.push(currentGroup);
                currentGroup = null;
            }
            continue;
        }
        const entry = byStackId[sid];
        if (!entry || !seenVisibleWidget)
            continue;

        const z = (zMap && sid in zMap) ? zMap[sid] : 500;
        if (!currentGroup) {
            currentGroup = {
                sliceKey: "",
                layerIds: [entry.id],
                stackIds: [entry.stackId],
                z: z
            };
        } else {
            currentGroup.layerIds.push(entry.id);
            currentGroup.stackIds.push(entry.stackId);
            currentGroup.z = Math.min(currentGroup.z, z);
        }
        splitLayerIds.push(entry.id);
    }

    if (currentGroup) {
        currentGroup.sliceKey = currentGroup.layerIds.join("+");
        slices.push(currentGroup);
    }

    return {
        splitLayerIds: splitLayerIds,
        slices: slices
    };
}
