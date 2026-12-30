import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const source = readFileSync(new URL("../Services/DesktopWidgetRegistry.qml", import.meta.url), "utf8");
const functions = source.match(/^    function \w+\([^\n]*\) \{\n[\s\S]*?^    \}/gm);
const editingHandler = source.match(/^    onEditingChanged: \{\n([\s\S]*?)^    \}/m)[1];
const screens = [{ name: "DP-1" }, { name: "DP-2" }];
const plain = value => JSON.parse(JSON.stringify(value));

function registry() {
    const context = vm.createContext({
        editingScreen: "", libraryScreen: "", optionsScreen: "", optionsInstanceId: "",
        selectedScreen: "", selectedInstanceId: "",
        liveGeometryOverrides: {},
    });
    let editing = false;
    Object.defineProperty(context, "editing", {
        get: () => editing,
        set: value => {
            if (editing === value)
                return;
            editing = value;
            vm.runInContext(`(function () {${editingHandler}})()`, context);
        }
    });
    for (const body of functions)
        vm.runInContext(body, context);
    return context;
}

test("right-click editing opens only its screen and leaves other screen widgets interactive", () => {
    const state = registry();
    state.startEditing(screens[1], false);
    assert.equal(state.editingScreen, "DP-2");
    assert.deepEqual(plain(state.screensForEditing(screens)), [screens[1]]);
    assert.equal(state.isEditingScreen(screens[0]), false);
    assert.equal(state.isEditingScreen(screens[1]), true);
    assert.deepEqual(plain(state.screensForEditing([screens[0]])), []);
});

test("library and widget options stay on their requested editing screen", () => {
    const state = registry();
    state.startEditing(screens[0], true);
    assert.equal(state.libraryScreen, "DP-1");
    assert.deepEqual(plain(state.screensForEditing(screens)), [screens[0]]);
    state.editOptions(screens[1], "widget-2");
    assert.equal(state.optionsScreen, "DP-2");
    assert.equal(state.optionsInstanceId, "widget-2");
    assert.equal(state.libraryScreen, "");
    assert.deepEqual(plain(state.screensForEditing(screens)), [screens[1]]);
});

test("global entry resets a previous screen scope and exit clears editing state", () => {
    const state = registry();
    state.editOptions(screens[1], "widget-2");
    state.startEditing(null, false);
    assert.deepEqual(plain(state.screensForEditing(screens)), screens);
    state.editOptions(screens[0], "widget-1");
    state.setSelectedWidget("DP-1", "widget-1");
    assert.equal(state.selectedScreen, "DP-1");
    assert.equal(state.selectedInstanceId, "widget-1");
    state.editing = false;
    assert.deepEqual(plain(state.screensForEditing(screens)), []);
    assert.equal(state.editingScreen, "");
    assert.equal(state.optionsScreen, "");
    assert.equal(state.optionsInstanceId, "");
    assert.equal(state.selectedScreen, "");
    assert.equal(state.selectedInstanceId, "");
    assert.equal(state.isEditingScreen(screens[0]), false);
});
