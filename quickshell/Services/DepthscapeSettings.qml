pragma Singleton

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import "../Common/DepthscapeSettings.js" as DepthSettings

Singleton {
    id: root

    readonly property var settings: SettingsData.pluginSettings.depthscape ?? ({})
    readonly property bool backendAvailable: DMSService.isConnected && DMSService.capabilities.includes("depthscape")
    readonly property bool spatialSupported: false
    property var outputs: ({})

    function getSetting(screenName, key, fallback) {
        return DepthSettings.resolve(settings, screenName, key, fallback);
    }

    function setSetting(screenName, key, value) {
        if (screenName && key === "effectEnabled" && settings["effect_enabled_" + screenName] !== undefined)
            PluginService.savePluginData("depthscape", "effect_enabled_" + screenName, undefined);
        PluginService.savePluginData("depthscape", DepthSettings.settingKey(screenName, key), value);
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

    Connections {
        target: DMSService
        function onDepthscapeStateUpdate(data) {
            root.outputs = data?.outputs ?? ({});
        }
    }
}
