import QtQuick
import Quickshell
import Quickshell.Wayland

SubsurfaceWindow {
    id: subWindow

    color: "transparent"
    desync: true

    property bool clickThrough: false
    property var dmsPalette: null

    Region {
        id: emptyMask
    }

    mask: clickThrough ? emptyMask : null
}
