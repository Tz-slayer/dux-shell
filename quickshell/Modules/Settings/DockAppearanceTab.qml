import QtQuick
import qs.Common
import qs.Modules.Settings.Widgets

Item {
    id: root
    property var parentModal: null

    DockSelectionState {
        id: dock
    }

    SettingsPage {
        SettingsDeferred {
            when: dock.hasConfig

            SettingsCard {
                width: parent.width
                iconName: "tune"
            title: I18n.tr("Appearance preset")
            settingKey: "dockAppearancePreset"
            tags: ["dock", "preset", "native", "goodui", "style", "interaction"]

            SettingsButtonGroupRow {
                settingKey: "dockAppearanceStyle"
                tags: ["dock", "preset", "native", "goodui", "style", "interaction"]
                resetKeys: []
                text: I18n.tr("Style preset", "dock appearance preset selector label")
                description: dock.isGoodUiPreset
                    ? I18n.tr("Spring magnification, press feedback, launch bounce, and notification badges. Selecting a preset resets its options to defaults.")
                    : I18n.tr("Classic dux-shell behavior with hover lift, magnification curves, and minimal chrome. Selecting a preset resets its options to defaults.")
                model: [I18n.tr("Dux Shell Native", "dock appearance preset"), I18n.tr("GoodUI", "dock appearance preset")]
                buttonPadding: Theme.spacingS
                currentIndex: dock.isGoodUiPreset ? 1 : 0
                onSelectionChanged: (index, selected) => {
                    if (!selected)
                        return;
                    dock.applyAppearancePreset(index === 1 ? "goodui" : "native");
                }
            }
            }
        }

        SettingsDeferred {
            when: dock.hasConfig

            SettingsCard {
                width: parent.width
                iconName: "photo_size_select_large"
            title: I18n.tr("Size")
            settingKey: "dockSizing"
            tags: ["dock", "size", "icon", "spacing", "padding", "margin", "thickness"]

            SettingsSliderRow {
                settingKey: "dockIconSize"
                tags: ["dock", "icon", "size", "scale"]
                resetStore: dock
                resetKeys: ["iconSize"]
                text: I18n.tr("Icon size")
                value: dock.config?.iconSize ?? SettingsData.dockConfigDefaults().iconSize
                minimum: 24
                maximum: 96
                unit: "px"
                onSliderValueChanged: value => dock.setOption("iconSize", value)
            }

            SettingsSliderRow {
                settingKey: "dockItemSpacing"
                tags: ["dock", "spacing", "icon", "widget", "gap"]
                resetStore: dock
                resetKeys: ["itemSpacing"]
                text: I18n.tr("Spacing", "slider label, gap between dock items")
                value: dock.config?.itemSpacing ?? SettingsData.dockConfigDefaults().itemSpacing
                minimum: 0
                maximum: 32
                unit: "px"
                onSliderValueChanged: value => dock.setOption("itemSpacing", value)
            }

            SettingsSliderRow {
                settingKey: "dockSpacing"
                tags: ["dock", "spacing", "padding"]
                resetStore: dock
                resetKeys: ["spacing"]
                text: I18n.tr("Padding", "noun, spacing setting label")
                value: dock.config?.spacing ?? SettingsData.dockConfigDefaults().spacing
                minimum: 0
                maximum: 32
                unit: "px"
                onSliderValueChanged: value => dock.setOption("spacing", value)
            }

            SettingsSliderRow {
                settingKey: "dockMargin"
                tags: ["dock", "margin", "edge", "gap"]
                resetStore: dock
                resetKeys: ["margin"]
                text: I18n.tr("Margin", "slider label, gap between dock and screen edge")
                visible: !dock.connectedFrameModeActive
                value: dock.config?.margin ?? 8
                minimum: 0
                maximum: 100
                unit: "px"
                onSliderValueChanged: value => dock.setOption("margin", value)
            }
            }
        }

        SettingsDeferred {
            when: dock.hasConfig && dock.isNativePreset

            SettingsToggleCard {
                width: parent.width
                iconName: "zoom_in"
            settingKey: "dockMagnification"
            tags: ["dock", "zoom", "magnification", "hover", "scale", "fisheye"]
            title: I18n.tr("Magnification", "dock setting: enlarge icons near the cursor")
            checked: dock.config?.magnification ?? false
            onToggled: checked => dock.setOption("magnification", checked)

            SettingsSliderRow {
                settingKey: "dockMagnificationScale"
                tags: ["dock", "zoom", "magnification", "scale"]
                resetStore: dock
                resetKeys: ["magnificationScale"]
                text: I18n.tr("Scale")
                value: Math.min(160, dock.config?.magnificationScale ?? 130)
                minimum: 105
                maximum: 160
                step: 5
                unit: "%"
                onSliderValueChanged: value => dock.setOption("magnificationScale", value)
            }

            SettingsDropdownRow {
                settingKey: "dockMagnificationProfile"
                tags: ["dock", "zoom", "magnification", "animation", "profile", "style", "curve"]
                resetStore: dock
                resetKeys: ["magnificationProfile"]
                text: I18n.tr("Animation style", "dock setting: magnification curve profile")
                currentValue: {
                    const profile = dock.config?.magnificationProfile ?? "parabolic";
                    switch (profile) {
                    case "cosine":
                        return I18n.tr("Cosine", "magnification animation profile");
                    case "gaussian":
                        return I18n.tr("Gaussian", "magnification animation profile");
                    default:
                        return I18n.tr("Parabolic", "magnification animation profile");
                    }
                }
                options: [I18n.tr("Parabolic", "magnification animation profile"), I18n.tr("Cosine", "magnification animation profile"), I18n.tr("Gaussian", "magnification animation profile")]
                onValueChanged: value => {
                    if (value === I18n.tr("Cosine", "magnification animation profile"))
                        dock.setOption("magnificationProfile", "cosine");
                    else if (value === I18n.tr("Gaussian", "magnification animation profile"))
                        dock.setOption("magnificationProfile", "gaussian");
                    else
                        dock.setOption("magnificationProfile", "parabolic");
                }
            }

            SettingsToggleRow {
                settingKey: "dockMagnificationExpand"
                tags: ["dock", "zoom", "magnification", "expand", "displace", "shift"]
                resetStore: dock
                resetKeys: ["magnificationExpand"]
                text: I18n.tr("Push neighboring icons", "dock setting: shift adjacent icons and expand dock to avoid overlap")
                checked: dock.config?.magnificationExpand ?? false
                onToggled: checked => dock.setOption("magnificationExpand", checked)
            }
            }
        }

        SettingsDeferred {
            when: dock.hasConfig && dock.isGoodUiPreset

            SettingsToggleCard {
                width: parent.width
                iconName: "zoom_in"
            settingKey: "dockGoodUiMagnification"
            tags: ["dock", "zoom", "magnification", "spring", "goodui", "scale"]
            title: I18n.tr("Spring magnification", "dock goodui magnification toggle")
            checked: dock.config?.magnification ?? true
            onToggled: checked => dock.setOption("magnification", checked)

            SettingsButtonGroupRow {
                readonly property var levelValues: [130, 150, 175]

                settingKey: "dockGoodUiMagnificationLevel"
                tags: ["dock", "zoom", "magnification", "preset", "subtle", "strong", "max"]
                resetKeys: []
                text: I18n.tr("Strength", "dock magnification strength preset")
                model: [I18n.tr("Subtle", "magnification strength preset"), I18n.tr("Strong", "magnification strength preset"), I18n.tr("Max", "magnification strength preset")]
                buttonPadding: Theme.spacingS
                currentIndex: levelValues.indexOf(Math.round(dock.config?.magnificationScale ?? 150))
                onSelectionChanged: (index, selected) => {
                    if (!selected || index < 0 || index >= levelValues.length)
                        return;
                    dock.setOption("magnificationScale", levelValues[index]);
                }
            }

            SettingsSliderRow {
                settingKey: "dockGoodUiMagnificationScale"
                tags: ["dock", "zoom", "magnification", "scale"]
                resetStore: dock
                resetKeys: ["magnificationScale"]
                text: I18n.tr("Scale")
                value: dock.config?.magnificationScale ?? 150
                minimum: 105
                maximum: 175
                step: 5
                unit: "%"
                onSliderValueChanged: value => dock.setOption("magnificationScale", value)
            }

            SettingsToggleRow {
                settingKey: "dockGoodUiMagnificationExpand"
                tags: ["dock", "zoom", "magnification", "expand", "displace", "shift"]
                resetStore: dock
                resetKeys: ["magnificationExpand"]
                text: I18n.tr("Push neighboring icons", "dock setting: shift adjacent icons and expand dock to avoid overlap")
                checked: dock.config?.magnificationExpand ?? true
                onToggled: checked => dock.setOption("magnificationExpand", checked)
            }
            }
        }

        SettingsDeferred {
            when: dock.hasConfig && dock.isGoodUiPreset

            SettingsCard {
                width: parent.width
                iconName: "touch_app"
            title: I18n.tr("Interactions", "dock goodui interaction card title")
            settingKey: "dockGoodUiInteractions"
            tags: ["dock", "interaction", "tooltip", "goodui"]

            SettingsButtonGroupRow {
                readonly property var delayValues: [0, 120, 250]

                settingKey: "dockGoodUiTooltipDelay"
                tags: ["dock", "tooltip", "delay", "hover"]
                resetStore: dock
                resetKeys: ["tooltipDelayMs"]
                text: I18n.tr("Tooltip delay", "dock tooltip reveal delay setting")
                model: [I18n.tr("Instant", "tooltip delay preset"), I18n.tr("Fast", "tooltip delay preset"), I18n.tr("Standard", "tooltip delay preset")]
                buttonPadding: Theme.spacingS
                currentIndex: delayValues.indexOf(dock.config?.tooltipDelayMs ?? 120)
                onSelectionChanged: (index, selected) => {
                    if (!selected || index < 0 || index >= delayValues.length)
                        return;
                    dock.setOption("tooltipDelayMs", delayValues[index]);
                }
            }
            }
        }

        SettingsDeferred {
            when: dock.hasConfig && dock.isGoodUiPreset

            SettingsToggleCard {
                width: parent.width
                iconName: "notifications_active"
            settingKey: "dockGoodUiBadges"
            tags: ["dock", "notification", "badge", "unread", "dot", "pulse", "goodui"]
            title: I18n.tr("Notification badges", "dock unread notification badges card title")
            checked: dock.config?.notificationBadges ?? true
            onToggled: checked => dock.setOption("notificationBadges", checked)

            SettingsButtonGroupRow {
                settingKey: "dockGoodUiBadgeStyle"
                tags: ["dock", "notification", "badge", "dot", "count"]
                resetStore: dock
                resetKeys: ["notificationBadgeStyle"]
                text: I18n.tr("Badge style", "dock notification badge style setting")
                model: [I18n.tr("Count", "dock badge style: unread count pill"), I18n.tr("Dot", "dock badge style: compact dot")]
                buttonPadding: Theme.spacingS
                currentIndex: (dock.config?.notificationBadgeStyle ?? "count") === "dot" ? 1 : 0
                onSelectionChanged: (index, selected) => {
                    if (!selected)
                        return;
                    dock.setOption("notificationBadgeStyle", index === 1 ? "dot" : "count");
                }
            }

            SettingsButtonGroupRow {
                readonly property var colorModes: ["primary", "primaryContainer", "error"]

                settingKey: "dockGoodUiBadgeColor"
                tags: ["dock", "notification", "badge", "color", "primary", "tonal", "error"]
                resetStore: dock
                resetKeys: ["notificationBadgeColor"]
                text: I18n.tr("Badge color", "dock notification badge color setting")
                model: [I18n.tr("Primary"), I18n.tr("Tonal", "material container badge color option"), I18n.tr("Error")]
                buttonPadding: Theme.spacingS
                currentIndex: Math.max(0, colorModes.indexOf(dock.config?.notificationBadgeColor ?? "primary"))
                onSelectionChanged: (index, selected) => {
                    if (!selected || index < 0 || index >= colorModes.length)
                        return;
                    dock.setOption("notificationBadgeColor", colorModes[index]);
                }
            }

            SettingsToggleRow {
                settingKey: "dockGoodUiBadgePulse"
                tags: ["dock", "notification", "badge", "pulse", "ring"]
                resetStore: dock
                resetKeys: ["notificationBadgePulse"]
                text: I18n.tr("Pulse ring", "dock notification badge pulse ring setting")
                description: I18n.tr("Expand a brief ring when new unread notifications arrive")
                checked: dock.config?.notificationBadgePulse ?? true
                onToggled: checked => dock.setOption("notificationBadgePulse", checked)
            }
            }
        }

        SettingsDeferred {
            when: dock.appsEntry !== null

            SettingsCard {
                width: parent.width
                iconName: "auto_awesome"
            title: I18n.tr("Visual effects")
            settingKey: "dockVisualEffects"
            tags: ["dock", "indicator", "running", "active", "colorize", "highlight"]

            SettingsToggleRow {
                text: I18n.tr("Indicators")
                checked: !dock.appsValue("appsDockHideIndicators")
                onToggled: checked => dock.setAppsOption("appsDockHideIndicators", !checked)
            }

            SettingsButtonGroupRow {
                resetStore: dock
                resetKeys: ["indicatorStyle"]
                text: I18n.tr("Indicator style")
                enabled: !dock.appsValue("appsDockHideIndicators")
                model: [I18n.tr("Circle", "dock indicator style option"), I18n.tr("Line", "dock indicator style option")]
                buttonPadding: Theme.spacingS
                currentIndex: dock.config?.indicatorStyle === "circle" ? 0 : 1
                onSelectionChanged: (index, selected) => {
                    if (!selected)
                        return;
                    dock.setOption("indicatorStyle", index === 0 ? "circle" : "line");
                }
            }

            SettingsToggleRow {
                text: I18n.tr("Colorize active")
                checked: dock.appsValue("appsDockColorizeActive")
                onToggled: checked => dock.setAppsOption("appsDockColorizeActive", checked)
            }

            ColorDropdownRow {
                resetStore: dock.apps
                resetKeys: ["appsDockActiveColorMode"]
                text: I18n.tr("Active color")
                enabled: dock.appsValue("appsDockColorizeActive")
                options: [({
                            "value": "primary",
                            "label": I18n.tr("Primary")
                        }), ({
                            "value": "secondary",
                            "label": I18n.tr("Secondary")
                        }), ({
                            "value": "primaryContainer",
                            "label": I18n.tr("Primary Container")
                        }), ({
                            "value": "error",
                            "label": I18n.tr("Error")
                        }), ({
                            "value": "success",
                            "label": I18n.tr("Success", "noun, theme color name in active color dropdown")
                        })]
                currentMode: dock.appsValue("appsDockActiveColorMode")
                onModeSelected: mode => dock.setAppsOption("appsDockActiveColorMode", mode)
            }
            }
        }

        SettingsDeferred {
            when: dock.paintsOwnSurface

            SettingsCard {
                width: parent.width
                iconName: "opacity"
                title: I18n.tr("Surface")
                settingKey: "dockSurface"
                tags: ["dock", "background", "opacity", "transparency", "override"]

                OpacityOverrideRow {
                    settingKey: "dockOpacity"
                    tags: ["dock", "opacity", "transparency", "override", "interface", "style"]
                    isDock: true
                    config: dock.config
                }
            }
        }

        SettingsDeferred {
            when: dock.hasConfig && !dock.connectedFrameModeActive

            SettingsToggleCard {
                width: parent.width
                iconName: "border_style"
            settingKey: "dockBorder"
            tags: ["dock", "border", "outline"]
            title: I18n.tr("Border")
            checked: dock.config?.borderEnabled ?? false
            onToggled: checked => dock.setOption("borderEnabled", checked)

            SettingsButtonGroupRow {
                resetStore: dock
                resetKeys: ["borderColor"]
                readonly property var colors: ["surfaceText", "secondary", "primary"]

                text: I18n.tr("Color", "noun, settings label for choosing a border, shadow or frame color")
                model: [I18n.tr("Surface", "color option"), I18n.tr("Secondary", "color option"), I18n.tr("Primary", "color option")]
                buttonPadding: Theme.spacingS
                minButtonWidth: 44
                textSize: Theme.fontSizeSmall
                currentIndex: Math.max(0, colors.indexOf(dock.config?.borderColor ?? "surfaceText"))
                onSelectionChanged: (index, selected) => {
                    if (!selected)
                        return;
                    dock.setOption("borderColor", colors[index]);
                }
            }

            SettingsSliderRow {
                resetStore: dock
                resetKeys: ["borderOpacity"]
                text: I18n.tr("Opacity")
                value: Math.round((dock.config?.borderOpacity ?? 1) * 100)
                minimum: 0
                maximum: 100
                onSliderValueChanged: value => dock.setOption("borderOpacity", value / 100)
            }

            SettingsSliderRow {
                resetStore: dock
                resetKeys: ["borderThickness"]
                text: I18n.tr("Thickness", "slider label, border or outline width in pixels")
                value: dock.config?.borderThickness ?? 1
                minimum: 1
                maximum: 10
                unit: "px"
                onSliderValueChanged: value => dock.setOption("borderThickness", value)
            }
            }
        }

        SettingsControlledBy {
            visible: dock.connectedFrameModeActive
            parentModal: root.parentModal
            section: "frameBorder"
            settingLabel: I18n.tr("Dock margin, opacity, and border")
            reason: I18n.tr("Managed by Frame in Connected Mode")
        }
    }
}
