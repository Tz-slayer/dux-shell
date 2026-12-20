pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import qs.DCommon.Widgets
import "../../Common/BluetoothDeviceCatalog.js" as Catalog

Item {
    id: root

    signal fallbackPopupRequested(var screen, var payload)
    signal fallbackDismissRequested

    Component.onCompleted: IslandActivityService.registerRenderer("bluetooth_connect", compactFaceComponent, expandedFaceComponent)

    function publishToIsland(screen, payload) {
        if (!SettingsData.dankIslandEnabled)
            return false;
        const configs = SettingsData.activeIslandConfigsForScreen(screen);
        const host = configs.find(cfg => !SettingsData.isDotBarConfig(cfg)) ?? configs[0];
        if (!host)
            return false;
        const screenName = screen?.name ?? "";
        const session = IslandActivityService.sessions.find(s => s.screenName === screenName && s.barId === host.id);
        if (!session?.accepts({
                "source": "bluetooth_connect",
                "screen": screenName,
                "barId": host.id
            }))
            return false;
        const id = "connect";
        return IslandActivityService.publish("bluetooth_connect", id, {
            "title": payload.name || I18n.tr("Bluetooth"),
            "icon": payload.iconName || "headphones",
            "duration": 6000,
            "announce": true,
            "autoExpand": true,
            "priority": 75,
            "screen": screenName,
            "barId": host.id,
            "data": payload
        });
    }

    function dismissAll() {
        IslandActivityService.clearSource("bluetooth_connect");
        IslandActivityService.registerRenderer("bluetooth_connect", compactFaceComponent, expandedFaceComponent);
        fallbackDismissRequested();
    }

    Connections {
        target: BluetoothService

        function onConnectPopupRequested(payload) {
            const screen = CompositorService.getFocusedScreen() ?? Quickshell.screens[0] ?? null;
            if (!screen)
                return;
            if (root.publishToIsland(screen, payload))
                return;
            root.fallbackPopupRequested(screen, payload);
        }
    }

    Component {
        id: compactFaceComponent

        Item {
            id: compactRoot

            readonly property var host: parent
            readonly property var activity: host?.activity ?? null
            readonly property var dataPayload: activity?.data ?? null
            readonly property string address: dataPayload?.address ?? ""
            readonly property var liveDevice: BluetoothService.deviceByAddress(address)
            readonly property int pct: {
                if (liveDevice)
                    return BluetoothService.bestBatteryPercent(liveDevice);
                return Catalog.levelOr(dataPayload?.accessory?.main, dataPayload?.battery);
            }
            readonly property color fg: host?.foreground ?? Theme.surfaceText

            implicitWidth: Math.min(host?.controller?.mediaCompactMaxLength ?? 320, compactRow.implicitWidth + (host?.contentInset ?? Theme.spacingM) * 2)
            implicitHeight: host?.controller?.compactFaceThickness ?? Theme.minimumTouchTargetSize

            Row {
                id: compactRow
                anchors.centerIn: parent
                spacing: Theme.spacingS

                DIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: compactRoot.dataPayload?.iconName || "headphones"
                    size: Theme.iconSizeSmall
                    color: Theme.primary
                }

                StyledText {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, 160)
                    text: compactRoot.liveDevice?.name || compactRoot.dataPayload?.name || I18n.tr("Bluetooth")
                    color: compactRoot.fg
                    font.pixelSize: Theme.fontSizeSmall
                    font.weight: Theme.fontWeightMedium
                    elide: Text.ElideRight
                }

                StyledText {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: compactRoot.pct >= 0
                    text: `${compactRoot.pct}%`
                    color: Theme.primary
                    font.pixelSize: Theme.fontSizeSmall
                    font.weight: Theme.fontWeightBold
                }
            }
        }
    }

    Component {
        id: expandedFaceComponent

        Item {
            id: expandedRoot

            readonly property var host: parent
            readonly property var controller: host?.controller ?? null
            readonly property var activity: host?.activity ?? null
            readonly property real inset: host?.contentInset ?? Theme.spacingL

            implicitWidth: Math.min(360, controller?.dashboardAvailableWidth ?? 360)
            implicitHeight: card.implicitHeight + inset * 2

            BluetoothConnectCard {
                id: card
                anchors {
                    left: parent.left
                    right: parent.right
                    top: parent.top
                    margins: expandedRoot.inset
                }
                payload: expandedRoot.activity?.data ?? null
                live: expandedRoot.host?.live ?? true
                paused: expandedRoot.controller?.pointerInside ?? false
                onCloseRequested: {
                    if (expandedRoot.activity)
                        IslandActivityService.remove(expandedRoot.activity.source, expandedRoot.activity.id);
                    expandedRoot.controller?.requestCollapse();
                }
                onDetailsRequested: {
                    const targetScreen = expandedRoot.controller?.screen ?? null;
                    expandedRoot.controller?.requestCollapse();
                    PopoutService.openControlCenter(0, 0, 0, "bluetooth", targetScreen);
                }
            }
        }
    }
}
