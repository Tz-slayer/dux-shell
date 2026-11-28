import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Services

SubsurfaceWindow {
    id: fgWindow

    property var screenData: null
    property var depthController: null
    property string wallpaperPath: ""
    property real screenScale: 1
    property bool transitioning: false
    property bool scrolling: false
    property bool overviewBlurActive: false
    property bool active: false
    property real stackZ: 500
    readonly property string screenName: screenData?.name ?? ""
    readonly property alias contentReady: fgContent.contentReady
    readonly property alias contentVisible: fgContent.contentVisible

    parentWindow: BackgroundLayerHost.windowForScreen(screenName)
    x: 0
    y: 0
    z: stackZ
    desync: true
    implicitWidth: parentWindow ? parentWindow.width : (screenData?.width ?? 0)
    implicitHeight: parentWindow ? parentWindow.height : (screenData?.height ?? 0)
    color: "transparent"
    visible: fgContent.contentVisible

    Region {
        id: emptyRegion
    }

    mask: emptyRegion

    WallpaperDepthForegroundContent {
        id: fgContent
        anchors.fill: parent
        hostWindow: fgWindow
        screenData: fgWindow.screenData
        depthController: fgWindow.depthController
        wallpaperPath: fgWindow.wallpaperPath
        screenScale: fgWindow.screenScale
        transitioning: fgWindow.transitioning
        scrolling: fgWindow.scrolling
        overviewBlurActive: fgWindow.overviewBlurActive
        active: fgWindow.active
    }
}
