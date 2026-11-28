import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Services

SubsurfaceWindow {
    id: wallpaperWindow

    property var screenData: null
    property var seenScreens: ({})
    property bool desktopMenuOnWallpaper: false
    property var depthController: null
    property bool spatialInputActive: false
    readonly property string screenName: screenData?.name ?? ""
    readonly property alias surfaceContent: content

    parentWindow: BackgroundLayerHost.windowForScreen(screenName)
    x: 0
    y: 0
    z: -1000
    desync: true
    implicitWidth: parentWindow ? parentWindow.width : (screenData?.width ?? 0)
    implicitHeight: parentWindow ? parentWindow.height : (screenData?.height ?? 0)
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
