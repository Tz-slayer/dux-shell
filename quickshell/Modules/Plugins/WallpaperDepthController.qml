import QtQuick
import qs.Common
import qs.Services

QtObject {
    id: root

    required property var screen
    required property string wallpaperPath
    required property string fillMode
    required property bool enabled

    property string maskPath: ""
    property string maskWallpaperPath: ""
    property string lastError: ""
    readonly property string output: screen?.name ?? ""
    readonly property string settingsScreen: SessionData.perMonitorWallpaper ? output : ""
    readonly property bool modelBusy: PluginService.pluginDaemonInstances.depthscape?.modelBusy ?? false
    readonly property bool available: DMSService.isConnected && DMSService.capabilities.includes("depthscape")
    readonly property real threshold: Math.max(0, Math.min(1, Number(DepthscapeSettings.getSetting(settingsScreen, "threshold", 30)) / 100))
    readonly property real feather: Math.max(0, Math.min(0.5, Number(DepthscapeSettings.getSetting(settingsScreen, "feather", 8)) / 100))
    readonly property string model: DepthscapeSettings.getSetting("", "modelType", "small")
    readonly property bool effectEnabled: DepthscapeSettings.getSetting(settingsScreen, "effectEnabled", true) !== false
    readonly property bool canAnalyze: available && enabled && fillMode === "Fill" && effectEnabled && !modelBusy && DepthscapeSettings.getSetting("", "autoGenerate", true) !== false && output !== "" && wallpaperPath.startsWith("/")
    readonly property string requestKey: JSON.stringify([canAnalyze, output, wallpaperPath, threshold, feather, model])

    onRequestKeyChanged: {
        maskPath = "";
        maskWallpaperPath = "";
        lastError = "";
        if (!canAnalyze && available && output)
            DMSService.sendRequest("depthscape.cancel", { output: output });
        requestTimer.restart();
    }

    function updateState(data) {
        const row = data?.outputs?.[output];
        const req = row?.request;
        if (canAnalyze && row?.status === "error" && req?.wallpaper === wallpaperPath && row.error && row.error !== lastError) {
            lastError = row.error;
            ToastService.showError(I18n.tr("Depthscape analysis failed"), row.error, "", "depthscape-" + output);
        }
        if (!canAnalyze || row?.status !== "ready" || req?.wallpaper !== wallpaperPath || req?.model !== model || req?.threshold !== threshold || req?.feather !== feather) {
            maskPath = "";
            maskWallpaperPath = "";
            return;
        }
        maskPath = row.result?.maskPath ?? "";
        maskWallpaperPath = maskPath ? wallpaperPath : "";
    }

    property Timer requestTimer: Timer {
        interval: 250
        onTriggered: {
            if (!root.available || !root.output)
                return;
            if (!root.canAnalyze) {
                DMSService.sendRequest("depthscape.cancel", { output: root.output });
                return;
            }
            DMSService.sendRequest("depthscape.analyze", {
                output: root.output,
                wallpaper: root.wallpaperPath,
                threshold: root.threshold,
                feather: root.feather,
                model: root.model,
                spatial: false
            }, response => {
                if (response?.result)
                    root.updateState(response.result);
                else if (response?.error && response.error !== root.lastError) {
                    root.lastError = response.error;
                    ToastService.showError(I18n.tr("Depthscape analysis failed"), response.error, "", "depthscape-" + root.output);
                }
            });
        }
    }

    property Connections backendEvents: Connections {
        target: DMSService
        function onDepthscapeStateUpdate(data) { root.updateState(data); }
    }

    Component.onCompleted: requestTimer.restart()
}
