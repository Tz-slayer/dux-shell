import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Common
import qs.Services

// Pointer source for the spatial wallpaper. The surface lives on the background
// layer; desktop widgets are created later and stay above it. The last position
// is kept when the pointer moves onto another surface.
PanelWindow {
    id: root

    required property var targetScreen
    property bool active: false
    property real pointerX: 0
    property real pointerY: 0

    screen: root.targetScreen
    visible: active
    color: "transparent"

    WlrLayershell.namespace: "dms:spatial-input"
    WlrLayershell.layer: WlrLayer.Background
    WlrLayershell.exclusionMode: ExclusionMode.Ignore
    WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

    anchors.top: true
    anchors.bottom: true
    anchors.left: true
    anchors.right: true

    onActiveChanged: {
        if (!active) {
            pointerX = 0;
            pointerY = 0;
        }
    }

    HoverHandler {
        onPointChanged: {
            root.pointerX = Math.max(-1, Math.min(1, point.position.x / Math.max(1, root.width) * 2 - 1));
            root.pointerY = Math.max(-1, Math.min(1, point.position.y / Math.max(1, root.height) * 2 - 1));
            WallpaperDepth.setSpatialPointer(root.targetScreen?.name ?? "", root.pointerX, root.pointerY);
        }
    }

    MouseArea {
        anchors.fill: parent
        enabled: CompositorService.desktopContextMenuEnabled
        acceptedButtons: Qt.RightButton
        onClicked: mouse => PopoutService.desktopContextMenu?.open(root.targetScreen, mouse.x, mouse.y, false)
    }
}
