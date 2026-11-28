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
    property bool showBehavior: !lockScreenInstance
    property bool showAppearance: true
    property bool showPlacement: true
    readonly property var cfg: instanceData?.config ?? {}
    readonly property string listKey: SettingsData.widgetInstanceListKey(instanceId)
    readonly property bool lockScreenInstance: listKey !== "desktopWidgetInstances"
    readonly property bool greeterInstance: listKey === "greeterWidgetInstances"
    readonly property var zOrderScreen: (!lockScreenInstance && DesktopWidgetRegistry.optionsScreen !== "") ? (Quickshell.screens.find(s => s.name === DesktopWidgetRegistry.optionsScreen) ?? null) : null
    readonly property var liveMetrics: !lockScreenInstance ? DesktopWidgetRegistry.liveMetricsForInstance(root.instanceId, DesktopWidgetRegistry.optionsScreen) : null
    readonly property bool componentLocksAspectRatio: ((liveMetrics?.aspectRatio ?? 0) > 0) || (liveMetrics?.forceSquare ?? false)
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

    function updateConfig(key, value) {
        const updates = {};
        updates[key] = value;
        SettingsData.updateDesktopWidgetInstanceConfig(instanceId, updates);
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
    }

    SettingsCard {
        title: I18n.tr("Appearance")
        visible: root.showAppearance

        SettingsSliderRow {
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
        title: I18n.tr("Displays")
        visible: root.showPlacement

        SettingsDisplayPicker {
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
