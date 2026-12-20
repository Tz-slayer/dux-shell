pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.DCommon.Widgets
import qs.Modules.Plugins
import qs.Widgets

PluginSettings {
    id: root
    pluginId: "zzzSpineWallpaper"

    readonly property string defaultPackPath: "/home/tz/Downloads/github/zzz-wallpaper-assets"
    readonly property int defaultFpsLimit: 60
    readonly property bool defaultParallaxEnabled: true
    readonly property int defaultParallaxStrength: 100
    readonly property bool defaultRippleEnabled: true
    readonly property int defaultRippleStrength: 100
    readonly property bool defaultShowMask: true
    readonly property bool defaultAudioOnlyWhilePlaying: false
    readonly property int defaultAudioPillarSensitivity: 120
    readonly property bool defaultBannerStarEnabled: true
    readonly property string defaultBannerStarMode: "bands"
    readonly property string defaultBannerStarColor: "image"
    readonly property int defaultBannerStarIntensity: 100
    readonly property int defaultBannerStarBloom: 100
    readonly property string defaultBannerStarIdle: "off"

    property string packPath: defaultPackPath
    property int fpsLimit: defaultFpsLimit
    property bool parallaxEnabled: defaultParallaxEnabled
    property int parallaxStrength: defaultParallaxStrength
    property bool rippleEnabled: defaultRippleEnabled
    property int rippleStrength: defaultRippleStrength
    property bool showMask: defaultShowMask
    property bool audioOnlyWhilePlaying: defaultAudioOnlyWhilePlaying
    property int audioPillarSensitivity: defaultAudioPillarSensitivity
    property bool bannerStarEnabled: defaultBannerStarEnabled
    property string bannerStarMode: defaultBannerStarMode
    property string bannerStarColor: defaultBannerStarColor
    property int bannerStarIntensity: defaultBannerStarIntensity
    property int bannerStarBloom: defaultBannerStarBloom
    property string bannerStarIdle: defaultBannerStarIdle
    property bool _loading: false

    component ToggleResetRow: Row {
        id: toggleRow
        required property string label
        required property bool value
        required property bool defaultValue
        signal updated(bool newValue)

        width: parent.width
        spacing: Theme.spacingS

        StyledText {
            text: toggleRow.label
            font.pixelSize: Theme.fontSizeMedium
            color: Theme.surfaceText
            width: parent.width - toggleCtrl.width - toggleResetBtn.width - Theme.spacingS * 2
            anchors.verticalCenter: parent.verticalCenter
        }

        DToggle {
            id: toggleCtrl
            checked: toggleRow.value
            anchors.verticalCenter: parent.verticalCenter
            onToggled: isChecked => toggleRow.updated(isChecked)
        }

        DIconButton {
            id: toggleResetBtn
            iconName: "restart_alt"
            enabled: toggleRow.value !== toggleRow.defaultValue
            tooltipText: I18n.tr("Reset to default")
            anchors.verticalCenter: parent.verticalCenter
            onClicked: toggleRow.updated(toggleRow.defaultValue)
        }
    }

    component SliderResetRow: Row {
        id: sliderRow
        required property string label
        required property int value
        required property int defaultValue
        required property int minimum
        required property int maximum
        property string unit: ""
        signal updated(int newValue)

        width: parent.width
        spacing: Theme.spacingS

        Column {
            width: parent.width - sliderResetBtn.width - Theme.spacingS
            spacing: Theme.spacingXS

            StyledText {
                text: sliderRow.label
                font.pixelSize: Theme.fontSizeMedium
                color: Theme.surfaceText
            }

            DSlider {
                width: parent.width
                minimum: sliderRow.minimum
                maximum: sliderRow.maximum
                value: sliderRow.value
                unit: sliderRow.unit
                wheelEnabled: false
                onSliderValueChanged: v => sliderRow.updated(Math.round(v))
            }
        }

        DIconButton {
            id: sliderResetBtn
            iconName: "restart_alt"
            enabled: sliderRow.value !== sliderRow.defaultValue
            tooltipText: I18n.tr("Reset to default")
            anchors.bottom: parent.bottom
            onClicked: sliderRow.updated(sliderRow.defaultValue)
        }
    }

    component DropdownResetRow: Row {
        id: dropRow
        required property string label
        required property string value
        required property string defaultValue
        required property var options
        required property var optionValues
        signal updated(string newValue)

        onValueChanged: {
            if (dropCtrl.currentValue !== value)
                dropCtrl.currentValue = value;
        }

        width: parent.width
        spacing: Theme.spacingS

        StyledText {
            text: dropRow.label
            font.pixelSize: Theme.fontSizeMedium
            color: Theme.surfaceText
            width: parent.width - dropCtrl.width - dropResetBtn.width - Theme.spacingS * 2
            anchors.verticalCenter: parent.verticalCenter
        }

        DDropdown {
            id: dropCtrl
            compactMode: true
            dropdownWidth: 160
            options: dropRow.options
            optionValues: dropRow.optionValues
            currentValue: dropRow.value
            anchors.verticalCenter: parent.verticalCenter
            onValueChanged: val => dropRow.updated(val)
        }

        DIconButton {
            id: dropResetBtn
            iconName: "restart_alt"
            enabled: dropRow.value !== dropRow.defaultValue
            tooltipText: I18n.tr("Reset to default")
            anchors.verticalCenter: parent.verticalCenter
            onClicked: dropRow.updated(dropRow.defaultValue)
        }
    }

    function loadAll() {
        _loading = true;
        packPath = String(loadValue("packPath", defaultPackPath) || defaultPackPath);
        packField.text = packPath;
        fpsLimit = Number(loadValue("fpsLimit", defaultFpsLimit)) || defaultFpsLimit;
        parallaxEnabled = Boolean(loadValue("parallaxEnabled", defaultParallaxEnabled));
        parallaxStrength = Number(loadValue("parallaxStrength", defaultParallaxStrength));
        rippleEnabled = Boolean(loadValue("rippleEnabled", defaultRippleEnabled));
        rippleStrength = Number(loadValue("rippleStrength", defaultRippleStrength));
        showMask = Boolean(loadValue("showMask", defaultShowMask));
        audioOnlyWhilePlaying = Boolean(loadValue("audioOnlyWhilePlaying", defaultAudioOnlyWhilePlaying));
        audioPillarSensitivity = Number(loadValue("audioPillarSensitivity", defaultAudioPillarSensitivity)) || defaultAudioPillarSensitivity;
        bannerStarEnabled = Boolean(loadValue("bannerStarEnabled", defaultBannerStarEnabled));
        bannerStarMode = String(loadValue("bannerStarMode", defaultBannerStarMode) || defaultBannerStarMode);
        bannerStarColor = String(loadValue("bannerStarColor", defaultBannerStarColor) || defaultBannerStarColor);
        bannerStarIntensity = Number(loadValue("bannerStarIntensity", defaultBannerStarIntensity)) || defaultBannerStarIntensity;
        bannerStarBloom = Number(loadValue("bannerStarBloom", defaultBannerStarBloom));
        bannerStarIdle = String(loadValue("bannerStarIdle", defaultBannerStarIdle) || defaultBannerStarIdle);
        _loading = false;
    }

    function saveField(key, val) {
        if (!_loading)
            saveValue(key, val);
    }

    function resetAll() {
        saveValue("packPath", defaultPackPath);
        saveValue("fpsLimit", defaultFpsLimit);
        saveValue("parallaxEnabled", defaultParallaxEnabled);
        saveValue("parallaxStrength", defaultParallaxStrength);
        saveValue("rippleEnabled", defaultRippleEnabled);
        saveValue("rippleStrength", defaultRippleStrength);
        saveValue("showMask", defaultShowMask);
        saveValue("audioOnlyWhilePlaying", defaultAudioOnlyWhilePlaying);
        saveValue("audioPillarSensitivity", defaultAudioPillarSensitivity);
        saveValue("bannerStarEnabled", defaultBannerStarEnabled);
        saveValue("bannerStarMode", defaultBannerStarMode);
        saveValue("bannerStarColor", defaultBannerStarColor);
        saveValue("bannerStarIntensity", defaultBannerStarIntensity);
        saveValue("bannerStarBloom", defaultBannerStarBloom);
        saveValue("bannerStarIdle", defaultBannerStarIdle);
        loadAll();
    }

    Component.onCompleted: loadAll()
    onPluginServiceChanged: loadAll()

    Row {
        width: parent.width
        spacing: Theme.spacingM

        Column {
            width: parent.width - resetAllButton.width - Theme.spacingM
            spacing: Theme.spacingXS
            anchors.verticalCenter: parent.verticalCenter

            StyledText {
                text: I18n.tr("Interactive Spine Wallpaper")
                font.pixelSize: Theme.fontSizeLarge
                font.weight: Theme.fontWeightMedium
                color: Theme.surfaceText
            }

            StyledText {
                text: I18n.tr("Configure the asset pack, frame rate, and pointer interactions.")
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.surfaceVariantText
                width: parent.width
                wrapMode: Text.WordWrap
            }
        }

        DButton {
            id: resetAllButton
            text: I18n.tr("Reset All")
            iconName: "restart_alt"
            variant: "outlined"
            anchors.verticalCenter: parent.verticalCenter
            onClicked: root.resetAll()
        }
    }

    StyledRect {
        width: parent.width
        implicitHeight: packColumn.implicitHeight + Theme.spacingL * 2
        radius: Theme.cornerRadius
        color: Theme.surfaceContainer

        Column {
            id: packColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacingL
            spacing: Theme.spacingM

            StyledText {
                text: I18n.tr("Scene & Performance")
                font.pixelSize: Theme.fontSizeMedium
                font.weight: Theme.fontWeightMedium
                color: Theme.surfaceText
            }

            Row {
                width: parent.width
                spacing: Theme.spacingS

                DTextField {
                    id: packField
                    width: parent.width - resetPackBtn.width - Theme.spacingS
                    placeholderText: root.defaultPackPath
                    onEditingFinished: {
                        if (text !== root.packPath) {
                            root.packPath = text;
                            root.saveField("packPath", text);
                        }
                    }
                }

                DIconButton {
                    id: resetPackBtn
                    iconName: "restart_alt"
                    enabled: root.packPath !== root.defaultPackPath
                    tooltipText: I18n.tr("Reset to default")
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: {
                        root.packPath = root.defaultPackPath;
                        packField.text = root.defaultPackPath;
                        root.saveField("packPath", root.defaultPackPath);
                    }
                }
            }

            SliderResetRow {
                label: I18n.tr("Frame Rate Limit")
                value: root.fpsLimit
                defaultValue: root.defaultFpsLimit
                minimum: 15
                maximum: 120
                unit: "FPS"
                onUpdated: v => {
                    root.fpsLimit = v;
                    root.saveField("fpsLimit", v);
                }
            }

            ToggleResetRow {
                label: I18n.tr("Atmospheric Vignette Overlay")
                value: root.showMask
                defaultValue: root.defaultShowMask
                onUpdated: v => {
                    root.showMask = v;
                    root.saveField("showMask", v);
                }
            }
        }
    }

    StyledRect {
        width: parent.width
        implicitHeight: interColumn.implicitHeight + Theme.spacingL * 2
        radius: Theme.cornerRadius
        color: Theme.surfaceContainer

        Column {
            id: interColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacingL
            spacing: Theme.spacingM

            StyledText {
                text: I18n.tr("Pointer Interactions")
                font.pixelSize: Theme.fontSizeMedium
                font.weight: Theme.fontWeightMedium
                color: Theme.surfaceText
            }

            ToggleResetRow {
                label: I18n.tr("Layered Parallax")
                value: root.parallaxEnabled
                defaultValue: root.defaultParallaxEnabled
                onUpdated: v => {
                    root.parallaxEnabled = v;
                    root.saveField("parallaxEnabled", v);
                }
            }

            SliderResetRow {
                visible: root.parallaxEnabled
                label: I18n.tr("Parallax Strength")
                value: root.parallaxStrength
                defaultValue: root.defaultParallaxStrength
                minimum: 0
                maximum: 200
                unit: "%"
                onUpdated: v => {
                    root.parallaxStrength = v;
                    root.saveField("parallaxStrength", v);
                }
            }

            ToggleResetRow {
                label: I18n.tr("Chessboard Click Wave")
                value: root.rippleEnabled
                defaultValue: root.defaultRippleEnabled
                onUpdated: v => {
                    root.rippleEnabled = v;
                    root.saveField("rippleEnabled", v);
                }
            }

            SliderResetRow {
                visible: root.rippleEnabled
                label: I18n.tr("Click Wave Strength")
                value: root.rippleStrength
                defaultValue: root.defaultRippleStrength
                minimum: 0
                maximum: 200
                unit: "%"
                onUpdated: v => {
                    root.rippleStrength = v;
                    root.saveField("rippleStrength", v);
                }
            }
        }
    }

    StyledRect {
        width: parent.width
        implicitHeight: audioColumn.implicitHeight + Theme.spacingL * 2
        radius: Theme.cornerRadius
        color: Theme.surfaceContainer

        Column {
            id: audioColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacingL
            spacing: Theme.spacingM

            StyledText {
                text: I18n.tr("Audio Reactivity")
                font.pixelSize: Theme.fontSizeMedium
                font.weight: Theme.fontWeightMedium
                color: Theme.surfaceText
            }

            ToggleResetRow {
                label: I18n.tr("Banner Star Audio Glow")
                value: root.bannerStarEnabled
                defaultValue: root.defaultBannerStarEnabled
                onUpdated: v => {
                    root.bannerStarEnabled = v;
                    root.saveField("bannerStarEnabled", v);
                }
            }

            DropdownResetRow {
                visible: root.bannerStarEnabled
                label: I18n.tr("Mode")
                value: root.bannerStarMode
                defaultValue: root.defaultBannerStarMode
                optionValues: ["sync", "bands", "flow", "sparkle"]
                options: [I18n.tr("Sync"), I18n.tr("Pitch"), I18n.tr("Flow"), I18n.tr("Sparkle")]
                onUpdated: v => {
                    root.bannerStarMode = v;
                    root.saveField("bannerStarMode", v);
                }
            }

            DropdownResetRow {
                visible: root.bannerStarEnabled
                label: I18n.tr("Glow color")
                value: root.bannerStarColor
                defaultValue: root.defaultBannerStarColor
                optionValues: ["image", "album", "accent"]
                options: [I18n.tr("Wallpaper"), I18n.tr("Album art"), I18n.tr("Accent")]
                onUpdated: v => {
                    root.bannerStarColor = v;
                    root.saveField("bannerStarColor", v);
                }
            }

            SliderResetRow {
                visible: root.bannerStarEnabled
                label: I18n.tr("Glow strength")
                value: root.bannerStarIntensity
                defaultValue: root.defaultBannerStarIntensity
                minimum: 10
                maximum: 200
                unit: "%"
                onUpdated: v => {
                    root.bannerStarIntensity = v;
                    root.saveField("bannerStarIntensity", v);
                }
            }

            SliderResetRow {
                visible: root.bannerStarEnabled
                label: I18n.tr("Bloom")
                value: root.bannerStarBloom
                defaultValue: root.defaultBannerStarBloom
                minimum: 0
                maximum: 250
                unit: "%"
                onUpdated: v => {
                    root.bannerStarBloom = v;
                    root.saveField("bannerStarBloom", v);
                }
            }

            DropdownResetRow {
                visible: root.bannerStarEnabled
                label: I18n.tr("Idle mode")
                value: root.bannerStarIdle
                defaultValue: root.defaultBannerStarIdle
                optionValues: ["off", "glow", "breathe"]
                options: [I18n.tr("Off"), I18n.tr("Static glow"), I18n.tr("Breathe")]
                onUpdated: v => {
                    root.bannerStarIdle = v;
                    root.saveField("bannerStarIdle", v);
                }
            }

            ToggleResetRow {
                visible: root.bannerStarEnabled
                label: I18n.tr("Only When Media Playing")
                value: root.audioOnlyWhilePlaying
                defaultValue: root.defaultAudioOnlyWhilePlaying
                onUpdated: v => {
                    root.audioOnlyWhilePlaying = v;
                    root.saveField("audioOnlyWhilePlaying", v);
                }
            }

            SliderResetRow {
                visible: root.bannerStarEnabled
                label: I18n.tr("Audio Sensitivity")
                value: root.audioPillarSensitivity
                defaultValue: root.defaultAudioPillarSensitivity
                minimum: 20
                maximum: 300
                unit: "%"
                onUpdated: v => {
                    root.audioPillarSensitivity = v;
                    root.saveField("audioPillarSensitivity", v);
                }
            }
        }
    }
}
