pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Services
import qs.DCommon.Widgets

Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    required property bool gridEnabled
    required property int gridSize
    property string instanceId: ""
    property var screen: null

    signal toggleGridRequested
    signal stepGridRequested(int delta)

    readonly property var instanceData: {
        void SettingsData.desktopWidgetInstances;
        void SettingsData.lockScreenWidgetInstances;
        void SettingsData.greeterWidgetInstances;
        return instanceId !== "" ? SettingsData.getDesktopWidgetInstance(instanceId) : null;
    }
    readonly property var widgetDef: instanceData ? DesktopWidgetRegistry.getWidget(instanceData.widgetType ?? "") : null
    readonly property string selectedWidgetIcon: widgetDef?.icon ?? "widgets"
    readonly property string selectedWidgetName: instanceData?.name || widgetDef?.name || ""
    readonly property var zInfo: {
        void SettingsData.desktopWidgetInstances;
        void SettingsData.desktopBackgroundStackOrder;
        void SettingsData.lockScreenWidgetInstances;
        void SettingsData.greeterWidgetInstances;
        void BackgroundLayerHost.surfaceRevision;
        return instanceId !== "" ? DesktopWidgetRegistry.getZOrderInfo(instanceId, screen) : null;
    }
    readonly property bool canMoveUp: zInfo?.canMoveUp ?? false
    readonly property bool canMoveDown: zInfo?.canMoveDown ?? false
    readonly property string aboveName: zInfo?.aboveName ?? ""
    readonly property string belowName: zInfo?.belowName ?? ""
    readonly property bool hasContext: contextItems.length > 0

    readonly property var canvasItems: [
        {
            id: "grid",
            kind: "toggle",
            icon: "grid_on",
            label: root.gridEnabled ? I18n.tr("Grid: ON", "Widget grid snap status") : I18n.tr("Grid: OFF", "Widget grid snap status"),
            key: "G",
            active: root.gridEnabled,
            enabled: true,
            accentColor: _pal.primary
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
    readonly property var contextItems: zInfo === null ? [] : [
        {
            id: "orderDown",
            kind: "action",
            icon: "arrow_downward",
            key: "C",
            active: root.canMoveDown,
            enabled: root.canMoveDown,
            accentColor: _pal.warning,
            tip: root.belowName ? I18n.tr("Move down (%1)", "z-order action: move widget one step backward below %1").arg(root.belowName) : I18n.tr("Move down", "z-order action: move widget one step backward")
        },
        {
            id: "orderUp",
            kind: "action",
            icon: "arrow_upward",
            key: "V",
            active: root.canMoveUp,
            enabled: root.canMoveUp,
            accentColor: _pal.info,
            tip: root.aboveName ? I18n.tr("Move up (%1)", "z-order action: move widget one step forward above %1").arg(root.aboveName) : I18n.tr("Move up", "z-order action: move widget one step forward")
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
        case "orderDown":
            DesktopWidgetRegistry.moveWidgetZOrder(root.instanceId, "down", root.screen);
            break;
        case "orderUp":
            DesktopWidgetRegistry.moveWidgetZOrder(root.instanceId, "up", root.screen);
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
        property color accentColor: _pal.primary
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
                color: btn.active ? btn.accentColor : _pal.surfaceText
            }

            StyledText {
                anchors.verticalCenter: parent.verticalCenter
                visible: btn.labelText !== ""
                text: btn.labelText
                font.pixelSize: Theme.fontSizeSmall
                color: _pal.surfaceText
            }

            DKeycap {
                anchors.verticalCenter: parent.verticalCenter
                text: btn.keyText
                textColor: btn.active ? btn.accentColor : _pal.secondary
            }
        }

        StateLayer {
            disabled: !btn.canTrigger
            tooltipText: btn.tooltip
            tooltipSide: "top"
            stateColor: btn.active ? btn.accentColor : _pal.surfaceText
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
                readonly property var _pal: Theme.ofWindow(Window.window)

                required property var modelData
                required property int index

                anchors.verticalCenter: parent.verticalCenter
                height: parent.height
                spacing: section.itemSpacing

                Rectangle {
                    visible: entryRow.index > 0 && (entryRow.modelData.dividerBefore ?? false)
                    width: Theme.dividerWidth
                    height: Theme.iconSizeSmall
                    color: _pal.outline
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
                    accentColor: entryRow.modelData.accentColor ?? _pal.primary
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
                        color: _pal.surfaceText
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
        color: _pal.hostSurface
        border.width: Theme.layerOutlineWidth
        border.color: _pal.outlineMedium

        ToolSection {
            id: canvasRow
            anchors.centerIn: parent
            items: root.canvasItems
        }
    }

    Rectangle {
        id: contextPill

        readonly property real idealX: I18n.isRtl ? canvasPill.x - width - Theme.spacingM : canvasPill.x + canvasPill.width + Theme.spacingM

        visible: root.hasContext
        x: Math.max(Theme.spacingL, Math.min(root.width - Theme.spacingL - width, idealX))
        anchors.verticalCenter: parent.verticalCenter
        width: contextRow.implicitWidth + Theme.spacingS * 2
        height: root.height
        radius: Theme.cornerRadius
        color: _pal.cardSurface
        border.width: Theme.outlineWidth
        border.color: _pal.withAlpha(_pal.primary, 0.45)

        Row {
            id: contextRow
            anchors.centerIn: parent
            height: parent.height
            spacing: Theme.spacingS

            Rectangle {
                id: targetBadge
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.iconSizeSmall + Theme.spacingS
                height: Theme.iconSizeSmall + Theme.spacingS
                radius: Math.max(Theme.cornerRadiusXS, contextPill.radius - Theme.spacingXXS)
                color: _pal.withAlpha(_pal.primary, 0.14)

                DIcon {
                    anchors.centerIn: parent
                    name: root.selectedWidgetIcon
                    size: Theme.iconSizeSmall
                    color: _pal.primary
                }

                StateLayer {
                    disabled: true
                    tooltipText: root.selectedWidgetName !== "" ? root.selectedWidgetName : null
                    tooltipSide: "top"
                }
            }

            Rectangle {
                width: Theme.dividerWidth
                height: Theme.iconSizeSmall
                color: _pal.withAlpha(_pal.primary, 0.28)
                anchors.verticalCenter: parent.verticalCenter
            }

            ToolSection {
                items: root.contextItems
                itemSpacing: Theme.spacingS
            }
        }
    }
}
