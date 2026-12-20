import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

function functions(source, indent, context) {
    const pattern = new RegExp(`^${indent}function (\\w+)\\(([^)]*)\\)(?:: \\w+)? \\{([\\s\\S]*?)^${indent}\\}`, "gm");
    for (const [, name, parameters, body] of source.matchAll(pattern)) {
        const args = parameters.replace(/:\s*\w+/g, "");
        vm.runInContext(`function ${name}(${args}) {${body}}`, context);
    }
    return context;
}

const popoutServiceSource = readFileSync(new URL("../Services/PopoutService.qml", import.meta.url), "utf8");

test("PopoutService keeps popouts resident while still defer-unloading settings", () => {
    const unloaderBlock = popoutServiceSource.match(/readonly property var _deferredUnloaders:\s*\((\{[\s\S]*?\n\s*\})\)/);
    assert.ok(unloaderBlock, "_deferredUnloaders property should exist");

    let settingsUnloaded = 0;
    let timerRestarts = 0;
    const context = vm.createContext({
        _pendingUnloads: {},
        unloadTimer: { restart: () => { timerRestarts++; } }
    });
    vm.runInContext(`var _deferredUnloaders = ${unloaderBlock[1]};`, context);
    functions(popoutServiceSource, "    ", context);
    context.unloadSettingsNow = () => { settingsUnloaded++; };

    assert.deepEqual(Object.keys(context._deferredUnloaders), ["settings"]);

    for (const key of ["controlCenter", "dankDash", "notificationCenter", "appDrawer", "clipboardHistory", "battery"]) {
        context._scheduleUnload(key);
    }
    assert.equal(timerRestarts, 0, "popouts must not schedule deferred unloads");
    assert.deepEqual(context._pendingUnloads, {});

    context._scheduleUnload("settings");
    assert.equal(timerRestarts, 1, "settings modal still schedules deferred unload");
    context._flushPendingUnloads();
    assert.equal(settingsUnloaded, 1);
});

test("PopoutService staggered warmup loads async and stops permanently when finished", () => {
    const screen = { name: "DP-2" };
    let disableWarmUp = "";
    let timerRestarts = 0;
    const warmed = [];
    const lazyLoader = {
        active: false,
        loading: false,
        item: null,
        set activeAsync(v) {
            this.active = v;
        }
    };
    const stdLoader = {
        active: false,
        status: 0,
        item: null
    };

    const context = vm.createContext({
        Loader: { Ready: 1 },
        Quickshell: {
            env: key => (key === "DMS_DISABLE_WARMUP" ? disableWarmUp : ""),
            screens: [screen]
        },
        CompositorService: { getFocusedScreen: () => screen },
        BatteryService: { batteryAvailable: true },
        _warmUpIndex: 0,
        warmUpTimer: {
            interval: 0,
            restart: () => { timerRestarts++; }
        },
        controlCenterLoader: lazyLoader,
        dankDashPopoutLoader: stdLoader,
        notificationCenterLoader: null,
        processListPopoutLoader: null,
        clipboardHistoryPopoutLoader: null,
        appDrawerLoader: null,
        vpnPopoutLoader: null,
        systemUpdateLoader: null,
        colorPickerPopoutLoader: null,
        batteryPopoutLoader: null
    });
    functions(popoutServiceSource, "    ", context);
    context.root = context;
    context._warmUpLoaders = () => [lazyLoader, stdLoader];

    disableWarmUp = "1";
    context.scheduleWarmUp();
    assert.equal(timerRestarts, 0);

    disableWarmUp = "";
    context.scheduleWarmUp();
    assert.equal(timerRestarts, 1);
    assert.equal(context.warmUpTimer.interval, 4000);

    context._stepWarmUp();
    assert.equal(lazyLoader.active, true);
    assert.equal(context._warmUpIndex, 0);
    assert.equal(context.warmUpTimer.interval, 300);

    lazyLoader.item = {
        shouldBeVisible: false,
        warmUp: s => warmed.push(["cc", s.name])
    };
    context._stepWarmUp();
    assert.deepEqual(warmed, [["cc", "DP-2"]]);
    assert.equal(context._warmUpIndex, 1);
    assert.equal(context.warmUpTimer.interval, 650);

    context._stepWarmUp();
    assert.equal(stdLoader.active, true);
    stdLoader.status = 1; // Loader.Ready
    stdLoader.item = {
        shouldBeVisible: false,
        warmUp: s => warmed.push(["dash", s.name])
    };
    const restartsBeforeDone = timerRestarts;
    context._stepWarmUp();
    assert.deepEqual(warmed, [["cc", "DP-2"], ["dash", "DP-2"]]);
    assert.equal(context._warmUpIndex, 2);
    assert.equal(timerRestarts, restartsBeforeDone, "warmup timer must stop once all loaders finish");
});
