import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";
import { loadScript } from "./qml-script.mjs";

const source = readFileSync(new URL("../Common/SettingsData.qml", import.meta.url), "utf8");
const create = source.match(/^    function createDesktopWidgetInstance\([^\n]*\) \{\n[\s\S]*?^    \}/m)[0];
const duplicate = source.match(/^    function duplicateDesktopWidgetInstance\([^\n]*\) \{\n[\s\S]*?^    \}/m)[0];
const resolver = loadScript(new URL("../Common/LayoutResolver.js", import.meta.url));
const plain = value => JSON.parse(JSON.stringify(value));

function settings(screens) {
    const context = vm.createContext({
        desktopWidgetInstances: [], lockScreenWidgetInstances: [], greeterWidgetInstances: [],
        widgetInstanceIdPrefixes: { desktopWidgetInstances: "dw_", lockScreenWidgetInstances: "lw_", greeterWidgetInstances: "gw_" },
        getScreenModelIndex: screen => resolver.screenModelIndex(screen, screens),
        ShellLayout: { realScreens: screens },
        CompositorService: { getFocusedScreen: () => screens[screens.length - 1] ?? null },
        saveSettings() {}
    });
    context.root = context;
    vm.runInContext(create, context);
    context.getDesktopWidgetInstance = id => context.desktopWidgetInstances.find(instance => instance.id === id);
    context.widgetInstanceListKey = () => "desktopWidgetInstances";
    vm.runInContext(duplicate, context);
    return context;
}

test("editor creation persists only its screen, including among identical display models", () => {
    const screens = [
        { name: "DP-1", model: "Monitor", x: 0, y: 0 },
        { name: "DP-2", model: "Monitor", x: 2560, y: 0 }
    ];
    const store = settings(screens);
    const defaults = { displayPreferences: ["all"], transparency: 0.8 };
    const instance = store.createDesktopWidgetInstance("desktopClock", "Clock", defaults, "desktopWidgetInstances", screens[1]);
    const prefs = plain(instance.config.displayPreferences);
    assert.deepEqual(prefs, [{ name: "DP-2", model: "Monitor", modelIndex: 1 }]);
    assert.equal(instance.screenName, "DP-2");
    assert.equal(instance.config.transparency, 0.8);
    for (const mode of ["system", "model"]) {
        assert.equal(resolver.screenMatches(screens[0], prefs, screens, mode), false);
        assert.equal(resolver.screenMatches(screens[1], prefs, screens, mode), true);
    }
    assert.deepEqual(plain(store.desktopWidgetInstances[0].config.displayPreferences), prefs);
    assert.deepEqual(defaults.displayPreferences, ["all"]);
});

test("an editor screen without a model still gets a connector preference", () => {
    const screen = { name: "DP-3" };
    const store = settings([screen]);
    const instance = store.createDesktopWidgetInstance("kage", "Kage", {}, "desktopWidgetInstances", screen);
    assert.deepEqual(plain(instance.config.displayPreferences), [{ name: "DP-3", model: "" }]);
});

test("settings-page creation uses the focused screen while lock and greeter keep their defaults", () => {
    const screen = { name: "DP-1", model: "Monitor" };
    const store = settings([screen]);
    const defaults = { displayPreferences: ["all"] };
    const desktop = store.createDesktopWidgetInstance("desktopClock", "Clock", defaults);
    assert.equal(desktop.screenName, "DP-1");
    assert.deepEqual(plain(desktop.config.displayPreferences), [{ name: "DP-1", model: "Monitor" }]);
    for (const list of ["lockScreenWidgetInstances", "greeterWidgetInstances"]) {
        const instance = store.createDesktopWidgetInstance("lockDate", "Date", {}, list, screen);
        assert.deepEqual(plain(instance.config), { syncPositionAcrossScreens: true });
    }
});

test("creation before outputs are known defers screen ownership without inventing a display", () => {
    const store = settings([]);
    const instance = store.createDesktopWidgetInstance("desktopClock", "Clock", { displayPreferences: ["all"] });
    assert.equal(instance.screenName, undefined);
    assert.deepEqual(plain(instance.config.displayPreferences), ["all"]);
});

test("duplicating keeps the source display even when focus is on another screen", () => {
    const screens = [{ name: "DP-1" }, { name: "DP-2" }];
    const store = settings(screens);
    const original = store.createDesktopWidgetInstance("kage", "Kage", { nested: { activeId: "a" } }, "desktopWidgetInstances", screens[0]);
    const copy = store.duplicateDesktopWidgetInstance(original.id);
    assert.equal(copy.screenName, "DP-1");
    assert.notEqual(copy.id, original.id);
    copy.config.nested.activeId = "b";
    assert.equal(original.config.nested.activeId, "a");
});
