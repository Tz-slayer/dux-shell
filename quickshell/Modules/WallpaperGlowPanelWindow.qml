import QtQuick
import Quickshell
import Quickshell.Wayland

PanelWindow {
    id: glowWindow

    property var screenData: null
    property var glowController: null

    screen: screenData
    WlrLayershell.namespace: "dms:wallpaper-glow"
    WlrLayershell.layer: WlrLayer.Background
    WlrLayershell.exclusionMode: ExclusionMode.Ignore
    WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

    anchors.top: true
    anchors.bottom: true
    anchors.left: true
    anchors.right: true

    color: "transparent"
    visible: glowController?.shown ?? false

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
