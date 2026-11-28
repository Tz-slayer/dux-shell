pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import qs.DCommon.Widgets
import "../../../Common/WallpaperDepth.js" as Models
import "../../../Common/WallpaperFormats.js" as WallpaperFormats
import "../../../Common/WidgetZOrder.js" as WidgetZOrder

Column {
    id: root

    property string screenName: ""
    property bool perMonitor: false
    property string fillMode: "Fill"
    property string wallpaperPath: ""
    property bool wallpaperIsImage: false

    readonly property string target: perMonitor ? screenName : ""
    readonly property bool perScreen: target !== ""
    readonly property bool depthEnabled: WallpaperDepth.occlusionFor(target)
    readonly property bool spatialEnabled: WallpaperDepth.spatialFor(target)
    readonly property bool wallpaperIsVideo: WallpaperFormats.isVideo(wallpaperPath)
    readonly property bool usableWallpaper: wallpaperIsImage && !wallpaperIsVideo && fillMode === "Fill"
    readonly property var depthState: WallpaperDepth.stateFor(target) ?? ({})
    readonly property bool stateMatchesWallpaper: !perMonitor || depthState.request?.wallpaper === wallpaperPath
    readonly property var screen: Quickshell.screens.find(s => s.name === screenName) ?? null
    readonly property bool hasWidgets: (SettingsData.desktopWidgetInstances || []).some(inst =>
        inst.enabled !== false && WidgetZOrder.normalizeLayer(inst.config) === "background" && inst.config?.depthOcclusion !== false &&
        (!perMonitor || (screen && DesktopWidgetRegistry.showsOnScreen(inst.config?.displayPreferences ?? ["all"], screen))))
    readonly property bool selectedDepthModelReady: WallpaperDepth.isModelReady(WallpaperDepth.modelName())
    readonly property bool selectedSpatialModelReady: WallpaperDepth.isModelReady(WallpaperDepth.spatialModel())
    readonly property string statusText: {
        if (!WallpaperDepth.backendAvailable)
            return I18n.tr("Depth analysis is unavailable");
        if (!wallpaperIsImage || wallpaperIsVideo)
            return I18n.tr("Select an image wallpaper");
        if (fillMode !== "Fill")
            return I18n.tr("Select Fill mode to enable depth occlusion");
        if (!depthEnabled && !spatialEnabled)
            return I18n.tr("Off");
        if (depthEnabled && !spatialEnabled && !hasWidgets)
            return I18n.tr("Add a background-layer desktop widget to enable depth occlusion");
        if (!stateMatchesWallpaper)
            return I18n.tr("Waiting for the wallpaper to be analyzed");
        switch (depthState.status) {
        case "pending":
            return I18n.tr("Waiting for the wallpaper to be analyzed");
        case "processing":
            return I18n.tr("Analyzing wallpaper");
        case "ready":
            if (root.spatialEnabled && depthState.result?.spatialError)
                return depthState.result.spatialError;
            return depthState.result?.spatialWarning ? depthState.result.spatialWarning : I18n.tr("Ready");
        case "error":
            return depthState.error || I18n.tr("Failed to analyze the wallpaper");
        default:
            return I18n.tr("Waiting for the wallpaper to be analyzed");
        }
    }

    width: parent?.width ?? 0
    spacing: Theme.spacingL

    SettingsCard {
        tab: "wallpaper"
        settingKey: "wallpaperDepthOcclusion"
        tags: ["depth", "spatial", "wallpaper", "occlusion", "parallax"]
        title: I18n.tr("Depth & Spatial")

        SettingsToggleRow {
            settingKey: "wallpaperDepthOcclusion"
            resetKeys: root.perScreen ? [] : ["wallpaperDepthOcclusion"]
            modified: root.perScreen ? WallpaperDepth.hasOverride(root.target, "occlusion") : !SettingsData.isDefault(["wallpaperDepthOcclusion"])
            resetByKeys: !root.perScreen
            onResetRequested: {
                if (root.perScreen)
                    WallpaperDepth.clearValue(root.target, "occlusion");
            }
            text: I18n.tr("Depth occlusion")
            description: I18n.tr("Allow the wallpaper subject to cover background-layer widgets")
            enabled: root.usableWallpaper && WallpaperDepth.backendAvailable
            checked: root.depthEnabled
            onToggled: value => WallpaperDepth.setValue(root.target, "occlusion", value)
        }

        SettingsRow {
            title: I18n.tr("Status")
            subtitle: root.statusText

            DButton {
                visible: root.stateMatchesWallpaper && root.depthState.status === "error" && (root.depthEnabled || root.spatialEnabled) && root.usableWallpaper && WallpaperDepth.backendAvailable && (root.spatialEnabled || root.hasWidgets)
                text: I18n.tr("Retry")
                onClicked: WallpaperDepth.retry(root.target)
            }
        }

        SettingsDropdownRow {
            readonly property var models: Models.modelsFor("depth")
            readonly property var values: models.map(model => model.id)
            readonly property var labels: models.map(model => model.label)
            readonly property string selectedModel: WallpaperDepth.modelName()
            settingKey: "wallpaperDepthModel"
            resetKeys: ["wallpaperDepthModel"]
            text: I18n.tr("Depth model")
            description: root.selectedDepthModelReady
                ? I18n.tr("Estimates scene depth for occlusion and spatial parallax")
                : I18n.tr("Model not downloaded yet")
            enabled: WallpaperDepth.backendAvailable
            options: labels
            currentValue: values.indexOf(selectedModel) >= 0 ? labels[values.indexOf(selectedModel)] : selectedModel
            onValueChanged: value => {
                const index = labels.indexOf(value);
                if (index >= 0)
                    WallpaperDepth.setModel(values[index]);
            }
        }

        SettingsRow {
            visible: WallpaperDepth.backendAvailable && !root.selectedDepthModelReady && Object.keys(WallpaperDepth.modelReadyMap).length > 0
            title: I18n.tr("Download depth model")
            subtitle: WallpaperDepth.settingUpModel && WallpaperDepth.settingUpModelId === WallpaperDepth.modelName()
                ? I18n.tr("Downloading model...")
                : WallpaperDepth.modelName()

            DButton {
                text: WallpaperDepth.settingUpModel && WallpaperDepth.settingUpModelId === WallpaperDepth.modelName()
                    ? I18n.tr("Downloading...")
                    : I18n.tr("Download")
                enabled: !WallpaperDepth.settingUpModel
                onClicked: WallpaperDepth.setupModel(WallpaperDepth.modelName())
            }
        }

        SettingsSliderRow {
            visible: root.depthEnabled
            settingKey: "wallpaperDepthThreshold"
            resetKeys: root.perScreen ? [] : ["wallpaperDepthThreshold"]
            modified: root.perScreen ? WallpaperDepth.hasOverride(root.target, "threshold") : !SettingsData.isDefault(["wallpaperDepthThreshold"])
            resetByKeys: !root.perScreen
            onResetRequested: {
                if (root.perScreen)
                    WallpaperDepth.clearValue(root.target, "threshold");
            }
            text: I18n.tr("Foreground threshold")
            description: I18n.tr("Share of the frame treated as foreground")
            enabled: root.usableWallpaper && WallpaperDepth.backendAvailable
            minimum: 0
            maximum: 100
            unit: "%"
            value: WallpaperDepth.thresholdFor(root.target)
            onSliderValueChanged: value => WallpaperDepth.setValue(root.target, "threshold", value)
        }

        SettingsSliderRow {
            visible: root.depthEnabled
            settingKey: "wallpaperDepthFeather"
            resetKeys: root.perScreen ? [] : ["wallpaperDepthFeather"]
            modified: root.perScreen ? WallpaperDepth.hasOverride(root.target, "feather") : !SettingsData.isDefault(["wallpaperDepthFeather"])
            resetByKeys: !root.perScreen
            onResetRequested: {
                if (root.perScreen)
                    WallpaperDepth.clearValue(root.target, "feather");
            }
            text: I18n.tr("Edge feather")
            enabled: root.usableWallpaper && WallpaperDepth.backendAvailable
            minimum: 0
            maximum: 50
            unit: "%"
            value: WallpaperDepth.featherFor(root.target)
            onSliderValueChanged: value => WallpaperDepth.setValue(root.target, "feather", value)
        }

        SettingsToggleRow {
            settingKey: "wallpaperDepthSpatial"
            resetKeys: root.perScreen ? [] : ["wallpaperDepthSpatial"]
            modified: root.perScreen ? WallpaperDepth.hasOverride(root.target, "spatial") : !SettingsData.isDefault(["wallpaperDepthSpatial"])
            resetByKeys: !root.perScreen
            onResetRequested: {
                if (root.perScreen)
                    WallpaperDepth.clearValue(root.target, "spatial");
            }
            text: I18n.tr("Spatial wallpaper")
            description: WallpaperDepth.spatialSupported
                ? I18n.tr("Move the wallpaper scene with the pointer")
                : I18n.tr("Spatial wallpaper requires a depthscape-engine build with --spatial support")
            enabled: root.usableWallpaper && WallpaperDepth.spatialSupported
            checked: root.spatialEnabled
            onToggled: value => WallpaperDepth.setValue(root.target, "spatial", value)
        }

        SettingsDropdownRow {
            readonly property var models: Models.modelsFor("subject")
            readonly property var values: models.map(model => model.id)
            readonly property var labels: models.map(model => model.label)
            readonly property string selectedModel: WallpaperDepth.spatialModel()
            visible: root.spatialEnabled
            settingKey: "wallpaperDepthSpatialModel"
            resetKeys: ["wallpaperDepthSpatialModel"]
            text: I18n.tr("Foreground model")
            description: root.selectedSpatialModelReady
                ? I18n.tr("Cuts the subject that moves in front of the background")
                : I18n.tr("Model not downloaded yet")
            enabled: WallpaperDepth.spatialSupported
            options: labels
            currentValue: values.indexOf(selectedModel) >= 0 ? labels[values.indexOf(selectedModel)] : selectedModel
            onValueChanged: value => {
                const index = labels.indexOf(value);
                if (index >= 0)
                    WallpaperDepth.setValue("", "spatialModel", values[index]);
            }
        }

        SettingsRow {
            visible: root.spatialEnabled && WallpaperDepth.spatialSupported && !root.selectedSpatialModelReady && Object.keys(WallpaperDepth.modelReadyMap).length > 0
            title: I18n.tr("Download foreground model")
            subtitle: WallpaperDepth.settingUpModel && WallpaperDepth.settingUpModelId === WallpaperDepth.spatialModel()
                ? I18n.tr("Downloading model...")
                : WallpaperDepth.spatialModel()

            DButton {
                text: WallpaperDepth.settingUpModel && WallpaperDepth.settingUpModelId === WallpaperDepth.spatialModel()
                    ? I18n.tr("Downloading...")
                    : I18n.tr("Download")
                enabled: !WallpaperDepth.settingUpModel
                onClicked: WallpaperDepth.setupModel(WallpaperDepth.spatialModel())
            }
        }

        SettingsSliderRow {
            visible: root.spatialEnabled
            settingKey: "wallpaperDepthSpatialTravel"
            resetKeys: root.perScreen ? [] : ["wallpaperDepthSpatialTravel"]
            modified: root.perScreen ? WallpaperDepth.hasOverride(root.target, "spatialTravel") : !SettingsData.isDefault(["wallpaperDepthSpatialTravel"])
            resetByKeys: !root.perScreen
            onResetRequested: {
                if (root.perScreen)
                    WallpaperDepth.clearValue(root.target, "spatialTravel");
            }
            text: I18n.tr("Motion amplitude")
            enabled: root.usableWallpaper && WallpaperDepth.spatialSupported
            minimum: 0
            maximum: 10
            unit: "%"
            value: WallpaperDepth.spatialTravelFor(root.target)
            onSliderValueChanged: value => WallpaperDepth.setValue(root.target, "spatialTravel", value)
        }
    }
}
