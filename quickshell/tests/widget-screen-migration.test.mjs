import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const migration = loadScript(new URL("../Common/DesktopWidgetScreens.js", import.meta.url));
const plain = value => JSON.parse(JSON.stringify(value));
const screens = [
    { name: "DP-1", model: "Monitor", width: 2560, height: 1440, x: 0, y: 0 },
    { name: "DP-2", model: "Monitor", width: 1920, height: 1080, x: 2560, y: 0 }
];
const widget = (id, prefs = ["all"], extra = {}) => ({
    id, widgetType: "kage", name: "Kage", enabled: true,
    config: { displayPreferences: prefs, activeId: "animation", transparency: 0.7 },
    ...extra
});

test("all-display instances split with independent settings and all saved positions", () => {
    const instances = [widget("shared", ["all"], { enabled: false, group: "group-1" })];
    const positions = { shared: { "Monitor-0": { x: 10, y: 20, width: 300 }, "Monitor-1": { x: 90, y: 40, width: 200 } } };
    const before = plain({ instances, positions });
    const result = migration.split(instances, positions, ["wallpaper", "shared", "foreground"], screens, "model");
    assert.ok(result);
    assert.deepEqual(plain(result.instances.map(instance => instance.screenName)), ["DP-1", "DP-2"]);
    assert.equal(result.instances[0].id, "shared");
    const copy = result.instances[1];
    assert.notEqual(copy.id, "shared");
    assert.equal(copy.positionSourceId, "shared");
    for (const instance of result.instances) {
        assert.equal(instance.enabled, false);
        assert.equal(instance.group, "group-1");
        assert.equal(instance.name, "Kage");
        assert.deepEqual(plain(result.positions[instance.id]), positions.shared);
        assert.equal(instance.config.displayPreferences.length, 1);
    }
    assert.deepEqual(plain(result.backgroundOrder), ["wallpaper", "shared", copy.id, "foreground"]);
    copy.config.activeId = "other";
    result.positions[copy.id]["Monitor-1"].x = 123;
    assert.equal(result.instances[0].config.activeId, "animation");
    assert.equal(result.positions.shared["Monitor-1"].x, 90);
    assert.deepEqual(plain({ instances, positions }), before);
});

test("synchronized fractional positions and anchor metadata survive splitting", () => {
    const instance = widget("synced", ["all"]);
    instance.config.syncPositionAcrossScreens = true;
    const positions = { synced: { _synced: { x: 0.1, y: 0.2, width: 250, height: 400, anchorX: "end", anchorY: "center" } } };
    const result = migration.split([instance], positions, [], screens, "system");
    assert.ok(result);
    for (const copy of result.instances) {
        assert.equal(copy.config.syncPositionAcrossScreens, true);
        assert.deepEqual(plain(result.positions[copy.id]), positions.synced);
    }
});

test("explicit multi-screen assignments retain disconnected owners without moving them", () => {
    const instance = widget("multi", [{ name: "DP-2", model: "Monitor", modelIndex: 1 }, { name: "HDMI-A-1", model: "TV" }]);
    const positions = { multi: { "DP-2": { x: 20 }, TV: { x: 70 } } };
    const result = migration.split([instance], positions, [], screens, "system");
    assert.deepEqual(plain(result.instances.map(copy => copy.screenName)), ["DP-2", "HDMI-A-1"]);
    assert.deepEqual(plain(result.instances[1].config.displayPreferences), [{ name: "HDMI-A-1", model: "TV" }]);
    assert.deepEqual(plain(result.positions[result.instances[1].id]), { ...positions.multi, "HDMI-A-1": positions.multi.TV });
});

test("single model-index assignment remains a single instance even with identical models", () => {
    const instance = widget("one", [{ name: "old-port", model: "Monitor", modelIndex: 1 }]);
    const result = migration.split([instance], {}, [], screens, "model");
    assert.deepEqual(plain(result.instances.map(copy => copy.screenName)), ["DP-2"]);
    assert.equal(result.instances[0].id, "one");
    assert.equal(result.instances[0].config.displayPreferences[0].modelIndex, 1);
});

test("all-display saved disconnected connector positions receive independent owners", () => {
    const positions = { old: { "DP-3": { x: 65 }, "DP-1": { x: 10 } } };
    const result = migration.split([widget("old")], positions, [], screens, "system");
    assert.deepEqual(plain(result.instances.map(copy => copy.screenName)), ["DP-1", "DP-2", "DP-3"]);
});

test("empty or absent preferences follow all displays but no screens waits for discovery", () => {
    for (const prefs of [[], undefined]) {
        const result = migration.split([widget("old", prefs)], {}, [], screens, "system");
        assert.equal(result.instances.length, 2);
    }
    assert.equal(migration.split([widget("old")], {}, [], [], "system"), null);
    const offline = migration.split([widget("off", [{ name: "DP-9", model: "Offline" }])], {}, [], [], "system");
    assert.equal(offline.instances[0].screenName, "DP-9");
});

test("split is idempotent and adding a display cannot expand migrated owners", () => {
    const first = migration.split([widget("old")], {}, [], screens, "system");
    assert.equal(migration.split(first.instances, first.positions, first.backgroundOrder, screens, "system"), null);
    assert.equal(migration.split(first.instances, first.positions, first.backgroundOrder, screens.concat({ name: "DP-3", model: "New" }), "model"), null);
});

