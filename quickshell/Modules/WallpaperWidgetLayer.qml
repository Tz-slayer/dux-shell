pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import qs.Modules.Plugins

// Widget contents live in the wallpaper window so the mask and the widget
// are composited together. The regular editor supplies the edit overlay.
Item {
    id: root

    required property var screen
    property string maskPath: ""
    property string fillMode: "Fill"
    property bool transitioning: false
    property bool scrolling: false

    readonly property var instances: (SettingsData.desktopWidgetInstances || []).filter(inst =>
        inst.enabled && inst.config?.layer === "wallpaper" &&
        DesktopWidgetRegistry.showsOnScreen(inst.config?.displayPreferences ?? ["all"], root.screen)).reverse()
    readonly property bool hasVisibleWidgets: instances.length > 0 && !DesktopWidgetRegistry.editing
    readonly property bool needsMask: instances.some(inst => inst.config?.depthOcclusion !== false)
    readonly property bool maskMatches: maskPath !== "" && fillMode === "Fill" && !transitioning && !scrolling

    visible: !DesktopWidgetRegistry.editing

    function widgetAt(x, y) {
        if (!visible)
            return "";
        for (let i = widgetRepeater.count - 1; i >= 0; --i) {
            const widget = widgetRepeater.itemAt(i);
            if (widget && widget.visible && x >= widget.x && y >= widget.y && x < widget.x + widget.width && y < widget.y + widget.height)
                return widget.instanceId;
        }
        return "";
    }

    Repeater {
        id: widgetRepeater
        model: ScriptModel {
            objectProp: "id"
            values: root.instances
        }

        delegate: Item {
            id: widget

            required property var modelData
            readonly property string instanceId: modelData.id
            readonly property var instanceData: (SettingsData.desktopWidgetInstances || []).find(inst => inst.id === instanceId) ?? modelData
            readonly property bool masked: root.maskMatches && instanceData.config?.depthOcclusion !== false && maskImage.status === Image.Ready

            x: widgetGeometry.widgetX
            y: widgetGeometry.widgetY
            width: widgetGeometry.widgetWidth
            height: widgetGeometry.widgetHeight

            DesktopWidgetGeometry {
                id: widgetGeometry
                instanceId: widget.instanceId
                instanceData: widget.instanceData
                screen: root.screen
                minWidth: content.contentMinWidth
                minHeight: content.contentMinHeight
                forceSquare: content.contentForceSquare
            }

            DesktopWidgetContent {
                id: content
                anchors.fill: parent
                active: root.hasVisibleWidgets
                pluginId: widget.instanceData.widgetType
                instanceId: widget.instanceId
                instanceData: widget.instanceData
                screen: root.screen
                geometry: widgetGeometry
                layer.enabled: widget.masked
                layer.effect: ShaderEffect {
                    property variant mask: maskCanvas
                    fragmentShader: Qt.resolvedUrl("../Shaders/qsb/widget_mask.frag.qsb")
                }
            }

            // Crop the screen-sized mask to this widget's rectangle, keeping
            // the same PreserveAspectCrop mapping as the Fill wallpaper.
            // Held at zero opacity rather than `visible: false`: a hidden item
            // stops refreshing its layer, and the mask has to follow wallpaper
            // changes. Offscreen parking would draw the mask over the desktop,
            // because this item is only widget-sized.
            Item {
                id: maskCanvas
                width: widget.width
                height: widget.height
                opacity: 0
                layer.enabled: root.maskMatches

                Image {
                    id: maskImage
                    x: -widget.x
                    y: -widget.y
                    width: root.width
                    height: root.height
                    source: root.maskMatches ? Paths.toFileUrl(root.maskPath) : ""
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: false
                    cache: true
                    smooth: true
                }
            }
        }
    }
}
