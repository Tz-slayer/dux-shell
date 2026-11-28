import QtQuick
import qs.Common

Rectangle {
    readonly property var _pal: Theme.ofWindow(Window.window)
    property bool vertical: false

    width: vertical ? Theme.dividerWidth : parent?.width ?? 0
    height: vertical ? SettingsMetrics.splitDividerHeight : Theme.dividerWidth
    color: _pal.outlineVariant
    visible: !(parent?.isSettingsGroupHost ?? false)
    anchors.verticalCenter: vertical ? parent?.verticalCenter : undefined
}
