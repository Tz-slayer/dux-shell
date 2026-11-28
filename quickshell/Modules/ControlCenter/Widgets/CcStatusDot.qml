import QtQuick
import qs.Common
import qs.Modules.ControlCenter

Rectangle {
    readonly property var _pal: Theme.ofWindow(Window.window)
    property real size: CcMetrics.statusDotSize

    width: size
    height: size
    radius: size / 2
    color: _pal.primary
}
