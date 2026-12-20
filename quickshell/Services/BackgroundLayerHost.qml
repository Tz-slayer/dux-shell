pragma Singleton
pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common
import "../Common/WidgetZOrder.js" as WidgetZOrder

Singleton {
    id: root
    readonly property bool supported: ("subsurfaceSupported" in Quickshell) && Quickshell.subsurfaceSupported
    property var _windows: ({})
    property var _surfaces: ({})
    property int surfaceRevision: 0
    property int _pluginRevision: 0
    property int _widgetRevision: 0

    readonly property var orderedBackgroundStack: {
        void _pluginRevision;
        void SettingsData.desktopBackgroundStackOrder;
        void SettingsData.desktopWidgetInstances;
        const plugins = [];
        const seenPlugins = new Set();
        for (const key in _surfaces) {
            const entry = _surfaces[key];
            if (!entry || entry.kind !== "plugin" || entry.layer !== "background")
                continue;
            const sid = entry.stackId || entry.namespace || key;
            if (!sid || seenPlugins.has(sid))
                continue;
            seenPlugins.add(sid);
            plugins.push({
                stackId: sid,
                defaultRole: entry.defaultRole || (sid.indexOf("foreground") !== -1 ? "front" : "back")
            });
        }
        const bgWidgets = (SettingsData.desktopWidgetInstances || []).filter(inst =>
            inst && inst.enabled !== false && WidgetZOrder.normalizeLayer(inst.config) === "background"
        );
        return WidgetZOrder.resolveBackgroundStack(
            SettingsData.desktopBackgroundStackOrder || [],
            plugins,
            bgWidgets
        );
    }

    readonly property var backgroundZMap: WidgetZOrder.backgroundZMap(orderedBackgroundStack)

    function stackZFor(stackId, fallbackZ) {
        if (!stackId)
            return fallbackZ;
        const map = backgroundZMap;
        return (map && stackId in map) ? map[stackId] : fallbackZ;
    }

    function registerWindow(screenName, win) {
        if (!screenName)
            return;
        if (_windows[screenName] === win)
            return;
        const next = Object.assign({}, _windows);
        if (win)
            next[screenName] = win;
        else
            delete next[screenName];
        _windows = next;
    }

    function windowForScreen(screenName) {
        return screenName ? (_windows[screenName] ?? null) : null;
    }

    function _sameEntry(a, b) {
        if (!a || !b)
            return a === b;
        return a.screenName === b.screenName
            && a.layer === b.layer
            && a.hostKind === b.hostKind
            && a.kind === b.kind
            && a.stackId === b.stackId
            && a.defaultRole === b.defaultRole
            && a.instanceId === b.instanceId
            && a.title === b.title
            && a.namespace === b.namespace
            && a.z === b.z
            && a.x === b.x
            && a.y === b.y
            && a.width === b.width
            && a.height === b.height
            && a.visible === b.visible
            && a.backingVisible === b.backingVisible;
    }

    function registerSurface(key, info) {
        if (!key || !info)
            return;
        const prev = _surfaces[key];
        if (_sameEntry(prev, info))
            return;
        const pluginChanged = (prev?.kind === "plugin" && prev?.layer === "background") || (info.kind === "plugin" && info.layer === "background");
        const widgetChanged = (prev?.kind === "widget" && prev?.layer === "background") || (info.kind === "widget" && info.layer === "background");
        // Mutate in place so only explicit revision counters below wake observers (avoiding spurious backgroundZMap churn).
        _surfaces[key] = info;
        surfaceRevision++;
        if (pluginChanged && (
            prev?.kind !== info.kind
            || prev?.layer !== info.layer
            || prev?.stackId !== info.stackId
            || prev?.namespace !== info.namespace
            || prev?.defaultRole !== info.defaultRole
        ))
            _pluginRevision++;
        if (widgetChanged && (
            prev?.kind !== info.kind
            || prev?.layer !== info.layer
            || prev?.screenName !== info.screenName
            || prev?.visible !== info.visible
        ))
            _widgetRevision++;
    }

    function unregisterSurface(key) {
        if (!key || !(key in _surfaces))
            return;
        const prev = _surfaces[key];
        delete _surfaces[key];
        surfaceRevision++;
        if (prev?.kind === "plugin" && prev?.layer === "background")
            _pluginRevision++;
        if (prev?.kind === "widget" && prev?.layer === "background")
            _widgetRevision++;
    }

    function surfacesForScreen(screenName) {
        void surfaceRevision;
        if (!screenName)
            return [];
        const out = [];
        for (const key in _surfaces) {
            const entry = _surfaces[key];
            if (entry && entry.screenName === screenName)
                out.push(Object.assign({ key: key }, entry));
        }
        return out;
    }

    function pluginSurfacesForScreen(screenName) {
        void surfaceRevision;
        const out = [];
        const seen = new Set();
        for (const key in _surfaces) {
            const entry = _surfaces[key];
            if (!entry || entry.kind !== "plugin" || entry.layer !== "background")
                continue;
            if (screenName && entry.screenName !== screenName)
                continue;
            const sid = entry.stackId || entry.namespace || key;
            if (!sid || seen.has(sid))
                continue;
            seen.add(sid);
            out.push({
                stackId: sid,
                defaultRole: entry.defaultRole || (sid.indexOf("foreground") !== -1 ? "front" : "back"),
                title: entry.title || sid
            });
        }
        return out;
    }

    function hasVisibleBackgroundWidget(screenName) {
        void _widgetRevision;
        if (!screenName)
            return false;
        for (const key in _surfaces) {
            const entry = _surfaces[key];
            if (entry && entry.screenName === screenName && entry.kind === "widget" && entry.layer === "background" && entry.visible)
                return true;
        }
        return false;
    }

    function visibleBackgroundWidgetIds(screenName) {
        void _widgetRevision;
        if (!screenName)
            return [];
        const ids = [];
        for (const key in _surfaces) {
            const entry = _surfaces[key];
            if (entry && entry.screenName === screenName && entry.kind === "widget" && entry.layer === "background" && entry.visible && entry.instanceId)
                ids.push(entry.instanceId);
        }
        return ids;
    }

    function hasOccludingPluginAbove(screenName, widgetZ) {
        void surfaceRevision;
        if (!screenName)
            return false;
        for (const key in _surfaces) {
            const entry = _surfaces[key];
            if (entry && entry.screenName === screenName && entry.kind === "plugin" && entry.layer === "background" && entry.visible && entry.z > widgetZ)
                return true;
        }
        return false;
    }
}
