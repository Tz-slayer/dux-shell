import QtQuick
import qs.Common
import qs.DCommon.Widgets

NumericText {
    readonly property var _pal: Theme.ofWindow(Window.window)
    color: _pal.onSurfaceVariant
    font.pixelSize: Theme.fontSizeSmall
    font.weight: Theme.fontWeightMedium
}
