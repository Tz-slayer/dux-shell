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
    property var modelReadyMap: ({})
    property bool settingUpModel: false
    property string settingUpModelId: ""
    property bool _migrating: false

    // Depth and spatial read static frame pixels, so video wallpapers disable both until an image returns.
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

    function isModelReady(modelId) {
        if (!modelId)
            return false;
        if (modelId === "isnet" && "spatial-isnet" in modelReadyMap)
            return modelReadyMap["spatial-isnet"] === true;
        if (modelId === "isnet-anime" && "spatial-isnet-anime" in modelReadyMap)
            return modelReadyMap["spatial-isnet-anime"] === true;
        return modelReadyMap[modelId] === true;
    }

    function refreshModelStatus() {
        if (!backendAvailable) {
            modelReadyMap = {};
            return;
        }
        DMSService.sendRequest("depthscape.status", { model: modelName() || "small" }, response => {
            const res = response?.result;
            if (!res)
                return;
            const next = {};
            for (const m of (res.availableModels || [])) {
                if (m?.id)
                    next[m.id] = m.ready === true;
            }
            for (const m of (res.foregroundModels || [])) {
                if (m?.id)
                    next[m.id] = m.ready === true;
            }
            root.modelReadyMap = next;
        });
    }

    function setupModel(modelId, onDone) {
        if (!backendAvailable || !modelId || settingUpModel)
            return;
        settingUpModel = true;
        settingUpModelId = modelId;
        DMSService.sendRequest("depthscape.setup", { model: modelId }, response => {
            root.settingUpModel = false;
            root.settingUpModelId = "";
            root.refreshModelStatus();
            if (response?.error) {
                ToastService.showError(I18n.tr("Failed to download model"), response.error, "", "wallpaper-depth-setup");
                if (onDone)
                    onDone(false, response.error);
                return;
            }
            ToastService.showInfo(I18n.tr("Depth model ready"), modelId, "", "wallpaper-depth-setup");
            for (const outputName of Object.keys(root.outputs))
                root.reanalyze(outputName);
            if (onDone)
                onDone(true, "");
        });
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
        // Depth occlusion and spatial wallpaper are exclusive modes on an output.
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

    function reanalyze(screenName) {
        const row = outputs[screenName];
        if (backendAvailable && row?.request)
            DMSService.sendRequest("depthscape.analyze", row.request);
    }

    function stateFor(target) {
        if (target)
            return outputs[target] ?? null;
        for (const screen of (Quickshell.screens || [])) {
            if (screen?.name && outputs[screen.name])
                return outputs[screen.name];
        }
        const firstKey = Object.keys(outputs)[0];
        return firstKey ? outputs[firstKey] : null;
    }

    function retry(target) {
        if (target) {
            reanalyze(target);
            return;
        }
        for (const name of Object.keys(outputs))
            reanalyze(name);
    }

    function _migrateLegacySettings() {
        if (_migrating || !SettingsData.loaded || !SessionData._hasLoaded || SettingsData.wallpaperDepthLegacyMigrated)
            return;
        const legacy = SettingsData.pluginSettings?.depthscape;
        _migrating = true;
        if (legacy && Object.keys(legacy).length > 0) {
            const plan = Models.legacyPlan(legacy);
            for (const key of Object.keys(plan.values))
                setValue("", key, plan.values[key]);
            for (const screenName of Object.keys(plan.monitors))
                SessionData.setMonitorDepthSettings(screenName, plan.monitors[screenName]);
            if (plan.consumed.length > 0)
                log.info("imported", plan.consumed.length, "depthscape plugin settings into native config");
        }
        SettingsData.set("wallpaperDepthLegacyMigrated", true);
        _migrating = false;
    }

    onBackendAvailableChanged: {
        if (!backendAvailable) {
            outputs = {};
            modelReadyMap = {};
            return;
        }
        DMSService.sendRequest("depthscape.getState", null, response => {
            if (response?.result?.outputs)
                root.outputs = response.result.outputs;
        });
        refreshModelStatus();
    }

    Component.onCompleted: _migrateLegacySettings()

    Connections {
        target: SettingsData
        function onLoadedChanged() { root._migrateLegacySettings(); }
        function onPluginSettingsChanged() { root._migrateLegacySettings(); }
    }

    Connections {
        target: SessionData
        function on_HasLoadedChanged() { root._migrateLegacySettings(); }
    }

    Connections {
        target: DMSService
        function onDepthscapeStateUpdate(data) {
            root.outputs = data?.outputs ?? ({});
        }
    }
}
