import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Common
import qs.Services

// Pointer source for the spatial wallpaper on the normal background layer so
// compositor hit-testing sees cursor movement even when dms:background uses place-within-backdrop.
PanelWindow {
    id: root

    required property var targetScreen
    property bool active: false
    property bool spatialEnabled: true
    property var wallpaperPluginItem: null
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
            if (root.targetScreen?.name)
                WallpaperDepth.setSpatialPointer(root.targetScreen.name, 0, 0);
            if (wallpaperPluginItem?.handlePointerMove)
                wallpaperPluginItem.handlePointerMove(0.5, 0.5);
        }
    }

    HoverHandler {
        onPointChanged: {
            const nx = Math.max(0, Math.min(1, point.position.x / Math.max(1, root.width)));
            const ny = Math.max(0, Math.min(1, point.position.y / Math.max(1, root.height)));
            root.pointerX = nx * 2 - 1;
            root.pointerY = ny * 2 - 1;
            if (root.spatialEnabled)
                WallpaperDepth.setSpatialPointer(root.targetScreen?.name ?? "", root.pointerX, root.pointerY);
            if (root.wallpaperPluginItem?.handlePointerMove)
                root.wallpaperPluginItem.handlePointerMove(nx, ny);
        }
    }

    MouseArea {
        anchors.fill: parent
        readonly property bool pluginHandlesClick: !!(root.wallpaperPluginItem?.handlePointerClick)
        enabled: CompositorService.desktopContextMenuEnabled || pluginHandlesClick
        acceptedButtons: pluginHandlesClick ? (Qt.LeftButton | Qt.RightButton) : Qt.RightButton
        onClicked: mouse => {
            if (mouse.button === Qt.LeftButton && root.wallpaperPluginItem?.handlePointerClick) {
                const nx = Math.max(0, Math.min(1, mouse.x / Math.max(1, root.width)));
                const ny = Math.max(0, Math.min(1, mouse.y / Math.max(1, root.height)));
                root.wallpaperPluginItem.handlePointerClick(nx, ny);
                return;
            }
            if (mouse.button === Qt.RightButton && CompositorService.desktopContextMenuEnabled)
                PopoutService.desktopMenu()?.open(root.targetScreen, mouse.x, mouse.y, false);
        }
    }
}
