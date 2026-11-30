import QtQuick
import Quickshell
import Quickshell.Wayland

SubsurfaceWindow {
    id: subWindow

    color: "transparent"
    desync: true

    property bool clickThrough: false

    Region {
        id: emptyMask
    }

    mask: clickThrough ? emptyMask : null
}
