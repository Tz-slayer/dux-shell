pragma Singleton
pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common
import "../Common/settings/SettingsSpec.js" as Spec
import "../Common/WidgetZOrder.js" as WidgetZOrder
import "SysmonCatalog.js" as SysmonCatalog
import "../Common/DesktopWidgetScreens.js" as WidgetScreens

Singleton {
    id: root
    property var registeredWidgets: ({})
    property var registeredWidgetsList: []
    property bool editing: false
    property string editingScreen: ""
    property string libraryScreen: ""
    property string optionsScreen: ""
    property string optionsInstanceId: ""
    property string selectedScreen: ""
    property string selectedInstanceId: ""
    property var liveWidgetMetrics: ({})
    property var liveGeometryOverrides: ({})

    signal registryChanged

    function finishEditing() {
        editing = false;
    }

    onEditingChanged: {
        if (editing)
            return;
        editingScreen = "";
        libraryScreen = "";
        optionsScreen = "";
        optionsInstanceId = "";
        selectedScreen = "";
        selectedInstanceId = "";
        liveGeometryOverrides = ({});
    }

    function setLiveWidgetMetrics(key, metrics) {
        if (!key || !metrics)
            return;
        const cur = liveWidgetMetrics[key];
        if (cur && cur.minWidth === metrics.minWidth && cur.minHeight === metrics.minHeight
            && cur.forceSquare === metrics.forceSquare && cur.aspectRatio === metrics.aspectRatio
            && cur.resizable === metrics.resizable && cur.supportsSpatialQuad === metrics.supportsSpatialQuad
            && cur.supports2dSpatial === metrics.supports2dSpatial && cur.supports3dSpatial === metrics.supports3dSpatial
            && cur.spatialActiveMode === metrics.spatialActiveMode && cur.spatialSelfManaged === metrics.spatialSelfManaged
            && cur.spatialEditMode === metrics.spatialEditMode && cur.defaultWidth === metrics.defaultWidth
            && cur.defaultHeight === metrics.defaultHeight
            && JSON.stringify(cur.spatialCapabilities) === JSON.stringify(metrics.spatialCapabilities)
            && JSON.stringify(cur.spatialQuadPreview) === JSON.stringify(metrics.spatialQuadPreview)
            && JSON.stringify(cur.spatialCubePreview) === JSON.stringify(metrics.spatialCubePreview))
            return;
        const next = Object.assign({}, liveWidgetMetrics);
        next[key] = metrics;
        liveWidgetMetrics = next;
    }

    function clearLiveWidgetMetrics(key) {
        if (!key || !(key in liveWidgetMetrics))
            return;
        const next = Object.assign({}, liveWidgetMetrics);
        delete next[key];
        liveWidgetMetrics = next;
    }

    function liveMetricsFor(screenName, instanceId) {
        if (!instanceId)
            return null;
        return liveWidgetMetrics[(screenName || "") + ":" + instanceId] ?? null;
    }

    function liveMetricsForInstance(instanceId, screenName = "") {
        if (!instanceId)
            return null;
        if (screenName) {
            const exact = liveWidgetMetrics[screenName + ":" + instanceId];
            if (exact)
                return exact;
        }
        const suffix = ":" + instanceId;
        for (const key in liveWidgetMetrics) {
            if (key.endsWith(suffix))
                return liveWidgetMetrics[key];
        }
        return null;
    }

    function setLiveGeometryOverride(instanceId, patch) {
        if (!instanceId || !patch)
            return;
        const next = Object.assign({}, liveGeometryOverrides);
        next[instanceId] = Object.assign({}, liveGeometryOverrides[instanceId] ?? {}, patch);
        liveGeometryOverrides = next;
    }

    function clearLiveGeometryOverride(instanceId) {
        if (!instanceId || !(instanceId in liveGeometryOverrides))
            return;
        const next = Object.assign({}, liveGeometryOverrides);
        delete next[instanceId];
        liveGeometryOverrides = next;
    }

    function startEditing(screen, openLibrary) {
        editingScreen = screen?.name ?? "";
        libraryScreen = openLibrary ? (screen?.name ?? "") : "";
        editing = true;
    }

    function isEditingScreen(screen) {
        return editing && (editingScreen === "" || screen?.name === editingScreen);
    }

    function screensForEditing(screens) {
        return screens.filter(screen => isEditingScreen(screen));
    }

    function migrateScreenInstances() {
        if (!SettingsData.loaded || !SessionData._hasLoaded || SettingsData._parseError || SessionData._parseError || SettingsData.isReadOnly || SessionData._isReadOnly || ShellLayout.realScreens.length === 0)
            return;
        const result = WidgetScreens.split(SettingsData.desktopWidgetInstances, SessionData.desktopWidgetInstancePositions, SettingsData.desktopBackgroundStackOrder, ShellLayout.realScreens, SettingsData.displayNameMode);
        if (!result)
            return;
        // Publish positions first so newly created instances never save their default geometry over them.
        SessionData.desktopWidgetInstancePositions = result.positions;
        SessionData.saveSettings();
        SettingsData.desktopWidgetInstances = result.instances;
        SettingsData.desktopBackgroundStackOrder = result.backgroundOrder;
        SettingsData.saveSettings();
    }

    Connections {
        target: SettingsData
        function onLoadedChanged() { Qt.callLater(root.migrateScreenInstances); }
        function onDesktopWidgetInstancesChanged() { Qt.callLater(root.migrateScreenInstances); }
    }

    Connections {
        target: SessionData
        function onLoaded() { Qt.callLater(root.migrateScreenInstances); }
    }

    Connections {
        target: ShellLayout
        function onRealScreensChanged() { Qt.callLater(root.migrateScreenInstances); }
    }

    function setSelectedWidget(screenName, instanceId) {
        selectedScreen = instanceId ? (screenName || "") : "";
        selectedInstanceId = instanceId || "";
    }

    function editOptions(screen, instanceId) {
        optionsScreen = screen?.name ?? "";
        optionsInstanceId = instanceId;
        startEditing(screen, false);
    }

    Component.onCompleted: {
        registerBuiltins();
        registerLockBuiltins();
        Qt.callLater(syncPluginWidgets);
        Qt.callLater(migrateScreenInstances);
    }

    Connections {
        target: PluginService
        function onPluginLoaded(pluginId) {
            if (PluginService.hasDesktopComponents(pluginId))
                syncPluginWidgets();
        }
        function onPluginUnloaded(pluginId) {
            syncPluginWidgets();
        }
        function onPluginListUpdated() {
            syncPluginWidgets();
        }
    }

    function registerBuiltins() {
        registerWidget({
            id: "desktopClock",
            name: I18n.tr("Clock"),
            icon: "schedule",
            description: I18n.tr("Analog, digital, stacked, expressive, or overlapping clock", "Desktop clock widget description"),
            type: "builtin",
            component: "qs.Modules.BuiltinDesktopPlugins.DesktopClockWidget",
            settingsComponent: "qs.Modules.Settings.DesktopWidgetSettings.ClockSettings",
            greeter: true,
            defaultConfig: getDefaultClockConfig(),
            defaultSize: {
                width: 280,
                height: 180
            }
        });

        registerWidget({
            id: "systemMonitor",
            name: I18n.tr("System Monitor", "System monitor widget name"),
            icon: "monitoring",
            description: I18n.tr("CPU, memory, network, and disk monitoring", "System monitor widget description"),
            type: "builtin",
            component: "qs.Modules.BuiltinDesktopPlugins.SystemMonitorWidget",
            settingsComponent: "qs.Modules.Settings.DesktopWidgetSettings.SystemMonitorSettings",
            defaultConfig: getDefaultSystemMonitorConfig(),
            defaultSize: {
                width: 320,
                height: 480
            }
        });

        registerWidget({
            id: "desktopLyrics",
            name: I18n.tr("Desktop lyrics"),
            icon: "lyrics",
            description: I18n.tr("Show synchronized lyrics on the desktop", "Desktop lyrics widget description"),
            type: "builtin",
            component: "qs.Modules.BuiltinDesktopPlugins.DesktopLyricsWidget",
            defaultConfig: {
                showOnOverlay: true,
                clickThrough: true,
                displayPreferences: ["all"]
            },
            defaultSize: {
                width: 880,
                height: 220
            }
        });
    }

    function registerLockBuiltins() {
        const lockWidget = (id, name, icon, greeter) => registerWidget({
                id: id,
                name: name,
                icon: icon,
                description: "",
                type: "builtin",
                lockOnly: true,
                greeter: greeter,
                defaultConfig: Spec.SPEC.lockScreenWidgetInstances.def.find(inst => inst.widgetType === id)?.config ?? {},
                defaultSize: {
                    width: 200,
                    height: 200
                }
            });
        lockWidget("lockDate", I18n.tr("Date"), "event", true);
        lockWidget("lockAuth", I18n.tr("Password"), "lock", true);
        lockWidget("lockNotifications", I18n.tr("Notifications"), "notifications", false);
        lockWidget("lockStatus", I18n.tr("Status"), "wifi", true);
        lockWidget("lockPower", I18n.tr("Power"), "power_settings_new", true);
        registerWidget({
            id: "greeterSession",
            name: I18n.tr("Session", "greeter session picker widget"),
            icon: "login",
            description: "",
            type: "builtin",
            lockOnly: true,
            greeterOnly: true,
            greeter: true,
            defaultConfig: Spec.greeterSessionDefault().config,
            defaultSize: {
                width: 200,
                height: 48
            }
        });
    }

    function getDefaultClockConfig() {
        return {
            style: "analog",
            transparency: 0.8,
            thickness: 0.5,
            colorMode: "primary",
            customColor: "#ffffff",
            showDate: true,
            showAnalogNumbers: false,
            showAnalogSeconds: true,
            displayPreferences: ["all"]
        };
    }

    function getDefaultSystemMonitorConfig() {
        return Object.assign(SysmonCatalog.defaultDesktopConfig(), {
            transparency: 0.8,
            colorMode: "primary",
            customColor: "#ffffff",
            displayPreferences: ["all"]
        });
    }

    function registerWidget(widgetDef) {
        if (!widgetDef?.id)
            return;

        const newMap = Object.assign({}, registeredWidgets);
        newMap[widgetDef.id] = widgetDef;
        registeredWidgets = newMap;
        _updateWidgetsList();
        registryChanged();
    }

    function unregisterWidget(widgetId) {
        if (!registeredWidgets[widgetId])
            return;

        const newMap = Object.assign({}, registeredWidgets);
        delete newMap[widgetId];
        registeredWidgets = newMap;
        _updateWidgetsList();
        registryChanged();
    }

    function getWidget(widgetType) {
        return registeredWidgets[widgetType] ?? null;
    }

    function getDefaultConfig(widgetType) {
        const widget = getWidget(widgetType);
        if (!widget)
            return {};

        switch (widgetType) {
        case "desktopClock":
            return getDefaultClockConfig();
        case "systemMonitor":
            return getDefaultSystemMonitorConfig();
        }
        return JSON.parse(JSON.stringify(widget.defaultConfig ?? {}));
    }

    function showsInstanceOnScreen(instance, screen) {
        if (instance?.screenName)
            return instance.screenName === screen?.name;
        return showsOnScreen(instance?.config?.displayPreferences, screen);
    }

    function resetDesktopLayout(screen) {
        for (const instance of SettingsData.desktopWidgetInstances || []) {
            if (showsInstanceOnScreen(instance, screen))
                SessionData.resetDesktopWidgetInstanceGeometry(instance.id, ["x", "y", "width", "height"]);
        }
    }

    function showsOnScreen(prefs, screen) {
        if (!Array.isArray(prefs) || prefs.length === 0 || prefs.includes("all"))
            return true;
        const screenKey = SettingsData.getScreenDisplayName(screen);
        return prefs.some(p => {
            if (typeof p === "string")
                return p === screenKey || p === screen?.name;
            return p?.name === screen?.name || p === screenKey;
        });
    }

    function getDefaultSize(widgetType) {
        const widget = getWidget(widgetType);
        return widget?.defaultSize ?? {
            width: 200,
            height: 200
        };
    }

    function syncPluginWidgets() {
        const desktopPlugins = PluginService.pluginDesktopComponents;
        const availablePlugins = PluginService.availablePlugins;
        const currentPluginIds = [];

        for (const widgetType in desktopPlugins) {
            currentPluginIds.push(widgetType);
            const basePluginId = PluginService.pluginIdForWidgetType(widgetType);
            const plugin = availablePlugins[basePluginId];
            if (!plugin)
                continue;

            if (registeredWidgets[widgetType]?.type === "plugin")
                continue;

            const entry = (plugin.desktopWidgets || []).find(w => w.widgetType === widgetType) || null;
            registerWidget({
                id: widgetType,
                name: entry?.name || plugin.name || widgetType,
                icon: entry?.icon || plugin.icon || "extension",
                description: entry?.description ?? plugin.description ?? "",
                type: "plugin",
                component: null,
                settingsComponent: PluginService.pluginComponentUrl(basePluginId, entry?.settingsPath || plugin.settingsPath) || null,
                defaultConfig: {
                    displayPreferences: ["all"]
                },
                defaultSize: entry?.defaultSize || {
                    width: 200,
                    height: 200
                },
                pluginInfo: plugin
            });
        }

        const toRemove = [];
        for (const widgetId in registeredWidgets) {
            const widget = registeredWidgets[widgetId];
            if (widget.type !== "plugin")
                continue;
            if (!currentPluginIds.includes(widgetId))
                toRemove.push(widgetId);
        }

        for (const widgetId of toRemove) {
            unregisterWidget(widgetId);
        }
    }

    function _updateWidgetsList() {
        const result = [];
        for (const key in registeredWidgets) {
            result.push(registeredWidgets[key]);
        }
        result.sort((a, b) => {
            if (a.type === "builtin" && b.type !== "builtin")
                return -1;
            if (a.type !== "builtin" && b.type === "builtin")
                return 1;
            return (a.name || "").localeCompare(b.name || "");
        });
        registeredWidgetsList = result;
    }

    function getBuiltinWidgets() {
        return registeredWidgetsList.filter(w => w.type === "builtin" && !w.lockOnly);
    }

    function getDesktopWidgets() {
        return registeredWidgetsList.filter(w => !w.lockOnly);
    }

    function getLockWidgets() {
        return registeredWidgetsList.filter(w => !w.greeterOnly);
    }

    function getGreeterWidgets() {
        return registeredWidgetsList.filter(w => w.greeter);
    }

    function getListWidgets(listKey) {
        switch (listKey) {
        case "lockScreenWidgetInstances":
            return getLockWidgets();
        case "greeterWidgetInstances":
            return getGreeterWidgets();
        }
        return getDesktopWidgets();
    }

    function getPluginWidgets() {
        return registeredWidgetsList.filter(w => w.type === "plugin");
    }

    function getAllWidgets() {
        return registeredWidgetsList;
    }

    function instanceDisplayName(inst) {
        if (!inst)
            return "";
        return inst.name || getWidget(inst.widgetType)?.name || inst.widgetType || inst.id || "";
    }

    function _zOrderOptions(listKey, screen) {
        const isDesktop = listKey === "desktopWidgetInstances";
        if (isDesktop) {
            void BackgroundLayerHost.surfaceRevision;
            void SettingsData.desktopBackgroundStackOrder;
        }
        return {
            isDesktop: isDesktop,
            showsOnScreenFn: screen ? (prefs => showsOnScreen(prefs ?? ["all"], screen)) : null,
            getNameFn: inst => instanceDisplayName(inst),
            backgroundPlugins: isDesktop ? BackgroundLayerHost.pluginSurfacesForScreen(screen?.name ?? "") : [],
            backgroundStackOrder: isDesktop ? (SettingsData.desktopBackgroundStackOrder || []) : []
        };
    }

    function getZOrderInfo(instanceId, screen = null) {
        if (!instanceId)
            return null;
        const listKey = SettingsData.widgetInstanceListKey(instanceId);
        const instances = SettingsData[listKey] || [];
        return WidgetZOrder.getZOrderInfo(instances, instanceId, _zOrderOptions(listKey, screen));
    }

    function moveWidgetZOrder(instanceId, action, screen = null) {
        if (!instanceId)
            return false;
        const listKey = SettingsData.widgetInstanceListKey(instanceId);
        const instances = SettingsData[listKey] || [];
        const opts = _zOrderOptions(listKey, screen);
        const target = instances.find(inst => inst && inst.id === instanceId);
        if (opts.isDesktop && target && WidgetZOrder.normalizeLayer(target.config) === "background" && (opts.backgroundPlugins.length > 0 || opts.backgroundStackOrder.length > 0)) {
            const result = WidgetZOrder.reorderBackgroundAction(instances, opts.backgroundStackOrder, instanceId, action, opts);
            if (!result)
                return false;
            SettingsData.desktopBackgroundStackOrder = result.backgroundStackOrder;
            if (result.instances)
                SettingsData[listKey] = result.instances;
            SettingsData.saveSettings();
            return true;
        }
        const reordered = WidgetZOrder.reorderAction(instances, instanceId, action, opts);
        if (!reordered)
            return false;
        SettingsData[listKey] = reordered;
        if (opts.isDesktop) {
            const bgIds = reordered.filter(inst => inst && inst.enabled !== false && WidgetZOrder.normalizeLayer(inst.config) === "background").map(inst => inst.id);
            const nextOrder = WidgetZOrder.syncWidgetsInBackgroundOrder(SettingsData.desktopBackgroundStackOrder, bgIds);
            if (nextOrder)
                SettingsData.desktopBackgroundStackOrder = nextOrder;
        }
        SettingsData.saveSettings();
        return true;
    }

    function setWidgetLayer(instanceId, targetLayer) {
        if (!instanceId)
            return;
        SettingsData.updateDesktopWidgetInstanceConfig(instanceId, {
            layer: targetLayer,
            showOnOverlay: targetLayer === "overlay"
        });
        if (targetLayer !== "background") {
            const trimmed = WidgetZOrder.removeFromBackgroundOrder(SettingsData.desktopBackgroundStackOrder, instanceId);
            if (trimmed)
                SettingsData.set("desktopBackgroundStackOrder", trimmed);
        }
    }

    function reorderWidgetsInLayer(orderedWidgetIds) {
        const instances = SettingsData.desktopWidgetInstances || [];
        const reordered = WidgetZOrder.reorderLayerWidgets(instances, orderedWidgetIds);
        if (!reordered)
            return false;
        SettingsData.set("desktopWidgetInstances", reordered);
        return true;
    }

    function reorderBackgroundStack(orderedStackIds, orderedWidgetIds) {
        const current = SettingsData.desktopBackgroundStackOrder || [];
        const nextOrder = WidgetZOrder.mergeBackgroundOrder(current, orderedStackIds);
        let changed = JSON.stringify(current) !== JSON.stringify(nextOrder);
        if (changed)
            SettingsData.desktopBackgroundStackOrder = nextOrder;

        const instances = SettingsData.desktopWidgetInstances || [];
        const reordered = WidgetZOrder.reorderLayerWidgets(instances, orderedWidgetIds);
        if (reordered) {
            SettingsData.desktopWidgetInstances = reordered;
            changed = true;
        }
        if (changed)
            SettingsData.saveSettings();
        return changed;
    }

    function moveWidgetToLayerOrder(instanceId, targetLayer, orderedTargetWidgetIds, orderedBackgroundStackIds = []) {
        if (!instanceId)
            return false;
        const instances = SettingsData.desktopWidgetInstances || [];
        const updated = WidgetZOrder.moveWidgetToLayerOrder(instances, instanceId, targetLayer, orderedTargetWidgetIds);
        if (!updated)
            return false;
        SettingsData.desktopWidgetInstances = updated;
        if (targetLayer === "background" && Array.isArray(orderedBackgroundStackIds) && orderedBackgroundStackIds.length > 0) {
            SettingsData.desktopBackgroundStackOrder = WidgetZOrder.mergeBackgroundOrder(SettingsData.desktopBackgroundStackOrder, orderedBackgroundStackIds);
        } else if (targetLayer !== "background") {
            const trimmed = WidgetZOrder.removeFromBackgroundOrder(SettingsData.desktopBackgroundStackOrder, instanceId);
            if (trimmed)
                SettingsData.desktopBackgroundStackOrder = trimmed;
        }
        SettingsData.saveSettings();
        return true;
    }

    function getLayerTree(screen, includeDisabled = false) {
        void BackgroundLayerHost.surfaceRevision;
        const instances = SettingsData.desktopWidgetInstances || [];
        const screenName = screen?.name ?? "";
        const liveSurfaces = screenName ? BackgroundLayerHost.surfacesForScreen(screenName) : [];
        const screenKey = screen ? SettingsData.getScreenDisplayName(screen) : "";
        return WidgetZOrder.buildLayerTree(instances, liveSurfaces, {
            showsOnScreenFn: screen ? (prefs => showsOnScreen(prefs ?? ["all"], screen)) : null,
            getNameFn: inst => instanceDisplayName(inst),
            subsurfaceSupported: BackgroundLayerHost.supported,
            includeDisabled: includeDisabled,
            backgroundStackOrder: SettingsData.desktopBackgroundStackOrder || [],
            getGeometryFn: inst => {
                if (!screenKey)
                    return null;
                const posMap = SessionData.desktopWidgetInstancePositions?.[inst.id];
                const saved = posMap?.[screenKey] ?? posMap?.["_synced"];
                const def = getWidget(inst.widgetType);
                const w = saved?.width ?? def?.defaultSize?.width ?? 280;
                const h = saved?.height ?? def?.defaultSize?.height ?? 180;
                const x = saved?.x !== undefined ? saved.x : ((screen?.width ?? 1920) - w) / 2;
                const y = saved?.y !== undefined ? saved.y : ((screen?.height ?? 1080) - h) / 2;
                return { x: x, y: y, width: w, height: h };
            }
        });
    }
}
