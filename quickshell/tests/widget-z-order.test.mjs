import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const zorder = loadScript(new URL("../Common/WidgetZOrder.js", import.meta.url));

function makeInst(id, layer = "background", { name = id, enabled = true, screens = ["all"] } = {}) {
    return {
        id,
        widgetType: "desktopClock",
        name,
        enabled,
        config: {
            layer,
            displayPreferences: screens
        }
    };
}

test("getZOrderInfo reports nearest enabled same-layer same-screen neighbors", () => {
    const instances = [
        makeInst("ov1", "overlay"),
        makeInst("bg1", "background", { name: "Top Clock" }),
        makeInst("bg_other_mon", "background", { name: "Other Mon", screens: ["DP-2"] }),
        makeInst("bg_disabled", "background", { name: "Off", enabled: false }),
        makeInst("bg2", "background", { name: "Mid Clock" }),
        makeInst("bt1", "bottom"),
        makeInst("bg3", "background", { name: "Bot Clock" })
    ];
    const opts = {
        isDesktop: true,
        showsOnScreenFn: prefs => !prefs || prefs.includes("all") || prefs.includes("DP-1")
    };

    const top = zorder.getZOrderInfo(instances, "bg1", opts);
    assert.equal(top.layer, "background");
    assert.equal(top.canMoveUp, false);
    assert.equal(top.canMoveDown, true);
    assert.equal(top.aboveName, "");
    assert.equal(top.belowName, "Mid Clock");

    const mid = zorder.getZOrderInfo(instances, "bg2", opts);
    assert.equal(mid.canMoveUp, true);
    assert.equal(mid.canMoveDown, true);
    assert.equal(mid.aboveName, "Top Clock");
    assert.equal(mid.belowName, "Bot Clock");

    const bot = zorder.getZOrderInfo(instances, "bg3", opts);
    assert.equal(bot.canMoveUp, true);
    assert.equal(bot.canMoveDown, false);
    assert.equal(bot.aboveName, "Mid Clock");
    assert.equal(bot.belowName, "");
});

test("reorderAction swaps/moves within same layer without disturbing unrelated layers or monitors", () => {
    const instances = [
        makeInst("ov1", "overlay"),
        makeInst("bg1", "background"),
        makeInst("bg_other", "background", { screens: ["DP-2"] }),
        makeInst("bg2", "background"),
        makeInst("bg3", "background")
    ];
    const opts = {
        isDesktop: true,
        showsOnScreenFn: prefs => !prefs || prefs.includes("all") || prefs.includes("DP-1")
    };

    const afterUp = zorder.reorderAction(instances, "bg2", "up", opts);
    assert.deepEqual(afterUp.map(x => x.id), ["ov1", "bg2", "bg_other", "bg1", "bg3"]);

    const afterDown = zorder.reorderAction(afterUp, "bg2", "down", opts);
    assert.deepEqual(afterDown.map(x => x.id), ["ov1", "bg1", "bg_other", "bg2", "bg3"]);

    const afterTop = zorder.reorderAction(instances, "bg3", "top", opts);
    assert.deepEqual(afterTop.map(x => x.id), ["ov1", "bg3", "bg1", "bg_other", "bg2"]);

    const afterBottom = zorder.reorderAction(instances, "bg1", "bottom", opts);
    assert.deepEqual(afterBottom.map(x => x.id), ["ov1", "bg_other", "bg2", "bg3", "bg1"]);

    assert.equal(zorder.reorderAction(instances, "bg1", "up", opts), null);
    assert.equal(zorder.reorderAction(instances, "bg3", "down", opts), null);
});

test("normalizeLayer handles legacy wallpaper and showOnOverlay configs", () => {
    assert.equal(zorder.normalizeLayer({ layer: "wallpaper" }), "background");
    assert.equal(zorder.normalizeLayer({ showOnOverlay: true }), "overlay");
    assert.equal(zorder.normalizeLayer({}), "bottom");
});

