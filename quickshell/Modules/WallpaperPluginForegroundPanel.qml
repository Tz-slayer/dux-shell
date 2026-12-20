pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Widgets

// PanelWindow fallback hosting a single coalesced foreground slice when subsurfaces are unavailable.
PanelWindow {
    id: sliceWindow

    property var screenData: null
    property var layerIds: []
    property Component sliceComponent: null
    property real stackZ: 500
    property bool sliceVisible: false
    readonly property alias committed: frameGate.ready
    property string sliceNamespace: "dms:wallpaper-foreground"

    screen: screenData
    WlrLayershell.namespace: sliceNamespace
    WlrLayershell.layer: WlrLayer.Background
    WlrLayershell.exclusionMode: ExclusionMode.Ignore
    WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

    anchors.top: true
    anchors.bottom: true
    anchors.left: true
    anchors.right: true

    color: "transparent"
    visible: sliceVisible && sliceLoader.item !== null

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
