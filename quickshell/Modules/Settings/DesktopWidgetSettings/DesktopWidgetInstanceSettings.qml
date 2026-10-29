import QtQuick
import qs.Common
import qs.Services
import qs.Modules.Settings.Widgets

Column {
    id: root

    property string instanceId: ""
    property var instanceData: null
    property bool showAppearance: true
    property bool showPlacement: true
    readonly property var cfg: instanceData?.config ?? {}
    readonly property string listKey: SettingsData.widgetInstanceListKey(instanceId)
    readonly property bool lockScreenInstance: listKey !== "desktopWidgetInstances"
    readonly property bool greeterInstance: listKey === "greeterWidgetInstances"
    readonly property bool wallpaperLayer: cfg.layer === "wallpaper"
    readonly property var layerLabels: [I18n.tr("Desktop"), I18n.tr("Wallpaper")]
    default property alias rows: optionsCard.content

    function updateConfig(key, value) {
        const updates = {};
        updates[key] = value;
        SettingsData.updateDesktopWidgetInstanceConfig(instanceId, updates);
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
        visible: !root.lockScreenInstance
        title: I18n.tr("Layer")

        SettingsDropdownRow {
            text: I18n.tr("Layer")
            options: root.layerLabels
            currentValue: root.layerLabels[root.wallpaperLayer ? 1 : 0]
            onValueChanged: value => {
                const index = root.layerLabels.indexOf(value);
                if (index >= 0)
                    root.updateConfig("layer", index === 1 ? "wallpaper" : "desktop");
            }
        }

        SettingsToggleRow {
            visible: root.wallpaperLayer
            text: I18n.tr("Depth occlusion")
            description: DMSService.capabilities.includes("depthscape")
                ? I18n.tr("Allow the wallpaper subject to cover this widget in Fill mode")
                : I18n.tr("Depthscape backend is unavailable; the widget will be shown without occlusion")
            checked: root.cfg.depthOcclusion ?? true
            onToggled: checked => root.updateConfig("depthOcclusion", checked)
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
            onClicked: SessionData.resetDesktopWidgetInstanceGeometry(root.instanceId, ["width", "height"])
        }
    }
}
