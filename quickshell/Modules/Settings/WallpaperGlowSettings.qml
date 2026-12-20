import QtQuick
import qs.Common
import qs.Services
import qs.Modules.Settings.Widgets

SettingsCard {
    id: root

    property bool wallpaperIsImage: true

    readonly property var modeValues: ["sync", "bands", "flow", "sparkle", "spectrum"]
    readonly property var modeLabels: [
        I18n.tr("Sync"),
        I18n.tr("Pitch"),
        I18n.tr("Flow"),
        I18n.tr("Sparkle"),
        I18n.tr("Spectrum")
    ]
    readonly property var colorValues: ["image", "accent"]
    readonly property var colorLabels: [
        I18n.tr("Wallpaper"),
        I18n.tr("Accent")
    ]
    readonly property var colorsScopeValues: ["hue", "all", "light"]
    readonly property var colorsScopeLabels: [
        I18n.tr("Primary hue"),
        I18n.tr("All colors"),
        I18n.tr("Lights & colors")
    ]
    readonly property var idleValues: ["off", "glow", "breathe"]
    readonly property var idleLabels: [
        I18n.tr("Off"),
        I18n.tr("Static glow"),
        I18n.tr("Breathe")
    ]

    tab: "wallpaper"
    tags: ["wallpaper", "glow", "audio", "reactive", "beat", "music", "light"]
    settingKey: "wallpaperGlowEnabled"
    iconName: "auto_awesome"
    title: I18n.tr("Wallpaper glow")
    visible: root.wallpaperIsImage

    SettingsToggleRow {
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "audio", "enable"]
        settingKey: "wallpaperGlowEnabled"
        text: I18n.tr("Enable wallpaper glow")
        description: !AudioAnalysisService.cavaAvailable && SettingsData.wallpaperGlowEnabled ? I18n.tr("Requires cava") : ""
        checked: SettingsData.wallpaperGlowEnabled
        onToggled: checked => SettingsData.set("wallpaperGlowEnabled", checked)
    }

    SettingsDropdownRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "mode", "flow", "sparkle", "beat"]
        settingKey: "wallpaperGlowMode"
        resetKeys: ["wallpaperGlowMode"]
        text: I18n.tr("Mode")
        dropdownWidth: 190
        options: root.modeLabels
        currentValue: {
            const idx = root.modeValues.indexOf(SettingsData.wallpaperGlowMode);
            return idx >= 0 ? root.modeLabels[idx] : root.modeLabels[1];
        }
        onValueChanged: value => {
            const idx = root.modeLabels.indexOf(value);
            if (idx >= 0)
                SettingsData.set("wallpaperGlowMode", root.modeValues[idx]);
        }
    }

    SettingsDropdownRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "color", "accent"]
        settingKey: "wallpaperGlowColor"
        resetKeys: ["wallpaperGlowColor"]
        text: I18n.tr("Glow color")
        dropdownWidth: 190
        options: root.colorLabels
        currentValue: {
            const idx = root.colorValues.indexOf(SettingsData.wallpaperGlowColor);
            return idx >= 0 ? root.colorLabels[idx] : root.colorLabels[0];
        }
        onValueChanged: value => {
            const idx = root.colorLabels.indexOf(value);
            if (idx >= 0)
                SettingsData.set("wallpaperGlowColor", root.colorValues[idx]);
        }
    }

    SettingsDropdownRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "hue", "light", "detection"]
        settingKey: "wallpaperGlowColors"
        resetKeys: ["wallpaperGlowColors"]
        text: I18n.tr("Spot detection")
        dropdownWidth: 190
        options: root.colorsScopeLabels
        currentValue: {
            const idx = root.colorsScopeValues.indexOf(SettingsData.wallpaperGlowColors);
            return idx >= 0 ? root.colorsScopeLabels[idx] : root.colorsScopeLabels[0];
        }
        onValueChanged: value => {
            const idx = root.colorsScopeLabels.indexOf(value);
            if (idx >= 0)
                SettingsData.set("wallpaperGlowColors", root.colorsScopeValues[idx]);
        }
    }

    SettingsDropdownRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "idle", "breathe"]
        settingKey: "wallpaperGlowIdle"
        resetKeys: ["wallpaperGlowIdle"]
        text: I18n.tr("When paused")
        dropdownWidth: 190
        options: root.idleLabels
        currentValue: {
            const idx = root.idleValues.indexOf(SettingsData.wallpaperGlowIdle);
            return idx >= 0 ? root.idleLabels[idx] : root.idleLabels[0];
        }
        onValueChanged: value => {
            const idx = root.idleLabels.indexOf(value);
            if (idx >= 0)
                SettingsData.set("wallpaperGlowIdle", root.idleValues[idx]);
        }
    }

    SettingsSliderRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "strength", "brightness"]
        settingKey: "wallpaperGlowStrength"
        resetKeys: ["wallpaperGlowStrength"]
        text: I18n.tr("Intensity")
        minimum: 10
        maximum: 300
        step: 5
        unit: "%"
        value: SettingsData.wallpaperGlowStrength
        onSliderDragFinished: v => SettingsData.set("wallpaperGlowStrength", v)
    }

    SettingsSliderRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "bloom", "halo"]
        settingKey: "wallpaperGlowBloom"
        resetKeys: ["wallpaperGlowBloom"]
        text: I18n.tr("Bloom")
        minimum: 0
        maximum: 300
        step: 5
        unit: "%"
        value: SettingsData.wallpaperGlowBloom
        onSliderDragFinished: v => SettingsData.set("wallpaperGlowBloom", v)
    }

    SettingsSliderRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "threshold", "spots"]
        settingKey: "wallpaperGlowThreshold"
        resetKeys: ["wallpaperGlowThreshold"]
        text: I18n.tr("Threshold")
        minimum: 0
        maximum: 100
        step: 5
        unit: "%"
        value: SettingsData.wallpaperGlowThreshold
        onSliderDragFinished: v => SettingsData.set("wallpaperGlowThreshold", v)
    }

    SettingsSliderRow {
        visible: SettingsData.wallpaperGlowEnabled && SettingsData.wallpaperGlowMode === "flow"
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "speed", "flow"]
        settingKey: "wallpaperGlowSpeed"
        resetKeys: ["wallpaperGlowSpeed"]
        text: I18n.tr("Flow speed")
        minimum: 10
        maximum: 300
        step: 5
        unit: "%"
        value: SettingsData.wallpaperGlowSpeed
        onSliderDragFinished: v => SettingsData.set("wallpaperGlowSpeed", v)
    }

    SettingsSliderRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "fps", "frame", "rate"]
        settingKey: "wallpaperGlowFps"
        resetKeys: ["wallpaperGlowFps"]
        text: I18n.tr("Frame rate")
        minimum: 10
        maximum: 60
        step: 5
        unit: "fps"
        value: SettingsData.wallpaperGlowFps
        onSliderDragFinished: v => SettingsData.set("wallpaperGlowFps", v)
    }

    SettingsSliderRow {
        visible: SettingsData.wallpaperGlowEnabled
        tab: "wallpaper"
        tags: ["wallpaper", "glow", "sensitivity"]
        settingKey: "wallpaperGlowSensitivity"
        resetKeys: ["wallpaperGlowSensitivity"]
        text: I18n.tr("Sensitivity")
        minimum: 10
        maximum: 300
        step: 5
        unit: "%"
        value: SettingsData.wallpaperGlowSensitivity
        onSliderDragFinished: v => SettingsData.set("wallpaperGlowSensitivity", v)
    }
}
