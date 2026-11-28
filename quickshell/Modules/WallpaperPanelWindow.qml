import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Common

PanelWindow {
    id: wallpaperWindow

    property var screenData: null
    readonly property var dmsPalette: Theme.forScreen(screenData?.name ?? screen?.name ?? "")
    property var seenScreens: ({})
    property bool desktopMenuOnWallpaper: false
    property var depthController: null
    property bool spatialInputActive: false
    readonly property alias surfaceContent: content

    screen: screenData
    WlrLayershell.layer: WlrLayer.Background
    WlrLayershell.exclusionMode: ExclusionMode.Ignore

    anchors.top: true
    anchors.bottom: true
    anchors.left: true
    anchors.right: true

    color: "transparent"
    visible: content.contentReady && !content.surfaceBounce

    Region {
        id: emptyRegion
    }

    mask: desktopMenuOnWallpaper ? null : emptyRegion

    WallpaperSurfaceContent {
        id: content
        anchors.fill: parent
        modelData: wallpaperWindow.screenData
        hostWindow: wallpaperWindow
        seenScreens: wallpaperWindow.seenScreens
        desktopMenuOnWallpaper: wallpaperWindow.desktopMenuOnWallpaper
        depthController: wallpaperWindow.depthController
        spatialInputActive: wallpaperWindow.spatialInputActive
    }
}
