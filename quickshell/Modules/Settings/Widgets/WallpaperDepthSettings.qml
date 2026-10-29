pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import qs.DCommon.Widgets
import qs.DCommon.Widgets

Column {
    id: root

    property string screenName: ""
    property bool perMonitor: false
    property string fillMode: "Fill"
    property string wallpaperPath: ""
    property bool wallpaperIsImage: false

    readonly property string target: perMonitor ? screenName : ""
    readonly property bool enabledEffect: DepthscapeSettings.getSetting(target, "effectEnabled", true)
    readonly property bool usableWallpaper: wallpaperIsImage && fillMode === "Fill"
    readonly property var state: DepthscapeSettings.stateFor(target) ?? ({})
    readonly property bool stateMatchesWallpaper: !perMonitor || state.request?.wallpaper === wallpaperPath
    readonly property var screen: Quickshell.screens.find(s => s.name === screenName) ?? null
    readonly property bool hasWidgets: (SettingsData.desktopWidgetInstances || []).some(inst =>
        inst.enabled && inst.config?.layer === "wallpaper" && inst.config?.depthOcclusion !== false &&
        (!perMonitor || (screen && DesktopWidgetRegistry.showsOnScreen(inst.config?.displayPreferences ?? ["all"], screen))))
    readonly property string statusText: {
        if (!DepthscapeSettings.backendAvailable)
            return I18n.tr("Depthscape backend is unavailable");
        if (!wallpaperIsImage)
            return I18n.tr("Choose an image wallpaper");
        if (fillMode !== "Fill")
            return I18n.tr("Select Fill mode to enable depth effects");
        if (!enabledEffect)
            return I18n.tr("Off");
        if (!DepthscapeSettings.getSetting("", "autoGenerate", true))
            return I18n.tr("Automatic analysis is disabled");
        if (!hasWidgets)
            return I18n.tr("Add a wallpaper-layer widget to use depth occlusion");
        if (!stateMatchesWallpaper)
            return I18n.tr("Waiting for analysis");
        switch (state.status) {
        case "pending":
            return I18n.tr("Waiting for analysis");
        case "processing":
            return I18n.tr("Analyzing wallpaper");
        case "ready":
            return I18n.tr("Ready");
        case "error":
            return state.error || I18n.tr("Wallpaper analysis failed");
        default:
            return I18n.tr("Waiting for analysis");
        }
    }

    width: parent?.width ?? 0
    spacing: Theme.spacingL

    SettingsCard {
        tab: "wallpaper"
        settingKey: "depthscapeEffects"
        tags: ["depth", "spatial", "wallpaper", "occlusion", "parallax"]
        title: I18n.tr("Depth and spatial effects")

        SettingsToggleRow {
            text: I18n.tr("Depth occlusion")
            description: I18n.tr("Allow the wallpaper subject to cover wallpaper-layer widgets")
            enabled: root.usableWallpaper && DepthscapeSettings.backendAvailable
            checked: root.enabledEffect
            onToggled: value => DepthscapeSettings.setSetting(root.target, "effectEnabled", value)
        }

        SettingsToggleRow {
            text: I18n.tr("Spatial wallpaper")
            description: DepthscapeSettings.spatialSupported
                ? I18n.tr("Move the wallpaper scene with the pointer")
                : I18n.tr("Spatial wallpaper is not yet available in the native wallpaper layer")
            enabled: root.usableWallpaper && DepthscapeSettings.backendAvailable && DepthscapeSettings.spatialSupported
            checked: DepthscapeSettings.spatialSupported && DepthscapeSettings.getSetting(root.target, "spatialEnabled", false)
            onToggled: value => DepthscapeSettings.setSetting(root.target, "spatialEnabled", value)
        }

        SettingsRow {
            title: I18n.tr("Status")
            subtitle: root.statusText

            DButton {
                visible: root.stateMatchesWallpaper && root.state.status === "error" && root.enabledEffect && root.usableWallpaper && root.hasWidgets && DepthscapeSettings.backendAvailable && DepthscapeSettings.getSetting("", "autoGenerate", true)
                text: I18n.tr("Retry")
                onClicked: DepthscapeSettings.retry(root.target)
            }
        }
    }

    SettingsCard {
        tab: "wallpaper"
        settingKey: "depthscapeModel"
        tags: ["depth", "model", "threshold", "feather"]
        title: I18n.tr("Depth model and advanced settings")
        collapsible: true
        expanded: false

        SettingsDropdownRow {
            id: modelRow
            readonly property var values: ["small", "base", "large", "v3-small", "v3-base", "v3-large", "birefnet-lite", "birefnet"]
            readonly property var labels: ["Depth Anything V2 Small", "Depth Anything V2 Base", "Depth Anything V2 Large", "Depth Anything V3 Small", "Depth Anything V3 Base", "Depth Anything V3 Large", "BiRefNet Lite", "BiRefNet"]
            readonly property string selectedModel: DepthscapeSettings.getSetting("", "modelType", "small")
            text: I18n.tr("Depth model")
            description: I18n.tr("The selected model is downloaded when needed")
            enabled: DepthscapeSettings.backendAvailable
            options: labels
            currentValue: values.indexOf(selectedModel) >= 0 ? labels[values.indexOf(selectedModel)] : selectedModel
            onValueChanged: value => {
                const index = labels.indexOf(value);
                if (index >= 0)
                    DepthscapeSettings.setSetting("", "modelType", values[index]);
            }
        }

        SettingsToggleRow {
            text: I18n.tr("Automatic analysis")
            description: I18n.tr("Analyze the wallpaper when it changes")
            enabled: DepthscapeSettings.backendAvailable
            checked: DepthscapeSettings.getSetting("", "autoGenerate", true)
            onToggled: value => DepthscapeSettings.setSetting("", "autoGenerate", value)
        }

        SettingsSliderRow {
            text: I18n.tr("Foreground threshold")
            enabled: root.usableWallpaper && DepthscapeSettings.backendAvailable && root.enabledEffect
            minimum: 0
            maximum: 100
            unit: "%"
            value: DepthscapeSettings.getSetting(root.target, "threshold", 30)
            onSliderValueChanged: value => DepthscapeSettings.setSetting(root.target, "threshold", value)
        }

        SettingsSliderRow {
            text: I18n.tr("Edge feather")
            enabled: root.usableWallpaper && DepthscapeSettings.backendAvailable && root.enabledEffect
            minimum: 0
            maximum: 50
            unit: "%"
            value: DepthscapeSettings.getSetting(root.target, "feather", 8)
            onSliderValueChanged: value => DepthscapeSettings.setSetting(root.target, "feather", value)
        }
    }
}
