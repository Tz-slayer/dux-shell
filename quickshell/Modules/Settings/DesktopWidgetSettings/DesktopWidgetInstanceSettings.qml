import QtQuick
import Quickshell
import qs.Common
import qs.Services
import qs.Modules.Plugins
import qs.Modules.Settings.Widgets

Column {
    id: root
    property string instanceId: ""
    property var instanceData: null
    property bool showOptions: true
    property bool showAppearance: true
    property bool showPlacement: true
    property bool showBehavior: !lockScreenInstance
    property bool backgroundOption: false
    readonly property var cfg: instanceData?.config ?? {}
    property var backgroundConfig: cfg
    property bool opacityUsed: true
    // Saved along with every change, so an outdated config gets rewritten in its current form.
    property var configFixups: ({})
    readonly property string listKey: SettingsData.widgetInstanceListKey(instanceId)
    readonly property bool lockScreenInstance: listKey !== "desktopWidgetInstances"
    readonly property bool greeterInstance: listKey === "greeterWidgetInstances"
    readonly property var zOrderScreen: {
        if (lockScreenInstance)
            return null;
        const name = instanceData?.screenName || DesktopWidgetRegistry.optionsScreen;
        return Quickshell.screens.find(screen => screen.name === name) ?? null;
    }
    readonly property var liveMetrics: !lockScreenInstance ? DesktopWidgetRegistry.liveMetricsForInstance(root.instanceId, DesktopWidgetRegistry.optionsScreen) : null
    readonly property bool componentLocksAspectRatio: ((liveMetrics?.aspectRatio ?? 0) > 0) || (liveMetrics?.forceSquare ?? false)
    readonly property bool hostSpatialAvailable: !lockScreenInstance && (liveMetrics?.supports2dSpatial ?? false) && !(liveMetrics?.spatialSelfManaged ?? false) && (liveMetrics?.spatialActiveMode ?? "") !== "3d"
    readonly property bool hostSpatialEnabled: root.cfg.spatialEnabled ?? false
    readonly property string hostSpatialMode: root.cfg.spatialMode ?? "euler"
    readonly property bool hostSpatialEuler: hostSpatialEnabled && hostSpatialMode === "euler"
    readonly property bool hostSpatialQuad: hostSpatialEnabled && hostSpatialMode === "quad"
    readonly property var zOrderInfo: {
        void SettingsData.desktopWidgetInstances;
        void SettingsData.desktopBackgroundStackOrder;
        void SettingsData.lockScreenWidgetInstances;
        void SettingsData.greeterWidgetInstances;
        void BackgroundLayerHost.surfaceRevision;
        return DesktopWidgetRegistry.getZOrderInfo(root.instanceId, root.zOrderScreen);
    }
    readonly property string currentLayer: {
        const raw = root.cfg.layer;
        if (raw === "wallpaper")
            return "background";
        if (raw === "background" || raw === "bottom" || raw === "overlay")
            return raw;
        return (root.cfg.showOnOverlay ?? false) ? "overlay" : "bottom";
    }
    default property alias rows: optionsCard.content
    property alias optionsTitle: optionsCard.title
    property alias cards: extraCards.data

    function updateConfig(key, value) {
        const updates = Object.assign({}, configFixups);
        updates[key] = value;
        SettingsData.updateDesktopWidgetInstanceConfig(instanceId, updates);
    }

    function resetSpatialSettings() {
        const updates = Object.assign({}, configFixups, {
            spatialEnabled: undefined,
            spatialMode: undefined,
            spatialPitch: undefined,
            spatialYaw: undefined,
            spatialRoll: undefined,
            spatialPerspective: undefined,
            spatialScale: undefined,
            spatialAutoFit: undefined,
            spatialDepthFade: undefined,
            spatialReflection: undefined,
            spatialQuad: undefined
        });
        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
        SettingsData.updateDesktopWidgetInstanceConfig(root.instanceId, updates);
    }

    function currentAspectRatioForLock() {
        const positions = SessionData.desktopWidgetInstancePositions[instanceId] || {};
        const preferredKey = (cfg.syncPositionAcrossScreens ?? false) ? "_synced" : (zOrderScreen ? SettingsData.getScreenDisplayName(zOrderScreen) : "");
        const preferred = preferredKey ? positions[preferredKey] : null;
        if (preferred?.width > 0 && preferred?.height > 0)
            return preferred.width / preferred.height;
        for (const key in positions) {
            const entry = positions[key];
            if (entry?.width > 0 && entry?.height > 0)
                return entry.width / entry.height;
        }
        const defW = liveMetrics?.defaultWidth ?? 280;
        const defH = liveMetrics?.defaultHeight ?? 180;
        return defW / Math.max(1, defH);
    }

    width: parent?.width ?? 0
    spacing: Theme.spacingL

    SettingsCard {
        id: optionsCard
        visible: root.showOptions
    }

    Column {
        id: extraCards
        width: parent.width
        spacing: Theme.spacingL
        visible: children.length > 0
    }

    SettingsCard {
        title: I18n.tr("Appearance")
        visible: root.showAppearance

        SettingsButtonGroupRow {
            visible: root.backgroundOption
            text: I18n.tr("Background", "desktop widget background style")
            model: [I18n.tr("Card", "desktop widget background option"), I18n.tr("None", "desktop widget background option")]
            values: ["card", "none"]
            value: root.backgroundConfig.background
            fallbackValue: "card"
            onValueSelected: value => root.updateConfig("background", value)
        }

        SettingsToggleRow {
            visible: root.backgroundOption && root.backgroundConfig.background === "none"
            text: I18n.tr("Shadow", "desktop widget text halo when there is no background")
            checked: root.backgroundConfig.textShadow ?? true
            onToggled: checked => root.updateConfig("textShadow", checked)
        }

        SettingsSliderRow {
            visible: root.opacityUsed
            text: I18n.tr("Opacity")
            minimum: 0
            maximum: 100
            value: Math.round((root.cfg.transparency ?? (root.lockScreenInstance ? 0 : 0.8)) * 100)
            onSliderValueChanged: newValue => root.updateConfig("transparency", newValue / 100)
        }

        SettingsColorPicker {
            showDefault: root.lockScreenInstance
            colorMode: root.cfg.colorMode ?? (root.lockScreenInstance ? "default" : "primary")
            customColor: root.cfg.customColor ?? "#ffffff"
            onColorModeSelected: mode => root.updateConfig("colorMode", mode)
            onCustomColorSelected: selectedColor => root.updateConfig("customColor", selectedColor.toString())
        }
    }

    SettingsCard {
        title: root.lockScreenInstance ? I18n.tr("Displays") : I18n.tr("Position")
        visible: root.showPlacement

        SettingsDisplayPicker {
            visible: root.lockScreenInstance
            displayPreferences: root.cfg.displayPreferences ?? ["all"]
            preferencesHandler: prefs => root.updateConfig("displayPreferences", prefs)
        }

        SettingsRow {
            iconName: "drag_pan"
            title: I18n.tr("Reset Position")
            clickable: true
            onClicked: SessionData.resetDesktopWidgetInstanceGeometry(root.instanceId, ["x", "y"])
        }

        SettingsRow {
            iconName: "open_in_full"
            title: I18n.tr("Reset Size")
            clickable: true
            onClicked: {
                if (root.cfg.lockedAspectRatio !== undefined)
                    root.updateConfig("lockedAspectRatio", undefined);
                SessionData.resetDesktopWidgetInstanceGeometry(root.instanceId, ["width", "height"]);
            }
        }
    }

    SettingsCard {
        title: I18n.tr("3D perspective", "desktop widget 2D-to-3D transform settings section title")
        visible: root.hostSpatialAvailable

        SettingsToggleRow {
            text: I18n.tr("Enable 3D perspective")
            checked: root.hostSpatialEnabled
            resetByKeys: false
            modified: root.cfg.spatialEnabled !== undefined && root.cfg.spatialEnabled !== false
            onResetRequested: root.updateConfig("spatialEnabled", undefined)
            onToggled: checked => root.updateConfig("spatialEnabled", checked)
        }

        SettingsDropdownRow {
            visible: root.hostSpatialEnabled
            text: I18n.tr("Transform mode")
            options: [I18n.tr("Euler angles"), I18n.tr("Corner pins")]
            optionValues: ["euler", "quad"]
            currentValue: root.hostSpatialMode
            resetByKeys: false
            modified: root.cfg.spatialMode !== undefined && root.cfg.spatialMode !== "euler"
            onResetRequested: root.updateConfig("spatialMode", undefined)
            onValueChanged: value => root.updateConfig("spatialMode", value)
        }

        SettingsSliderRow {
            visible: root.hostSpatialEuler
            text: I18n.tr("Pitch")
            minimum: -75
            maximum: 75
            step: 1
            unit: "°"
            value: root.cfg.spatialPitch ?? 24
            resetByKeys: false
            modified: root.cfg.spatialPitch !== undefined && root.cfg.spatialPitch !== 24
            onResetRequested: root.updateConfig("spatialPitch", undefined)
            onSliderValueChanged: newValue => root.updateConfig("spatialPitch", newValue)
        }

        SettingsSliderRow {
            visible: root.hostSpatialEuler
            text: I18n.tr("Yaw")
            minimum: -75
            maximum: 75
            step: 1
            unit: "°"
            value: root.cfg.spatialYaw ?? 0
            resetByKeys: false
            modified: root.cfg.spatialYaw !== undefined && root.cfg.spatialYaw !== 0
            onResetRequested: root.updateConfig("spatialYaw", undefined)
            onSliderValueChanged: newValue => root.updateConfig("spatialYaw", newValue)
        }

        SettingsSliderRow {
            visible: root.hostSpatialEuler
            text: I18n.tr("Roll")
            minimum: -180
            maximum: 180
            step: 1
            unit: "°"
            value: root.cfg.spatialRoll ?? 0
            resetByKeys: false
            modified: root.cfg.spatialRoll !== undefined && root.cfg.spatialRoll !== 0
            onResetRequested: root.updateConfig("spatialRoll", undefined)
            onSliderValueChanged: newValue => root.updateConfig("spatialRoll", newValue)
        }

        SettingsSliderRow {
            visible: root.hostSpatialEuler
            text: I18n.tr("Perspective")
            minimum: 10
            maximum: 250
            step: 5
            unit: "%"
            value: root.cfg.spatialPerspective ?? 100
            resetByKeys: false
            modified: root.cfg.spatialPerspective !== undefined && root.cfg.spatialPerspective !== 100
            onResetRequested: root.updateConfig("spatialPerspective", undefined)
            onSliderValueChanged: newValue => root.updateConfig("spatialPerspective", newValue)
        }

        SettingsSliderRow {
            visible: root.hostSpatialEuler
            text: I18n.tr("Scale")
            minimum: 40
            maximum: 150
            step: 5
            unit: "%"
            value: root.cfg.spatialScale ?? 100
            resetByKeys: false
            modified: root.cfg.spatialScale !== undefined && root.cfg.spatialScale !== 100
            onResetRequested: root.updateConfig("spatialScale", undefined)
            onSliderValueChanged: newValue => root.updateConfig("spatialScale", newValue)
        }

        SettingsToggleRow {
            visible: root.hostSpatialEuler
            text: I18n.tr("Auto-fit bounds")
            checked: root.cfg.spatialAutoFit ?? true
            resetByKeys: false
            modified: root.cfg.spatialAutoFit !== undefined && root.cfg.spatialAutoFit !== true
            onResetRequested: root.updateConfig("spatialAutoFit", undefined)
            onToggled: checked => root.updateConfig("spatialAutoFit", checked)
        }

        SettingsRow {
            visible: root.hostSpatialQuad
            iconName: "drag_pan"
            title: I18n.tr("Reset corner pins")
            subtitle: I18n.tr("Drag handles directly on the widget in desktop edit mode.")
            clickable: true
            onClicked: root.updateConfig("spatialQuad", undefined)
        }

        SettingsSliderRow {
            visible: root.hostSpatialEnabled
            text: I18n.tr("Depth shading")
            minimum: 0
            maximum: 100
            step: 2
            unit: "%"
            value: root.cfg.spatialDepthFade ?? 22
            resetByKeys: false
            modified: root.cfg.spatialDepthFade !== undefined && root.cfg.spatialDepthFade !== 22
            onResetRequested: root.updateConfig("spatialDepthFade", undefined)
            onSliderValueChanged: newValue => root.updateConfig("spatialDepthFade", newValue)
        }

        SettingsSliderRow {
            visible: root.hostSpatialEnabled
            text: I18n.tr("Floor reflection")
            minimum: 0
            maximum: 100
            step: 2
            unit: "%"
            value: root.cfg.spatialReflection ?? 0
            resetByKeys: false
            modified: root.cfg.spatialReflection !== undefined && root.cfg.spatialReflection !== 0
            onResetRequested: root.updateConfig("spatialReflection", undefined)
            onSliderValueChanged: newValue => root.updateConfig("spatialReflection", newValue)
        }

        SettingsRow {
            visible: root.hostSpatialEnabled
            iconName: "restart_alt"
            title: I18n.tr("Reset 3D perspective")
            clickable: true
            onClicked: root.resetSpatialSettings()
        }
    }

    SettingsCard {
        title: I18n.tr("Behavior")
        visible: root.showBehavior

        SettingsDropdownRow {
            visible: !root.lockScreenInstance
            text: I18n.tr("Layers")
            options: [I18n.tr("Background"), I18n.tr("Bottom"), I18n.tr("Overlay")]
            optionValues: ["background", "bottom", "overlay"]
            currentValue: root.currentLayer
            onValueChanged: value => DesktopWidgetRegistry.setWidgetLayer(root.instanceId, value)
        }

        SettingsRow {
            visible: root.zOrderInfo !== null
            title: I18n.tr("Stack order", "widget settings row title for z-order controls")

            DesktopWidgetZOrderButtons {
                anchors.verticalCenter: parent.verticalCenter
                instanceId: root.instanceId
                screen: root.zOrderScreen
                zInfo: root.zOrderInfo
            }
        }

        SettingsToggleRow {
            visible: CompositorService.isNiri && !root.lockScreenInstance
            text: I18n.tr("Show on overview")
            checked: root.cfg.showOnOverview ?? false
            onToggled: checked => root.updateConfig("showOnOverview", checked)
        }

        SettingsToggleRow {
            visible: CompositorService.isNiri && !root.lockScreenInstance
            text: I18n.tr("Show on overview only")
            checked: root.cfg.showOnOverviewOnly ?? false
            onToggled: checked => root.updateConfig("showOnOverviewOnly", checked)
        }

        SettingsToggleRow {
            visible: !root.lockScreenInstance && !root.componentLocksAspectRatio
            text: I18n.tr("Lock aspect ratio", "widget settings toggle to preserve width-to-height ratio when resizing")
            checked: root.cfg.lockAspectRatio ?? false
            onToggled: checked => {
                SettingsData.updateDesktopWidgetInstanceConfig(root.instanceId, checked ? {
                    lockAspectRatio: true,
                    lockedAspectRatio: root.currentAspectRatioForLock()
                } : {
                    lockAspectRatio: false,
                    lockedAspectRatio: undefined
                });
            }
        }

        SettingsToggleRow {
            visible: !root.lockScreenInstance
            text: I18n.tr("Click through")
            checked: root.cfg.clickThrough ?? false
            onToggled: checked => root.updateConfig("clickThrough", checked)
        }

        SettingsToggleRow {
            visible: root.lockScreenInstance
            text: I18n.tr("Sync position across displays")
            checked: root.cfg.syncPositionAcrossScreens ?? false
            onToggled: checked => {
                if (checked)
                    SessionData.syncDesktopWidgetPositionToAllScreens(root.instanceId);
                root.updateConfig("syncPositionAcrossScreens", checked);
            }
        }
    }
}