test("buildLayerTree orders overlay, bottom, and background subsurface stack front-to-back", () => {
    const instances = [
        makeInst("ov1", "overlay", { name: "Overlay Clock" }),
        makeInst("bg1", "background", { name: "Front Clock" }),
        makeInst("bg_off", "background", { name: "Hidden Clock", enabled: false }),
        makeInst("bg2", "background", { name: "Back Clock" }),
        makeInst("bt1", "bottom", { name: "Bottom Monitor" })
    ];
    const liveSurfaces = [
        { key: "wallpaper:DP-3", screenName: "DP-3", layer: "background", hostKind: "subsurface", kind: "wallpaper", instanceId: "", title: "Wallpaper", namespace: "dms:background", z: -1000, x: 0, y: 0, width: 2560, height: 1440, visible: true, backingVisible: true },
        { key: "depthscape:wallpaper:DP-3", screenName: "DP-3", layer: "background", hostKind: "subsurface", kind: "plugin", instanceId: "", title: "Depthscape Wallpaper", namespace: "dms:background", z: -900, x: 0, y: 0, width: 2560, height: 1440, visible: true, backingVisible: true },
        { key: "depthscape:foreground:DP-3", screenName: "DP-3", layer: "background", hostKind: "subsurface", kind: "plugin", instanceId: "", title: "Depthscape Foreground", namespace: "dms:background", z: 10000, x: 0, y: 0, width: 2560, height: 1440, visible: true, backingVisible: true },
        { key: "widget:DP-3:bg1", screenName: "DP-3", layer: "background", hostKind: "subsurface", kind: "widget", instanceId: "bg1", title: "Front Clock", namespace: "dms:background", z: 4, x: 100, y: 120, width: 300, height: 150, visible: true, backingVisible: true },
        { key: "widget:DP-3:bg2", screenName: "DP-3", layer: "background", hostKind: "subsurface", kind: "widget", instanceId: "bg2", title: "Back Clock", namespace: "dms:background", z: 2, x: 150, y: 180, width: 300, height: 150, visible: true, backingVisible: true }
    ];

    const tree = zorder.buildLayerTree(instances, liveSurfaces, {
        showsOnScreenFn: () => true,
        subsurfaceSupported: true,
        includeDisabled: true
    });

    assert.equal(tree.sections.length, 3);
    assert.deepEqual(Array.from(tree.sections.map(s => s.layer)), ["overlay", "bottom", "background"]);
    assert.deepEqual(Array.from(tree.sections[0].items.map(i => i.instanceId)), ["ov1"]);
    assert.deepEqual(Array.from(tree.sections[1].items.map(i => i.instanceId)), ["bt1"]);

    const bg = tree.sections[2];
    assert.equal(bg.hasSharedParent, true);
    assert.equal(bg.parentNamespace, "dms:background");
    assert.deepEqual(
        Array.from(bg.items.map(i => i.title)),
        ["Depthscape Foreground", "Front Clock", "Back Clock", "Depthscape Wallpaper", "Wallpaper", "Hidden Clock"]
    );
    assert.equal(bg.items[1].canMoveUp, false);
    assert.equal(bg.items[1].canMoveDown, true);
    assert.equal(bg.items[1].belowName, "Back Clock");
    assert.equal(bg.items[2].aboveName, "Front Clock");
    assert.equal(bg.items[2].canMoveDown, false);

    const activeOnly = zorder.buildLayerTree(instances, liveSurfaces, {
        showsOnScreenFn: () => true,
        subsurfaceSupported: true
    });
    assert.equal(activeOnly.sections[2].items.some(i => i.instanceId === "bg_off"), false);
});

test("reorderLayerWidgets and moveWidgetToLayerOrder preserve unrelated items while updating z-order and layer", () => {
    const instances = [
        makeInst("ov1", "overlay"),
        makeInst("bg1", "background"),
        makeInst("bg_off", "background", { enabled: false }),
        makeInst("bg2", "background"),
        makeInst("bt1", "bottom")
    ];

    const reordered = zorder.reorderLayerWidgets(instances, ["bg2", "bg1"]);
    assert.deepEqual(Array.from(reordered.map(x => x.id)), ["ov1", "bg2", "bg_off", "bg1", "bt1"]);
    assert.equal(zorder.reorderLayerWidgets(instances, ["bg1", "bg2"]), null);

    const moved = zorder.moveWidgetToLayerOrder(reordered, "bg2", "overlay", ["bg2", "ov1"]);
    assert.equal(moved.find(x => x.id === "bg2").config.layer, "overlay");
    assert.equal(moved.find(x => x.id === "bg2").config.showOnOverlay, true);
    assert.deepEqual(Array.from(moved.map(x => x.id)), ["bg2", "ov1", "bg_off", "bg1", "bt1"]);
});

