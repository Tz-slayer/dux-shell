import QtQuick
import qs.Common
import qs.DCommon.Widgets
import qs.Modules.DDash

DRingGauge {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    property real usage: -1
    property string iconName: ""
    property real iconSize: Theme.iconSizeSmall
    property color iconColor: _pal.primary
    property color discColor: _pal.chipSurface

    readonly property real discSize: hasRing ? width - (strokeWidth + DashMetrics.gaugeGap) * 2 : width

    value: usage
    strokeWidth: DashMetrics.gaugeStroke
    trackColor: _pal.withAlpha(_pal.surfaceText, Theme.stateLayerFocus)
    animated: DashMetrics.animationsEnabled
    animationDuration: DashMetrics.meterDuration

    Rectangle {
        anchors.centerIn: parent
        width: root.discSize
        height: root.discSize
        radius: width / 2
        color: root.discColor
    }

    DIcon {
        anchors.centerIn: parent
        name: root.iconName
        size: root.iconSize
        color: root.iconColor
    }
}
