pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.DCommon.Widgets
import "../../Common/BluetoothDeviceCatalog.js" as Catalog

Item {
    id: root

    property int batteryLevel: Catalog.NO_LEVEL
    property bool mainCharging: false
    property bool isTws: false
    property int leftLevel: Catalog.NO_LEVEL
    property bool leftCharging: false
    property int rightLevel: Catalog.NO_LEVEL
    property bool rightCharging: false
    property int caseLevel: Catalog.NO_LEVEL
    property bool caseCharging: false
    property string singleIcon: "headphones"
    property bool live: true

    readonly property bool hasSlotReadings: leftLevel >= 0 || rightLevel >= 0 || caseLevel >= 0
    readonly property bool showSlots: isTws && hasSlotReadings
    readonly property real cardSpacing: Theme.spacingS
    readonly property real slotWidth: Math.max(0, (width - cardSpacing * 2) / 3)
    readonly property real minimumSlotHeight: Theme.iconButtonSize + Theme.spacingXS + Math.ceil(valueMetrics.height) + Theme.spacingM * 2

    TextMetrics {
        id: valueMetrics
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSizeMedium
        font.weight: Theme.fontWeightBold
        text: "100%"
    }

    readonly property var slots: {
        if (showSlots) {
            return [
                { "label": "L", "icon": "", "level": leftLevel, "charging": leftCharging },
                { "label": "R", "icon": "", "level": rightLevel, "charging": rightCharging },
                { "label": "", "icon": "battery_charging_full", "level": caseLevel, "charging": caseCharging }
            ];
        }
        return [
            { "label": "", "icon": singleIcon || "headphones", "level": batteryLevel, "charging": mainCharging }
        ];
    }

    function ringColorFor(level, charging) {
        if (charging)
            return Theme.primary;
        switch (Catalog.batteryTone(level)) {
        case "error":
            return Theme.error;
        case "warning":
            return Theme.warning;
        case "neutral":
            return Theme.outlineMedium;
        default:
            return Theme.primary;
        }
    }

    implicitHeight: Math.max(minimumSlotHeight, slotsRow.implicitHeight)

    Row {
        id: slotsRow
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: root.cardSpacing

        Repeater {
            model: root.slots

            Rectangle {
                id: card
                required property var modelData
                readonly property int pct: Catalog.level(modelData.level)
                readonly property bool hasLevel: pct >= 0
                readonly property bool charging: modelData.charging === true

                width: root.showSlots ? root.slotWidth : Math.max(root.slotWidth, Math.min(root.width, root.slotWidth * 1.4))
                height: cardCol.implicitHeight + Theme.spacingM * 2
                radius: Theme.cornerRadiusL
                color: card.charging ? Theme.withAlpha(Theme.primaryContainer, 0.55) : Theme.chipSurface
                border.width: Theme.layerOutlineWidth
                border.color: card.charging ? Theme.withAlpha(Theme.primary, 0.4) : Theme.outlineMedium

                Column {
                    id: cardCol
                    anchors.centerIn: parent
                    width: parent.width - Theme.spacingM
                    spacing: Theme.spacingXS

                    DRingGauge {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Theme.iconButtonSize
                        height: width
                        value: card.hasLevel ? card.pct / 100.0 : 0
                        strokeWidth: Theme.spacingXS
                        trackGap: Theme.spacingXXS
                        ringColor: root.ringColorFor(card.pct, card.charging)
                        trackColor: Theme.withAlpha(Theme.onSurface, Theme.stateLayerFocus)
                        animated: root.live

                        DIcon {
                            anchors.centerIn: parent
                            visible: card.charging || card.modelData.icon !== ""
                            name: card.charging ? "bolt" : card.modelData.icon
                            size: Theme.iconSizeSmall
                            color: card.charging ? Theme.primary : Theme.surfaceText
                        }

                        StyledText {
                            anchors.centerIn: parent
                            visible: !card.charging && card.modelData.icon === "" && card.modelData.label !== ""
                            text: card.modelData.label
                            font.pixelSize: Theme.fontSizeSmall
                            font.weight: Theme.fontWeightBold
                            color: Theme.surfaceText
                        }
                    }

                    NumericText {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: card.hasLevel ? `${card.pct}%` : "--"
                        reserveText: "100%"
                        font.pixelSize: Theme.fontSizeMedium
                        font.weight: Theme.fontWeightBold
                        color: card.hasLevel ? Theme.surfaceText : Theme.surfaceVariantText
                    }
                }
            }
        }
    }
}