test("resolveBackgroundStack, backgroundZMap, and mergeBackgroundOrder allow user ordering across widgets and plugin surfaces", () => {
    const plugins = [
        { stackId: "depthscape:foreground", defaultRole: "front" },
        { stackId: "depthscape:wallpaper", defaultRole: "back" }
    ];
    const widgets = [
        makeInst("bg1", "background", { name: "Front Clock" }),
        makeInst("bg2", "background", { name: "Back Clock" })
    ];

    // Without saved order, front plugin starts above widgets and back plugin below widgets
    const initial = zorder.resolveBackgroundStack([], plugins, widgets);
    assert.deepEqual(Array.from(initial), ["depthscape:foreground", "bg1", "bg2", "depthscape:wallpaper"]);

    // User drags Back Clock above Depthscape Foreground
    const customOrder = zorder.mergeBackgroundOrder(["other_screen_widget"], ["bg2", "depthscape:foreground", "bg1", "depthscape:wallpaper"]);
    assert.deepEqual(Array.from(customOrder), ["other_screen_widget", "bg2", "depthscape:foreground", "bg1", "depthscape:wallpaper"]);

    const resolved = zorder.resolveBackgroundStack(customOrder, plugins, widgets);
    assert.deepEqual(Array.from(resolved), ["bg2", "depthscape:foreground", "bg1", "depthscape:wallpaper"]);

    const zMap = zorder.backgroundZMap(resolved);
    assert.ok(zMap.bg2 > zMap["depthscape:foreground"]);
    assert.ok(zMap["depthscape:foreground"] > zMap.bg1);
    assert.ok(zMap.bg1 > zMap["depthscape:wallpaper"]);

    // buildLayerTree respects saved order and marks plugin items reorderable
    const tree = zorder.buildLayerTree(widgets, [
        { key: "wallpaper:DP-1", screenName: "DP-1", layer: "background", hostKind: "subsurface", kind: "wallpaper", title: "Wallpaper", z: -1000 },
        { key: "depthscape:foreground:DP-1", screenName: "DP-1", layer: "background", hostKind: "subsurface", kind: "plugin", stackId: "depthscape:foreground", defaultRole: "front", title: "Depthscape Foreground", z: zMap["depthscape:foreground"] },
        { key: "depthscape:wallpaper:DP-1", screenName: "DP-1", layer: "background", hostKind: "subsurface", kind: "plugin", stackId: "depthscape:wallpaper", defaultRole: "back", title: "Depthscape Wallpaper", z: zMap["depthscape:wallpaper"] }
    ], {
        showsOnScreenFn: () => true,
        subsurfaceSupported: true,
        backgroundStackOrder: customOrder
    });

    assert.deepEqual(
        Array.from(tree.sections[2].items.map(i => i.title)),
        ["Back Clock", "Depthscape Foreground", "Front Clock", "Depthscape Wallpaper", "Wallpaper"]
    );
    assert.equal(tree.sections[2].items[1].canReorder, true);
    assert.equal(tree.sections[2].items[4].canReorder, false);

    // getZOrderInfo and reorderBackgroundAction step across background plugin surfaces too
    const infoOpts = {
        isDesktop: true,
        showsOnScreenFn: () => true,
        backgroundPlugins: [
            { stackId: "depthscape:foreground", defaultRole: "front", title: "Depthscape Foreground" },
            { stackId: "depthscape:wallpaper", defaultRole: "back", title: "Depthscape Wallpaper" }
        ],
        backgroundStackOrder: []
    };
    const info1 = zorder.getZOrderInfo(widgets, "bg1", infoOpts);
    assert.equal(info1.aboveName, "Depthscape Foreground");
    assert.equal(info1.belowName, "Back Clock");
    assert.equal(info1.canMoveUp, true);

    const movedAboveFg = zorder.reorderBackgroundAction(widgets, [], "bg1", "up", infoOpts);
    assert.deepEqual(
        Array.from(movedAboveFg.backgroundStackOrder),
        ["bg1", "depthscape:foreground", "bg2", "depthscape:wallpaper"]
    );
});

