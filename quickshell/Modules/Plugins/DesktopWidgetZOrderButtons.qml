pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Services
import qs.DCommon.Widgets

Row {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    required property string instanceId
    property var screen: null
    property var zInfo: null
    property string tooltipSide: "bottom"
    property int buttonSize: Theme.buttonHeightXS
    property int iconSize: Theme.iconSizeSmall
    property color iconColor: _pal.surfaceText

    readonly property bool canMoveUp: zInfo?.canMoveUp ?? false
    readonly property bool canMoveDown: zInfo?.canMoveDown ?? false
    readonly property string aboveName: zInfo?.aboveName ?? ""
    readonly property string belowName: zInfo?.belowName ?? ""

    spacing: Theme.spacingXXS

    Repeater {
        model: [
            {
                action: "top",
                icon: "vertical_align_top",
                canMove: root.canMoveUp,
                tip: I18n.tr("Bring to front", "z-order action: move widget to top of its layer")
            },
            {
                action: "up",
                icon: "arrow_upward",
                canMove: root.canMoveUp,
                tip: root.aboveName ? I18n.tr("Move up (%1)", "z-order action: move widget one step forward above %1").arg(root.aboveName) : I18n.tr("Move up", "z-order action: move widget one step forward")
            },
            {
                action: "down",
                icon: "arrow_downward",
                canMove: root.canMoveDown,
                tip: root.belowName ? I18n.tr("Move down (%1)", "z-order action: move widget one step backward below %1").arg(root.belowName) : I18n.tr("Move down", "z-order action: move widget one step backward")
            },
            {
                action: "bottom",
                icon: "vertical_align_bottom",
                canMove: root.canMoveDown,
                tip: I18n.tr("Send to back", "z-order action: move widget to bottom of its layer")
            }
        ]

        delegate: DActionButton {
            required property var modelData

            buttonSize: root.buttonSize
            iconSize: root.iconSize
            iconName: modelData.icon
            iconColor: modelData.canMove ? root.iconColor : _pal.onSurface_38
            enabled: modelData.canMove
            tooltipText: modelData.tip
            tooltipSide: root.tooltipSide
            onClicked: DesktopWidgetRegistry.moveWidgetZOrder(root.instanceId, modelData.action, root.screen)
        }
    }
}
