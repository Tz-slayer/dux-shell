pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import qs.Common
import qs.Services
import qs.DCommon.Widgets
import "../../Common/BluetoothDeviceCatalog.js" as Catalog

ColumnLayout {
    id: root

    property var payload: null
    property bool live: true
    property bool paused: false
    property bool showDetailsButton: true

    signal closeRequested
    signal detailsRequested

    readonly property string deviceAddress: payload?.address ?? ""
    readonly property var liveDevice: BluetoothService.deviceByAddress(deviceAddress)
    readonly property var liveAccessory: (deviceAddress ? BluetoothService.accessoryFor(deviceAddress) : null) ?? payload?.accessory ?? null
    readonly property string deviceName: liveDevice?.name || liveDevice?.deviceName || payload?.name || I18n.tr("Bluetooth")
    readonly property string deviceForm: {
        if (payload?.demo)
            return payload.deviceForm ?? Catalog.FORM_OVER_EAR;
        return Catalog.resolveForm(deviceName, liveAccessory?.deviceType ?? payload?.deviceForm ?? null);
    }
    readonly property string iconName: liveDevice ? BluetoothService.getDeviceIcon(liveDevice) : (payload?.iconName ?? "headphones")
    readonly property string codecName: {
        const liveCodec = deviceAddress ? (BluetoothService.deviceCodecs[deviceAddress] || "") : "";
        return liveCodec || payload?.codec || "";
    }
    readonly property string codecTone: Catalog.codecTone(codecName)
    readonly property int fallbackBattery: liveDevice ? BluetoothService.bestBatteryPercent(liveDevice) : Catalog.level(payload?.battery)
    readonly property int mainBattery: Catalog.levelOr(liveAccessory?.main, fallbackBattery)

    spacing: Theme.spacingM

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingM

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingXXS

            StyledText {
                Layout.fillWidth: true
                text: root.deviceName
                color: Theme.surfaceText
                font.pixelSize: Theme.fontSizeLarge
                font.weight: Theme.fontWeightBold
                elide: Text.ElideRight
            }

            RowLayout {
                spacing: Theme.spacingS

                StyledText {
                    text: I18n.tr("Connected")
                    color: Theme.primary
                    font.pixelSize: Theme.fontSizeSmall
                    font.weight: Theme.fontWeightMedium
                }

                DBadge {
                    visible: root.codecName !== ""
                    text: root.codecName
                    color: root.codecTone === "high" ? Theme.primaryContainer : root.codecTone === "standard" ? Theme.secondaryContainer : Theme.chipSurface
                    textColor: root.codecTone === "high" ? Theme.onPrimaryContainer : root.codecTone === "standard" ? Theme.onSecondaryContainer : Theme.surfaceText
                    tooltipText: root.codecName !== "" ? (BluetoothService.getCodecInfo(root.codecName)?.description ?? "") : ""
                }
            }
        }

        DIconButton {
            visible: root.showDetailsButton
            variant: "tonal"
            buttonSize: Theme.buttonHeightXS
            iconName: "tune"
            tooltipText: I18n.tr("Bluetooth")
            Accessible.name: I18n.tr("Bluetooth")
            onClicked: root.detailsRequested()
        }

        DIconButton {
            variant: "text"
            buttonSize: Theme.buttonHeightXS
            iconName: "close"
            tooltipText: I18n.tr("Close")
            Accessible.name: I18n.tr("Close")
            onClicked: root.closeRequested()
        }
    }

    DeviceIllustration {
        Layout.fillWidth: true
        Layout.preferredHeight: 96
        deviceName: root.deviceName
        deviceForm: root.deviceForm
        live: root.live
        paused: root.paused
    }

    BatterySlotCards {
        Layout.fillWidth: true
        live: root.live
        isTws: root.deviceForm === Catalog.FORM_IN_EAR
        batteryLevel: root.mainBattery
        mainCharging: Catalog.flag(root.liveAccessory?.mainCharging)
        leftLevel: Catalog.level(root.liveAccessory?.left)
        leftCharging: Catalog.flag(root.liveAccessory?.leftCharging)
        rightLevel: Catalog.level(root.liveAccessory?.right)
        rightCharging: Catalog.flag(root.liveAccessory?.rightCharging)
        caseLevel: Catalog.level(root.liveAccessory?.case)
        caseCharging: Catalog.flag(root.liveAccessory?.caseCharging)
        singleIcon: root.iconName
    }
}