test("coalesceWallpaperLayers merges contiguous foreground layers and collapses unused passes", () => {
    const layers = [
        { id: "foreground", stackId: "wallpaper:zzz:foreground", defaultRole: "front" },
        { id: "characters", stackId: "wallpaper:zzz:characters", defaultRole: "front" }
    ];
    const orderDefault = ["wallpaper:zzz:foreground", "wallpaper:zzz:characters", "w_clock"];
    const zDefault = zorder.backgroundZMap(orderDefault);

    // No visible background widget -> zero overlay slices, base draws full scene
    assert.deepEqual(
        JSON.parse(JSON.stringify(zorder.coalesceWallpaperLayers(orderDefault, zDefault, layers, [], false))),
        { splitLayerIds: [], slices: [] }
    );

    // Overview active -> zero overlay slices
    assert.deepEqual(
        JSON.parse(JSON.stringify(zorder.coalesceWallpaperLayers(orderDefault, zDefault, layers, ["w_clock"], true))),
        { splitLayerIds: [], slices: [] }
    );

    // Clock behind both layers -> both coalesce into 1 slice window above clock
    const onePass = zorder.coalesceWallpaperLayers(orderDefault, zDefault, layers, ["w_clock"], false);
    assert.deepEqual(Array.from(onePass.splitLayerIds), ["characters", "foreground"]);
    assert.equal(onePass.slices.length, 1);
    assert.deepEqual(Array.from(onePass.slices[0].layerIds), ["characters", "foreground"]);
    assert.ok(onePass.slices[0].z > zDefault.w_clock);

    // Clock between foreground and characters -> characters stay in base, only foreground splits out
    const orderSplit = ["wallpaper:zzz:foreground", "w_clock", "wallpaper:zzz:characters"];
    const zSplit = zorder.backgroundZMap(orderSplit);
    const midSplit = zorder.coalesceWallpaperLayers(orderSplit, zSplit, layers, ["w_clock"], false);
    assert.deepEqual(Array.from(midSplit.splitLayerIds), ["foreground"]);
    assert.equal(midSplit.slices.length, 1);
    assert.deepEqual(Array.from(midSplit.slices[0].layerIds), ["foreground"]);
    assert.ok(midSplit.slices[0].z > zSplit.w_clock);

    // Clock above every layer -> zero overlay slices needed
    const orderTop = ["w_clock", "wallpaper:zzz:foreground", "wallpaper:zzz:characters"];
    const zTop = zorder.backgroundZMap(orderTop);
    assert.deepEqual(
        JSON.parse(JSON.stringify(zorder.coalesceWallpaperLayers(orderTop, zTop, layers, ["w_clock"], false))),
        { splitLayerIds: [], slices: [] }
    );

    // Two widgets separating characters and foreground -> 2 distinct slice windows
    const orderTwoGaps = ["wallpaper:zzz:foreground", "w_clock", "wallpaper:zzz:characters", "w_weather"];
    const zTwo = zorder.backgroundZMap(orderTwoGaps);
    const twoSlices = zorder.coalesceWallpaperLayers(orderTwoGaps, zTwo, layers, ["w_clock", "w_weather"], false);
    assert.deepEqual(Array.from(twoSlices.splitLayerIds), ["characters", "foreground"]);
    assert.equal(twoSlices.slices.length, 2);
    assert.deepEqual(Array.from(twoSlices.slices[0].layerIds), ["characters"]);
    assert.deepEqual(Array.from(twoSlices.slices[1].layerIds), ["foreground"]);
    assert.ok(twoSlices.slices[0].z > zTwo.w_weather && twoSlices.slices[0].z < zTwo.w_clock);
    assert.ok(twoSlices.slices[1].z > zTwo.w_clock);
});
