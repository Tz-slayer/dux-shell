pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Widgets
import qs.DCommon.Widgets

Item {
    id: root
    required property bool gridEnabled
    required property int gridSize

    signal toggleGridRequested
    signal stepGridRequested(int delta)

    readonly property var canvasItems: [
        {
            id: "grid",
            kind: "toggle",
            icon: "grid_on",
            label: root.gridEnabled ? I18n.tr("Grid: ON", "Widget grid snap status") : I18n.tr("Grid: OFF", "Widget grid snap status"),
            key: "G",
            active: root.gridEnabled,
            enabled: true,
            accentColor: Theme.primary
        },
        {
            id: "gridStep",
            kind: "stepper",
            dividerBefore: true,
            decToolId: "gridDec",
            incToolId: "gridInc",
            decKey: "Z",
            incKey: "X",
            valueText: root.gridSize + "px",
            reserveText: "200px",
            canDec: root.gridSize > 10,
            canInc: root.gridSize < 200,
            decTip: I18n.tr("Grid", "Grid") + " -10px",
            incTip: I18n.tr("Grid", "Grid") + " +10px"
        }
    ]

    function triggerTool(toolId) {
        switch (toolId) {
        case "grid":
            root.toggleGridRequested();
            break;
        case "gridDec":
            root.stepGridRequested(-10);
            break;
        case "gridInc":
            root.stepGridRequested(10);
            break;
        }
    }

    implicitWidth: canvasPill.width
    height: Theme.buttonHeightXS

    component ToolKeyButton: Rectangle {
        id: btn
        property string toolId: ""
        property string iconName: ""
        property string labelText: ""
        property string keyText: ""
        property bool active: false
        property bool canTrigger: true
        property color accentColor: Theme.primary
        property var tooltip: null

        readonly property real padX: (iconName !== "" || labelText !== "") ? Theme.spacingXS : 0

        width: btnRow.implicitWidth + padX * 2
        height: root.height - Theme.spacingXXS * 2
        radius: Math.max(Theme.cornerRadiusXS, Theme.cornerRadius - Theme.spacingXXS)
        color: "transparent"
        opacity: canTrigger ? 1 : 0.38

        Row {
            id: btnRow
            anchors.centerIn: parent
            spacing: btn.labelText !== "" ? Theme.spacingS : Theme.spacingXS

            DIcon {
                anchors.verticalCenter: parent.verticalCenter
                visible: btn.iconName !== ""
                name: btn.iconName
                size: Theme.iconSizeSmall
                color: btn.active ? btn.accentColor : Theme.surfaceText
            }

            StyledText {
                anchors.verticalCenter: parent.verticalCenter
                visible: btn.labelText !== ""
                text: btn.labelText
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.surfaceText
            }

            DKeycap {
                anchors.verticalCenter: parent.verticalCenter
                text: btn.keyText
                textColor: btn.active ? btn.accentColor : Theme.secondary
            }
        }

        StateLayer {
            disabled: !btn.canTrigger
            tooltipText: btn.tooltip
            tooltipSide: "top"
            stateColor: btn.active ? btn.accentColor : Theme.surfaceText
            onClicked: root.triggerTool(btn.toolId)
        }
    }

    component ToolSection: Row {
        id: section

        required property var items
        property real itemSpacing: Theme.spacingM

        spacing: itemSpacing
        height: parent.height

        Repeater {
            model: section.items

            delegate: Row {
                id: entryRow
                required property var modelData
                required property int index

                anchors.verticalCenter: parent.verticalCenter
                height: parent.height
                spacing: section.itemSpacing

                Rectangle {
                    visible: entryRow.index > 0 && (entryRow.modelData.dividerBefore ?? false)
                    width: Theme.dividerWidth
                    height: Theme.iconSizeSmall
                    color: Theme.outline
                    anchors.verticalCenter: parent.verticalCenter
                }

                ToolKeyButton {
                    visible: entryRow.modelData.kind === "toggle" || entryRow.modelData.kind === "action"
                    anchors.verticalCenter: parent.verticalCenter
                    toolId: entryRow.modelData.id
                    iconName: entryRow.modelData.icon ?? ""
                    labelText: entryRow.modelData.label ?? ""
                    keyText: entryRow.modelData.key ?? ""
                    active: entryRow.modelData.active ?? false
                    canTrigger: entryRow.modelData.enabled ?? true
                    accentColor: entryRow.modelData.accentColor ?? Theme.primary
                    tooltip: entryRow.modelData.tip ?? null
                }

                Row {
                    visible: entryRow.modelData.kind === "stepper"
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacingS

                    ToolKeyButton {
                        anchors.verticalCenter: parent.verticalCenter
                        toolId: entryRow.modelData.decToolId ?? ""
                        keyText: entryRow.modelData.decKey ?? ""
                        canTrigger: entryRow.modelData.canDec ?? true
                        tooltip: entryRow.modelData.decTip ?? null
                    }

                    NumericText {
                        anchors.verticalCenter: parent.verticalCenter
                        text: entryRow.modelData.valueText ?? ""
                        reserveText: entryRow.modelData.reserveText ?? ""
                        font.pixelSize: Theme.fontSizeSmall
                        color: Theme.surfaceText
                    }

                    ToolKeyButton {
                        anchors.verticalCenter: parent.verticalCenter
                        toolId: entryRow.modelData.incToolId ?? ""
                        keyText: entryRow.modelData.incKey ?? ""
                        canTrigger: entryRow.modelData.canInc ?? true
                        tooltip: entryRow.modelData.incTip ?? null
                    }
                }
            }
        }
    }

    Rectangle {
        id: canvasPill
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.verticalCenter
        width: canvasRow.implicitWidth + Theme.spacingM * 2
        height: root.height
        radius: Theme.cornerRadius
        color: Theme.hostSurface
        border.width: Theme.layerOutlineWidth
        border.color: Theme.outlineMedium

        ToolSection {
            id: canvasRow
            anchors.centerIn: parent
            items: root.canvasItems
        }
    }
}