test("partial settings-first write repairs only missing clone positions from its source", () => {
    const positions = { old: { "DP-1": { x: 12 }, "DP-2": { x: 34 } } };
    const first = migration.split([widget("old")], positions, [], screens, "system");
    const copy = first.instances[1];
    const repaired = migration.split(first.instances, positions, first.backgroundOrder, screens, "system");
    assert.deepEqual(plain(repaired.positions[copy.id]), positions.old);
    const edited = { ...repaired.positions, [copy.id]: { "DP-2": { x: 99 } } };
    assert.equal(migration.split(repaired.instances, edited, repaired.backgroundOrder, screens, "system"), null);
});

test("generated IDs avoid existing instance collisions and are repeatable", () => {
    const collision = widget("old_screen_DP-2", [{ name: "DP-1", model: "Monitor" }], { screenName: "DP-1" });
    const instances = [widget("old"), collision];
    const result = migration.split(instances, {}, ["old", collision.id], screens, "system");
    assert.equal(new Set(result.instances.map(copy => copy.id)).size, 3);
    assert.notEqual(result.instances[1].id, collision.id);
    assert.deepEqual(plain(migration.split(instances, {}, ["old", collision.id], screens, "system")), plain(result));
});

test("owned instances reject a later all-display compatibility preference", () => {
    const instance = widget("owned", ["all"], { screenName: "DP-2" });
    const result = migration.split([instance], {}, [], screens, "model");
    assert.equal(result.instances.length, 1);
    assert.deepEqual(plain(result.instances[0].config.displayPreferences), [{ name: "DP-2", model: "Monitor", modelIndex: 1 }]);
    assert.equal(migration.split(result.instances, result.positions, result.backgroundOrder, screens, "model"), null);
});

test("unresolved model-only preferences wait without assigning a wrong screen", () => {
    const instance = widget("offline", ["Unplugged display"]);
    const positions = { offline: { "Unplugged display": { x: 44 } } };
    assert.equal(migration.split([instance], positions, [], screens, "model"), null);
});

test("archived offline model positions create only the missing owner when it reconnects", () => {
    const online = [screens[0]];
    const positions = { old: { "DP-1": { x: 10 }, OtherModel: { x: 75, y: 35, width: 225 } } };
    const first = migration.split([widget("old")], positions, ["old"], online, "model");
    assert.deepEqual(plain(first.instances[0].pendingScreenKeys), ["OtherModel"]);
    const unrelated = online.concat({ name: "HDMI-A-1", model: "Unrelated", x: 4000, y: 0 });
    assert.equal(migration.split(first.instances, first.positions, first.backgroundOrder, unrelated, "system"), null);
    const reconnected = unrelated.concat({ name: "DP-9", model: "OtherModel", x: 7000, y: 0 });
    const second = migration.split(first.instances, first.positions, first.backgroundOrder, reconnected, "system");
    assert.deepEqual(plain(second.instances.map(instance => instance.screenName)), ["DP-1", "DP-9"]);
    assert.equal(second.instances[0].pendingScreenKeys, undefined);
    assert.equal(second.instances[1].pendingScreenKeys, undefined);
    assert.deepEqual(plain(second.positions[second.instances[1].id].OtherModel), positions.old.OtherModel);
    assert.deepEqual(plain(second.positions[second.instances[1].id]["DP-9"]), positions.old.OtherModel);
    assert.equal(migration.split(second.instances, second.positions, second.backgroundOrder, reconnected, "system"), null);
});

test("pending model-index keys resolve after a duplicate model reconnects without cloning current owner twice", () => {
    const positions = { old: { "Monitor-0": { x: 10 }, "Monitor-1": { x: 90 } } };
    const first = migration.split([widget("old")], positions, ["old"], [screens[0]], "system");
    assert.deepEqual(plain(first.instances[0].pendingScreenKeys), ["Monitor-0", "Monitor-1"]);
    const second = migration.split(first.instances, first.positions, first.backgroundOrder, screens, "system");
    assert.deepEqual(plain(second.instances.map(instance => instance.screenName)), ["DP-1", "DP-2"]);
    assert.equal(second.instances[0].pendingScreenKeys, undefined);
    assert.equal(second.instances[1].pendingScreenKeys, undefined);
    assert.deepEqual(plain(second.positions[second.instances[1].id]["Monitor-1"]), { x: 90 });
    assert.deepEqual(plain(second.positions[second.instances[1].id]["DP-2"]), { x: 90 });
    assert.deepEqual(plain(second.positions.old["DP-1"]), { x: 10 });
});

test("pending offline owners keep their original settings and synchronized geometry while online owner is edited", () => {
    const instance = widget("old");
    instance.config.syncPositionAcrossScreens = true;
    const positions = { old: { _synced: { x: 0.2, y: 0.3, width: 200 }, OtherModel: { x: 55 } } };
    const first = migration.split([instance], positions, [], [screens[0]], "system");
    first.instances[0].config.activeId = "new-animation";
    first.instances[0].config.transparency = 0.1;
    first.positions.old._synced.x = 0.8;
    const connected = [screens[0], { name: "DP-9", model: "OtherModel" }];
    const second = migration.split(first.instances, first.positions, [], connected, "system");
    const clone = second.instances.find(copy => copy.screenName === "DP-9");
    assert.equal(clone.config.activeId, "animation");
    assert.equal(clone.config.transparency, 0.7);
    assert.deepEqual(plain(second.positions[clone.id]._synced), positions.old._synced);
    assert.equal(second.instances[0].config.activeId, "new-animation");
    for (const copy of second.instances) {
        assert.equal(copy.pendingScreenKeys, undefined);
        assert.equal(copy.pendingScreenConfig, undefined);
        assert.equal(copy.pendingScreenPositions, undefined);
    }
});
