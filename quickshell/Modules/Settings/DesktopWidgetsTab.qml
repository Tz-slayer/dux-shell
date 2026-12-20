pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import qs.DCommon.Widgets
import qs.Modules.Plugins
import qs.Modules.Settings.Widgets

Item {
    id: root
    LayoutMirroring.enabled: I18n.isRtl
    LayoutMirroring.childrenInherit: true

    property var parentModal: null

    readonly property var allInstances: SettingsData.desktopWidgetInstances || []

    function configureWidget(instanceId, title) {
        SettingsUiState.selectedDesktopWidgetId = instanceId;
        SettingsUiState.selectedWidgetTitle = title;
        parentModal?.navigateTo("desktop_widget");
    }

    function showWidgetBrowser() {
        widgetBrowserLoader.active = true;
        if (widgetBrowserLoader.item)
            widgetBrowserLoader.item.show();
    }

    function showDesktopPluginBrowser() {
        desktopPluginBrowserLoader.active = true;
        if (desktopPluginBrowserLoader.item)
            desktopPluginBrowserLoader.item.show();
    }

    LazyLoader {
        id: widgetBrowserLoader
        active: false

        DesktopWidgetBrowser {
            targetScreen: ShellLayout.realScreens.find(screen => screen.name === (SettingsUiState.selectedWallpaperScreen || CompositorService.getFocusedScreenName())) ?? ShellLayout.realScreens[0] ?? null
            parentModal: root.parentModal
            onWidgetAdded: widgetType => {
                ToastService.showInfo(I18n.tr("Widget added"));
            }
        }
    }

    LazyLoader {
        id: desktopPluginBrowserLoader
        active: false

        PluginBrowser {
            parentModal: root.parentModal
            typeFilters: ["desktop-widget"]
        }
    }

    SettingsPage {
        id: mainColumn

        SettingsDeferred {
            SettingsCard {
                settingKey: "desktopGeneral"
                tags: ["desktop", "context", "menu", "right click", "wallpaper", "overview", "animation", "aperture", "apparition", "doom", "glitch", "glide", "hexagon", "morph", "tv", "wormhole", "pixel"]
                width: parent.width
                iconName: "mouse"
                title: I18n.tr("General")

                SettingsDropdownRow {
                    settingKey: "desktopContextMenu"
                    text: I18n.tr("Right-click menu")
                    description: I18n.tr("Auto turns it off on compositors that use clicks on the empty desktop themselves", "desktop context menu dropdown description")
                    options: [I18n.tr("Auto"), I18n.tr("On"), I18n.tr("Off")]
                    readonly property var values: ["auto", "on", "off"]
                    currentValue: options[Math.max(0, values.indexOf(SettingsData.desktopContextMenu))]
                    onValueChanged: value => SettingsData.set("desktopContextMenu", values[options.indexOf(value)])
                }

                SettingsDropdownRow {
                    settingKey: "desktopWidgetOverviewAnimation"
                    text: I18n.tr("Overview animation")
                    description: I18n.tr("Transition used when desktop widgets hide or reappear in overview", "desktop widget overview animation dropdown description")
                    options: [
                        I18n.tr("Minimal"),
                        I18n.tr("Aperture Panels"),
                        I18n.tr("Apparition"),
                        I18n.tr("Doom"),
                        I18n.tr("Glitch"),
                        I18n.tr("Glide"),
                        I18n.tr("Hexagon"),
                        I18n.tr("Morph"),
                        I18n.tr("TV Glitch"),
                        I18n.tr("Wormhole"),
                        I18n.tr("TV Effect"),
                        I18n.tr("Pixel Wipe")
                    ]
                    readonly property var values: [
                        "minimal",
                        "aperture-panels",
                        "apparition",
                        "doom",
                        "glitch",
                        "glide",
                        "hexagon",
                        "morph",
                        "tv-glitch",
                        "wormhole",
                        "tv-effect",
                        "pixel-wipe"
                    ]
                    currentValue: options[Math.max(0, values.indexOf(SettingsData.desktopWidgetOverviewAnimation))]
                    onValueChanged: value => SettingsData.set("desktopWidgetOverviewAnimation", values[options.indexOf(value)])
                }
            }
        }

        SettingsDeferred {
            SettingsCard {
                settingKey: "desktopLayersManager"
                tags: ["layer", "layers", "z-index", "background", "bottom", "overlay", "preview"]
                width: parent.width
                iconName: "layers"
                title: I18n.tr("Layers")
                collapsible: true
                expanded: true

                DesktopLayerManager {
                    width: parent.width
                    allowConfigure: true
                    onConfigureRequested: (instanceId, title) => root.configureWidget(instanceId, title)
                }
            }
        }

        StyledText {
            visible: root.allInstances.length === 0
            text: I18n.tr("No widgets added. Click \"Add widget\" to get started.")
            font.pixelSize: Theme.fontSizeMedium
            color: Theme.surfaceVariantText
            width: parent.width
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignLeft
        }

        SettingsDeferred {
            SettingsCard {
                width: parent.width
                iconName: "info"
                title: I18n.tr("Help", "noun, card title for desktop widget usage tips")

                SettingsRow {
                    iconName: "drag_indicator"
                    iconBox: true
                    title: I18n.tr("Drag to reorder")
                    subtitle: I18n.tr("Drag the handle to reorder stacking or move a widget to another layer")
                }
            }
        }

        SettingsFabBar {
            DFab {
                text: I18n.tr("Browse plugins")
                iconName: "store"
                colorRole: "secondaryContainer"
                onClicked: root.showDesktopPluginBrowser()
            }

            DFab {
                text: I18n.tr("Edit widgets")
                iconName: "edit"
                colorRole: "secondaryContainer"
                onClicked: DesktopWidgetRegistry.startEditing(null, false)
            }

            DFab {
                text: I18n.tr("Add widget")
                iconName: "add"
                onClicked: root.showWidgetBrowser()
            }
        }
    }
}
