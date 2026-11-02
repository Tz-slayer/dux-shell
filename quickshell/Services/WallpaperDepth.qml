pragma Singleton

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import "../Common/WallpaperDepth.js" as Models
import "../Common/WallpaperFormats.js" as WallpaperFormats

Singleton {
    id: root

    readonly property var log: Log.scoped("WallpaperDepth")
    readonly property bool backendAvailable: DMSService.isConnected && DMSService.capabilities.includes("depthscape")
    readonly property bool spatialSupported: backendAvailable && DMSService.capabilities.includes("depthscape.spatial")
    readonly property var globalKeys: ({
        "occlusion": "wallpaperDepthOcclusion",
        "threshold": "wallpaperDepthThreshold",
        "feather": "wallpaperDepthFeather",
        "spatial": "wallpaperDepthSpatial",
        "spatialTravel": "wallpaperDepthSpatialTravel"
    })
    property var outputs: ({})
    property var spatialPointers: ({})
    property bool _migrating: false

    // Depth and spatial read pixels that must not move, so a video wallpaper
    // never qualifies; its stored flags read back as off until an image returns.
    function allowsDepth(screenName) {
        return !WallpaperFormats.isVideo(SessionData.getMonitorWallpaper(screenName));
    }

    function occlusionFor(screenName) {
        if (!allowsDepth(screenName))
            return false;
        const value = SessionData.getMonitorDepthSetting(screenName, "occlusion");
        return value !== undefined ? value : SettingsData.wallpaperDepthOcclusion;
    }

    function thresholdFor(screenName) {
        const value = SessionData.getMonitorDepthSetting(screenName, "threshold");
        return value !== undefined ? value : SettingsData.wallpaperDepthThreshold;
    }

    function featherFor(screenName) {
        const value = SessionData.getMonitorDepthSetting(screenName, "feather");
        return value !== undefined ? value : SettingsData.wallpaperDepthFeather;
    }

    function modelName() {
        return SettingsData.wallpaperDepthModel;
    }

    function setModel(modelId) {
        SettingsData.set("wallpaperDepthModel", modelId);
    }

    function spatialFor(screenName) {
        if (!spatialSupported || !allowsDepth(screenName))
            return false;
        const value = SessionData.getMonitorDepthSetting(screenName, "spatial");
        return value !== undefined ? value : SettingsData.wallpaperDepthSpatial;
    }

    function spatialTravelFor(screenName) {
        const value = SessionData.getMonitorDepthSetting(screenName, "spatialTravel");
        return value !== undefined ? value : SettingsData.wallpaperDepthSpatialTravel;
    }

    function spatialModel() {
        return SettingsData.wallpaperDepthSpatialModel;
    }

    function setSpatialPointer(screenName, x, y) {
        if (!screenName)
            return;
        const current = spatialPointers[screenName];
        if (current && current.x === x && current.y === y)
            return;
        spatialPointers = Object.assign({}, spatialPointers, {
            [screenName]: {
                x: x,
                y: y
            }
        });
    }

    function spatialPointerFor(screenName) {
        return spatialPointers[screenName] ?? ({
            x: 0,
            y: 0
        });
    }

    function spatialAssetsFor(screenName) {
        const result = outputs[screenName]?.result;
        return result?.spatialBackgroundPath ? result : null;
    }

    function setValue(screenName, key, value) {
        // Depth occlusion and spatial wallpaper are exclusive modes: the mask is
        // computed for a static framing and cannot follow the orbiting scene.
        if (key === "spatial" && value)
            setValue(screenName, "occlusion", false);
        else if (key === "occlusion" && value)
            setValue(screenName, "spatial", false);
        if (screenName) {
            SessionData.setMonitorDepthSetting(screenName, key, value);
            return;
        }
        if (key === "model") {
            setModel(value);
            return;
        }
        if (key === "spatialModel") {
            SettingsData.set("wallpaperDepthSpatialModel", value);
            return;
        }
        const globalKey = globalKeys[key];
        if (globalKey)
            SettingsData.set(globalKey, value);
    }

    function hasOverride(screenName, key) {
        return SessionData.getMonitorDepthSetting(screenName, key) !== undefined;
    }

    function clearValue(screenName, key) {
        if (screenName) {
            SessionData.clearMonitorDepthSetting(screenName, key);
            return;
        }
        if (key === "model") {
            SettingsData.set("wallpaperDepthModel", undefined);
            return;
        }
        if (key === "spatialModel") {
            SettingsData.set("wallpaperDepthSpatialModel", undefined);
            return;
        }
        const globalKey = globalKeys[key];
        if (globalKey)
            SettingsData.set(globalKey, undefined);
    }

    function stateFor(screenName) {
        if (screenName)
            return outputs[screenName] ?? null;
        const names = new Set(Quickshell.screens.map(screen => screen.name));
        const rows = Object.entries(outputs).filter(([name, row]) =>
            names.has(name) && row?.request?.wallpaper === SessionData.getMonitorWallpaper(name)).map(([, row]) => row);
        for (const status of ["error", "processing", "pending", "ready"]) {
            const row = rows.find(item => item.status === status);
            if (row)
                return row;
        }
        return null;
    }

    function retry(screenName) {
        const row = stateFor(screenName);
        if (!backendAvailable || !row?.request)
            return;
        DMSService.sendRequest("depthscape.analyze", row.request);
    }

    function _migrateLegacySettings() {
        if (_migrating || !SettingsData.loaded || !SessionData._hasLoaded)
            return;
        const legacy = SettingsData.pluginSettings?.depthscape;
        if (!legacy || Object.keys(legacy).length === 0)
            return;

        _migrating = true;
        const plan = Models.legacyPlan(legacy);
        for (const key of Object.keys(plan.values))
            setValue("", key, plan.values[key]);
        for (const screenName of Object.keys(plan.monitors))
            SessionData.setMonitorDepthSettings(screenName, plan.monitors[screenName]);
        for (const key of plan.consumed)
            PluginService.savePluginData("depthscape", key, undefined);
        _migrating = false;
        log.info("migrated", plan.consumed.length, "legacy depthscape settings");
    }

    onBackendAvailableChanged: {
        if (!backendAvailable) {
            outputs = {};
            return;
        }
        DMSService.sendRequest("depthscape.getState", null, response => {
            if (response?.result?.outputs)
                root.outputs = response.result.outputs;
        });
    }

    Component.onCompleted: _migrateLegacySettings()

    Connections {
        target: SettingsData
        function onLoadedChanged() { root._migrateLegacySettings(); }
        function onPluginSettingsChanged() { root._migrateLegacySettings(); }
    }

    Connections {
        target: DMSService
        function onDepthscapeStateUpdate(data) {
            root.outputs = data?.outputs ?? ({});
        }
    }
}
