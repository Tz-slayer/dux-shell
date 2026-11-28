import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Common
import qs.Services

Variants {
    id: root
    model: BackgroundLayerHost.supported ? Quickshell.screens : []

    PanelWindow {
        id: hostWindow
        required property var modelData
        readonly property string screenName: modelData?.name ?? ""
        readonly property var dmsPalette: Theme.forScreen(screenName)

        screen: modelData
        WlrLayershell.namespace: "dms:background"
        WlrLayershell.layer: WlrLayer.Background
        WlrLayershell.exclusionMode: ExclusionMode.Ignore
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

        anchors.top: true
        anchors.bottom: true
        anchors.left: true
        anchors.right: true

        color: "transparent"

        Region {
            id: emptyRegion
        }

        mask: emptyRegion

        Component.onCompleted: {
            if ("inputOnly" in hostWindow)
                hostWindow.inputOnly = true;
            BackgroundLayerHost.registerWindow(screenName, hostWindow);
        }

        Component.onDestruction: {
            if (BackgroundLayerHost.windowForScreen(screenName) === hostWindow)
                BackgroundLayerHost.registerWindow(screenName, null);
        }
    }
}
