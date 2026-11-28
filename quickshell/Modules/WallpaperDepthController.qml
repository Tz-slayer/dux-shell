pragma ComponentBehavior: Bound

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
    property var bbox: null
    property real imageWidth: 0
    property real imageHeight: 0
    property string spatialBackgroundPath: ""
    property string spatialForegroundPath: ""
    property string spatialMattePath: ""
    property string spatialInfluencePath: ""
    property string spatialDepthPath: ""
    property string spatialWarning: ""
    property string spatialError: ""
    property string lastError: ""

    readonly property string output: screen?.name ?? ""
    readonly property string settingsScreen: SessionData.perMonitorWallpaper ? output : ""
    readonly property bool occlusionOn: WallpaperDepth.occlusionFor(settingsScreen)
    readonly property bool spatialOn: WallpaperDepth.spatialFor(settingsScreen)
    readonly property real spatialTravel: Math.max(0, Math.min(10, Number(WallpaperDepth.spatialTravelFor(settingsScreen)))) / 100
    readonly property string spatialModel: WallpaperDepth.spatialModel()
    readonly property bool wantsAnalysis: (enabled && occlusionOn) || spatialOn
    readonly property bool canAnalyze: WallpaperDepth.backendAvailable && fillMode === "Fill" && wantsAnalysis && output !== "" && wallpaperPath.startsWith("/")
    readonly property real threshold: Math.max(0, Math.min(1, Number(WallpaperDepth.thresholdFor(settingsScreen)) / 100))
    readonly property real feather: Math.max(0, Math.min(0.5, Number(WallpaperDepth.featherFor(settingsScreen)) / 100))
    readonly property string model: WallpaperDepth.modelName()
    readonly property int maxDimension: {
        if (!screen)
            return 0;
        const scale = CompositorService.getScreenScale(screen) || (screen.devicePixelRatio > 0 ? screen.devicePixelRatio : 1);
        return Math.max(0, Math.round(Math.max(screen.width || 0, screen.height || 0) * scale));
    }
    readonly property bool hasSpatial: spatialOn && spatialBackgroundPath !== "" && spatialForegroundPath !== "" && spatialMattePath !== "" && spatialInfluencePath !== "" && spatialDepthPath !== ""
    readonly property string requestKey: JSON.stringify([canAnalyze, output, wallpaperPath, threshold, feather, model, spatialOn, spatialModel, maxDimension])
    readonly property var depthOutputs: WallpaperDepth.outputs

    onDepthOutputsChanged: updateState(depthOutputs)

    onRequestKeyChanged: {
        maskPath = "";
        bbox = null;
        imageWidth = 0;
        imageHeight = 0;
        lastError = "";
        clearSpatial();
        requestTimer.restart();
    }

    function clearSpatial() {
        spatialBackgroundPath = "";
        spatialForegroundPath = "";
        spatialMattePath = "";
        spatialInfluencePath = "";
        spatialDepthPath = "";
        spatialWarning = "";
        spatialError = "";
    }

    function updateState(data) {
        const row = data?.[output];
        const req = row?.request;
        const matches = canAnalyze && row?.status === "ready" && req?.wallpaper === wallpaperPath
            && req?.model === model && req?.threshold === threshold && req?.feather === feather
            && req?.spatial === spatialOn && (!spatialOn || req?.spatialModel === spatialModel);
        if (!matches) {
            maskPath = "";
            bbox = null;
            imageWidth = 0;
            imageHeight = 0;
            clearSpatial();
            if (canAnalyze && row?.status === "error" && req?.wallpaper === wallpaperPath && row.error && row.error !== lastError) {
                lastError = row.error;
                ToastService.showError(I18n.tr("Failed to analyze the wallpaper"), row.error, "", "wallpaper-depth-" + output);
            }
            return;
        }
        maskPath = occlusionOn ? (row.result?.maskPath ?? "") : "";
        bbox = occlusionOn ? (row.result?.bbox ?? null) : null;
        imageWidth = Number(row.result?.width ?? 0);
        imageHeight = Number(row.result?.height ?? 0);
        if (spatialOn) {
            spatialBackgroundPath = row.result?.spatialBackgroundPath ?? "";
            spatialForegroundPath = row.result?.spatialForegroundPath ?? "";
            spatialMattePath = row.result?.spatialMattePath ?? "";
            spatialInfluencePath = row.result?.spatialInfluencePath ?? "";
            spatialDepthPath = row.result?.spatialDepthPath ?? "";
            spatialWarning = row.result?.spatialWarning ?? "";
            spatialError = row.result?.spatialError ?? "";
        } else {
            clearSpatial();
        }
    }

    property Timer requestTimer: Timer {
        interval: 250
        onTriggered: {
            if (!root.canAnalyze) {
                if (root.output && WallpaperDepth.backendAvailable)
                    DMSService.sendRequest("depthscape.cancel", {
                        output: root.output
                    });
                return;
            }
            DMSService.sendRequest("depthscape.analyze", {
                output: root.output,
                wallpaper: root.wallpaperPath,
                threshold: root.threshold,
                feather: root.feather,
                model: root.model,
                spatial: root.spatialOn,
                spatialModel: root.spatialModel,
                maxDimension: root.maxDimension
            }, response => {
                if (response?.result)
                    root.updateState(response.result);
                else if (response?.error && response.error !== root.lastError) {
                    root.lastError = response.error;
                    ToastService.showError(I18n.tr("Failed to analyze the wallpaper"), response.error, "", "wallpaper-depth-" + root.output);
                }
            });
        }
    }

    Component.onDestruction: {
        if (output && WallpaperDepth.backendAvailable)
            DMSService.sendRequest("depthscape.cancel", {
                output: output
            });
    }
}
