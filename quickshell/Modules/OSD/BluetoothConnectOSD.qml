pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Services
import qs.Widgets
import "../BluetoothConnect"

DOSD {
    id: root

    property var payload: null

    osdKind: "bluetoothConnect"
    osdWidth: Math.min(Theme.osdMediaWidth, screenWidth - Theme.spacingM * 2)
    osdHeight: Math.min(screenHeight - Theme.spacingL * 2, ((contentLoader.item as BluetoothOsdContent)?.cardHeight ?? 0) + Theme.spacingL * 2)
    surfaceRadius: Theme.cornerRadiusXL
    autoHideInterval: 6000
    enableMouseInteraction: true

    function showPayload(nextPayload) {
        payload = nextPayload;
        show();
    }

    component BluetoothOsdContent: Item {
        id: osdContent

        readonly property real cardHeight: card.implicitHeight

        anchors.fill: parent

        HoverHandler {
            id: hoverHandler
            onHoveredChanged: {
                if (hovered)
                    root.resetHideTimer();
            }
        }

        MouseArea {
            anchors.fill: parent
            z: -1
            onClicked: root.hide()
        }

        BluetoothConnectCard {
            id: card
            anchors {
                left: parent.left
                right: parent.right
                verticalCenter: parent.verticalCenter
                margins: Theme.spacingL
            }
            payload: root.payload
            live: root.presented
            paused: hoverHandler.hovered
            onCloseRequested: root.hide()
            onDetailsRequested: {
                const targetScreen = root.screen;
                root.hide();
                PopoutService.openControlCenter(0, 0, 0, "bluetooth", targetScreen);
            }
        }
    }

    content: Component {
        BluetoothOsdContent {}
    }
}
