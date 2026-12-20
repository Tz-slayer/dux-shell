import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Services

SubsurfaceWindow {
    id: glowWindow

    property var screenData: null
    property var glowController: null
    readonly property string screenName: screenData?.name ?? ""

    parentWindow: BackgroundLayerHost.windowForScreen(screenName)
    x: 0
    y: 0
    z: -950
    desync: true
    implicitWidth: parentWindow ? parentWindow.width : (screenData?.width ?? 0)
    implicitHeight: parentWindow ? parentWindow.height : (screenData?.height ?? 0)
    color: "transparent"
    visible: (glowController?.shown ?? false) && parentWindow !== null

    Region {
        id: emptyRegion
    }

    mask: emptyRegion

    WallpaperGlowContent {
        anchors.fill: parent
        mask: glowWindow.glowController?.mask ?? null
        coreTex: glowWindow.glowController?.coreTex ?? null
        infoTex: glowWindow.glowController?.infoTex ?? null
        distTex: glowWindow.glowController?.distTex ?? null
        colorTex: glowWindow.glowController?.colorTex ?? null
        fillMode: glowWindow.glowController?.fillMode ?? 2
        shown: glowWindow.glowController?.shown ?? false
    }
}
