pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Services
import qs.Widgets

// Wayland subsurface hosting a single coalesced foreground slice from a multi-layer wallpaper plugin.
SubsurfaceWindow {
    id: sliceWindow

    property var screenData: null
    property var layerIds: []
    property Component sliceComponent: null
    property real stackZ: 500
    property bool sliceVisible: false
    readonly property alias committed: frameGate.ready

    readonly property string screenName: screenData?.name ?? ""

    parentWindow: BackgroundLayerHost.windowForScreen(screenName)
    x: 0
    y: 0
    z: stackZ
    desync: true
    implicitWidth: parentWindow ? parentWindow.width : (screenData?.width ?? 0)
    implicitHeight: parentWindow ? parentWindow.height : (screenData?.height ?? 0)
    color: "transparent"
    visible: sliceVisible && parentWindow !== null && implicitWidth > 0 && implicitHeight > 0 && sliceLoader.item !== null

    SurfaceFrameGate {
        id: frameGate
        surfaceVisible: sliceWindow.visible
    }

    Region {
        id: emptyRegion
    }

    mask: emptyRegion

    Loader {
        id: sliceLoader
        anchors.fill: parent
        active: sliceWindow.sliceComponent !== null
        sourceComponent: sliceWindow.sliceComponent

        function syncProps() {
            if (!item)
                return;
            item.layerIds = Qt.binding(() => sliceWindow.layerIds);
            item.screenData = Qt.binding(() => sliceWindow.screenData);
            item.hostWindow = sliceWindow;
            item.active = Qt.binding(() => sliceWindow.sliceVisible);
        }

        onLoaded: syncProps()
    }
}
