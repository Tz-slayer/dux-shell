import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";
import { loadScript } from "./qml-script.mjs";

const source = readFileSync(new URL("../Services/DesktopWidgetRegistry.qml", import.meta.url), "utf8");
const functions = source.match(/^    function \w+\([^\n]*\) \{\n[\s\S]*?^    \}/gm);
const WidgetScreens = loadScript(new URL("../Common/DesktopWidgetScreens.js", import.meta.url));
const plain = value => JSON.parse(JSON.stringify(value));

function registry() {
    const writes = [];
    const SessionData = {
        _hasLoaded: true, _parseError: false, _isReadOnly: false,
        desktopWidgetInstancePositions: { original: { "DP-1": { x: 10 }, "DP-2": { x: 20 } } },
        saveSettings() { writes.push({ type: "session", positions: plain(this.desktopWidgetInstancePositions) }); }
    };
    const SettingsData = {
        loaded: true, _parseError: false, isReadOnly: false, displayNameMode: "system",
        desktopWidgetInstances: [{ id: "original", widgetType: "kage", enabled: true, config: { displayPreferences: ["all"] } }],
        desktopBackgroundStackOrder: ["original", "plugin:foreground"],
        saveSettings() { writes.push({ type: "settings", instances: plain(this.desktopWidgetInstances) }); }
    };
    const ShellLayout = { realScreens: [{ name: "DP-1" }, { name: "DP-2" }] };
    const context = vm.createContext({ SettingsData, SessionData, ShellLayout, WidgetScreens });
    for (const body of functions)
        vm.runInContext(body, context);
    return { context, SettingsData, SessionData, ShellLayout, writes };
}

test("migration saves complete positions before publishing instances and is repeatable", () => {
    const { context, SettingsData, writes } = registry();
    context.migrateScreenInstances();
    assert.deepEqual(writes.map(write => write.type), ["session", "settings"]);
    assert.equal(SettingsData.desktopWidgetInstances.length, 2);
    for (const instance of writes[1].instances)
        assert.deepEqual(writes[0].positions[instance.id], { "DP-1": { x: 10 }, "DP-2": { x: 20 } });
    context.migrateScreenInstances();
    assert.equal(writes.length, 2);
});

test("migration waits for both stores, valid settings, writable state and outputs", () => {
    const gates = [
        state => { state.SettingsData.loaded = false; },
        state => { state.SessionData._hasLoaded = false; },
        state => { state.SettingsData._parseError = true; },
        state => { state.SessionData._parseError = true; },
        state => { state.SettingsData.isReadOnly = true; },
        state => { state.SessionData._isReadOnly = true; },
        state => { state.ShellLayout.realScreens = []; }
    ];
    for (const gate of gates) {
        const state = registry();
        gate(state);
        state.context.migrateScreenInstances();
        assert.equal(state.writes.length, 0);
        assert.equal(state.SettingsData.desktopWidgetInstances.length, 1);
    }
});

test("an owned desktop instance is only rendered on its owner even if a plugin writes all", () => {
    const { context } = registry();
    const instance = { screenName: "DP-2", config: { displayPreferences: ["all"] } };
    assert.equal(context.showsInstanceOnScreen(instance, { name: "DP-1" }), false);
    assert.equal(context.showsInstanceOnScreen(instance, { name: "DP-2" }), true);
    assert.equal(context.showsInstanceOnScreen(instance, null), false);
    assert.equal(context.showsInstanceOnScreen({ config: {} }, { name: "DP-1" }), true);
});

test("reset layout only resets instances belonging to the screen being edited", () => {
    const { context, SettingsData, SessionData } = registry();
    SettingsData.desktopWidgetInstances = [
        { id: "first", screenName: "DP-1" },
        { id: "second", screenName: "DP-2" }
    ];
    const resets = [];
    SessionData.resetDesktopWidgetInstanceGeometry = (id, keys) => resets.push([id, plain(keys)]);
    context.resetDesktopLayout({ name: "DP-2" });
    assert.deepEqual(resets, [["second", ["x", "y", "width", "height"]]]);
});
