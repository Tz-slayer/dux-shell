import QtQuick
import Quickshell
import Quickshell.Wayland

PanelWindow {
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
    readonly property alias contentReady: fgContent.contentReady
    readonly property alias contentVisible: fgContent.contentVisible

    screen: screenData
    WlrLayershell.namespace: "dms:depth-foreground"
    WlrLayershell.layer: WlrLayer.Background
    WlrLayershell.exclusionMode: ExclusionMode.Ignore
    WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

    anchors.top: true
    anchors.bottom: true
    anchors.left: true
    anchors.right: true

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
