import QtQuick
import qs.Common
import qs.DCommon.Widgets

Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    component Layer: Rectangle {
        id: layer

        property string label: ""
        default property alias content: body.data

        width: parent?.width ?? 0
        height: body.y + body.height + Theme.spacingM

        StyledText {
            id: caption
            x: Theme.spacingM
            y: Theme.spacingM
            text: layer.label
            font.pixelSize: Theme.fontSizeSmall
            font.weight: Theme.fontWeightMedium
            color: _pal.surfaceText
        }

        Column {
            id: body
            x: Theme.spacingM
            y: caption.y + caption.height + Theme.spacingS
            width: parent.width - Theme.spacingM * 2
        }
    }

    width: parent?.width ?? 0
    height: host.height

    Layer {
        id: host
        label: I18n.tr("Host")
        color: _pal.hostSurface
        radius: Theme.cornerRadiusL
        border.width: Theme.layerOutlineWidth
        border.color: _pal.withAlpha(_pal.outline, Theme.layerOutlineOpacity)

        Layer {
            label: I18n.tr("Cards")
            color: _pal.cardSurface
            border.width: Theme.layerOutlineWidth
            border.color: _pal.outlineMedium
            radius: Theme.cornerRadiusM

            Layer {
                label: I18n.tr("Chip", "surface role")
                color: _pal.chipSurface
                radius: Theme.cornerRadiusS

                Column {
                    width: parent.width
                    spacing: Theme.spacingS

                    Rectangle {
                        width: parent.width
                        height: nestedLabel.height + Theme.spacingM * 2
                        color: _pal.chipSurfaceNested
                        radius: Theme.cornerRadiusXS

                        StyledText {
                            id: nestedLabel
                            anchors.centerIn: parent
                            text: I18n.tr("Nested chip", "surface role")
                            font.pixelSize: Theme.fontSizeSmall
                            font.weight: Theme.fontWeightMedium
                            color: _pal.surfaceText
                        }
                    }

                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: tooltipLabel.implicitWidth + Theme.spacingM * 2
                        height: tooltipLabel.implicitHeight + Theme.spacingS * 2
                        color: _pal.tooltipSurface
                        radius: Theme.cornerRadiusXS

                        StyledText {
                            id: tooltipLabel
                            anchors.centerIn: parent
                            text: I18n.tr("Tooltip", "surface role")
                            font.pixelSize: Theme.fontSizeSmall
                            color: _pal.tooltipText
                        }
                    }
                }
            }
        }
    }
}
