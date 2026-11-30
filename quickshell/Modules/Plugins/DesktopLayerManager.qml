pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.DCommon.Widgets
import qs.Modules.Settings.Widgets
import qs.Services

Column {
    id: root
    readonly property bool isSettingsRow: true
    readonly property bool transparentSlot: true

    property var fixedScreen: null
    property bool compact: false
    property bool showMinimap: true
    property bool allowConfigure: true
    property string selectedKey: ""
    property string selectedInstanceId: ""
    property string hoveredKey: ""
    property var layerCollapsedStates: ({})

    signal itemActivated(string key, string instanceId)
    signal configureRequested(string instanceId, string title)

    readonly property string selectedScreenName: fixedScreen ? (fixedScreen.name ?? "") : (SettingsUiState.selectedWallpaperScreen || CompositorService.getFocusedScreenName() || "")

    readonly property var availableScreens: ShellLayout.realScreens || []
    readonly property var activeScreen: {
        if (fixedScreen)
            return fixedScreen;
        if (!availableScreens.length)
            return null;
        return availableScreens.find(s => s.name === selectedScreenName) ?? availableScreens[0];
    }
    readonly property var layerTree: {
        void SettingsData.desktopWidgetInstances;
        void SettingsData.desktopBackgroundStackOrder;
        void SessionData.desktopWidgetInstancePositions;
        void BackgroundLayerHost.surfaceRevision;
        if (!activeScreen)
            return { sections: [] };
        return DesktopWidgetRegistry.getLayerTree(activeScreen, false);
    }
    readonly property bool dragActive: layerDragGroup.active
    readonly property bool draggingPlugin: dragActive && (layerDragGroup.source?.model?.[layerDragGroup.sourceIndex]?.kind !== "widget")

    function layerTitle(layer) {
        switch (layer) {
        case "overlay":
            return I18n.tr("Overlay");
        case "bottom":
            return I18n.tr("Bottom");
        default:
            return I18n.tr("Background");
        }
    }

    function layerIcon(layer) {
        switch (layer) {
        case "overlay":
            return "flip_to_front";
        case "bottom":
            return "layers";
        default:
            return "wallpaper";
        }
    }

    function iconForNode(node) {
        if (!node)
            return "widgets";
        if (node.kind === "wallpaper")
            return "wallpaper";
        if (node.kind === "plugin")
            return "layers";
        return DesktopWidgetRegistry.getWidget(node.widgetType)?.icon ?? "widgets";
    }

    function toggleLayerCollapsed(layer) {
        const next = Object.assign({}, layerCollapsedStates);
        next[layer] = !(next[layer] ?? false);
        layerCollapsedStates = next;
    }

    function selectItem(key, instanceId) {
        selectedKey = key;
        if (fixedScreen === null && instanceId !== undefined)
            selectedInstanceId = instanceId;
        itemActivated(key, instanceId ?? "");
    }

    spacing: root.compact ? Theme.spacingS : Theme.spacingM

    SettingsReorderGroup {
        id: layerDragGroup

        coordinateItem: root
        onTransferred: (source, sourceIndex, target, targetIndex) => {
            const moved = source.model?.[sourceIndex];
            if (!moved || moved.kind !== "widget" || !moved.instanceId)
                return;
            const targetItems = (target.model || []).slice();
            targetItems.splice(targetIndex, 0, moved);
            const orderedIds = targetItems.filter(it => it?.kind === "widget" && it.instanceId).map(it => it.instanceId);
            const orderedStackIds = target.groupKey === "background"
                ? targetItems.filter(it => (it?.canReorder || it?.kind === "widget") && (it.stackId || it.instanceId)).map(it => it.stackId || it.instanceId)
                : [];
            DesktopWidgetRegistry.moveWidgetToLayerOrder(moved.instanceId, target.groupKey, orderedIds, orderedStackIds);
        }
    }

    SettingsDropdownRow {
        visible: !root.compact && root.fixedScreen === null && root.availableScreens.length > 1
        width: root.width
        text: I18n.tr("Display")
        options: root.availableScreens.map(screen => SettingsData.getScreenDisplayName(screen))
        optionValues: root.availableScreens.map(screen => screen.name)
        currentValue: root.activeScreen?.name ?? ""
        onValueChanged: value => SettingsUiState.selectedWallpaperScreen = value
    }

    SettingsRow {
        visible: root.showMinimap && root.activeScreen !== null
        width: root.width

        body: DesktopLayerMinimap {
            width: parent.width
            screen: root.activeScreen
            layerTree: root.layerTree
            selectedKey: root.hoveredKey !== "" ? root.hoveredKey : root.selectedKey
            selectedInstanceId: root.selectedInstanceId
            maxHeight: root.compact ? 170 : 230
            onItemSelected: (key, instanceId) => root.selectItem(key, instanceId)
        }
    }

    Repeater {
        model: ["overlay", "bottom", "background"]

        delegate: Column {
            id: sectionCol
            required property string modelData

            readonly property string layerKey: modelData
            readonly property var sectionData: (root.layerTree?.sections ?? []).find(s => s.layer === layerKey) ?? null
            readonly property var sectionItems: sectionData?.items ?? []
            readonly property bool collapsed: root.layerCollapsedStates[layerKey] ?? false
            readonly property bool isDropTarget: root.dragActive && layerDragGroup.target === layerList

            width: root.width
            spacing: SettingsMetrics.groupGap

            SettingsRow {
                width: sectionCol.width
                title: root.layerTitle(sectionCol.layerKey)
                iconName: root.layerIcon(sectionCol.layerKey)
                rowColor: sectionCol.isDropTarget ? Theme.selectedContainer : SettingsMetrics.rowColor
                clickable: true
                topRadius: Theme.groupedListOuterRadius
                bottomRadius: (sectionCol.collapsed || (sectionCol.sectionItems.length === 0 && !root.dragActive)) ? Theme.groupedListOuterRadius : SettingsMetrics.groupInnerRadius
                onClicked: root.toggleLayerCollapsed(sectionCol.layerKey)

                StyledText {
                    anchors.verticalCenter: parent.verticalCenter
                    text: sectionCol.sectionItems.length.toString()
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.onSurfaceVariant
                }

                DIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: sectionCol.collapsed ? "expand_more" : "expand_less"
                    size: Theme.iconSize
                    color: Theme.onSurfaceVariant
                }
            }

            Item {
                id: bodyContainer

                width: sectionCol.width
                height: sectionCol.collapsed ? 0 : Math.max(layerList.height, emptyDropZone.visible ? emptyDropZone.height : (emptyLabel.visible ? emptyLabel.implicitHeight + Theme.spacingXS * 2 : 0))
                visible: !sectionCol.collapsed
                clip: false

                SettingsReorderList {
                    id: layerList

                    model: sectionCol.sectionItems
                    enabled: sectionCol.layerKey === "background" || !root.draggingPlugin
                    group: layerDragGroup
                    groupKey: sectionCol.layerKey
                    dropArea: sectionCol
                    onReordered: indices => {
                        const reorderedItems = indices.map(i => sectionCol.sectionItems[i]);
                        const orderedWidgetIds = reorderedItems.filter(it => it?.kind === "widget" && it.instanceId).map(it => it.instanceId);
                        if (sectionCol.layerKey === "background") {
                            const orderedStackIds = reorderedItems.filter(it => it?.canReorder && it.stackId).map(it => it.stackId);
                            DesktopWidgetRegistry.reorderBackgroundStack(orderedStackIds, orderedWidgetIds);
                            return;
                        }
                        DesktopWidgetRegistry.reorderWidgetsInLayer(orderedWidgetIds);
                    }

                    delegate: SettingsReorderRow {
                        id: nodeRow
                        required property var modelData

                        readonly property bool isWidget: modelData.kind === "widget"
                        readonly property bool canReorderItem: modelData.canReorder === true
                        readonly property bool isSelected: (root.selectedKey !== "" && modelData.key === root.selectedKey)
                            || (root.selectedInstanceId !== "" && modelData.instanceId !== "" && modelData.instanceId === root.selectedInstanceId)
                        readonly property color baseColor: isSelected ? Theme.selectedContainer : slotColor

                        reorderList: layerList
                        reorderEnabled: canReorderItem
                        active: isSelected
                        rowColor: dragging ? Theme.blend(baseColor, Theme.onSurface, Theme.stateLayerDrag) : baseColor
                        topRadius: dragging ? Theme.groupedListOuterRadius : SettingsMetrics.groupInnerRadius
                        bottomRadius: dragging || position === layerList.count - 1 ? Theme.groupedListOuterRadius : SettingsMetrics.groupInnerRadius
                        opacity: dragging && layerList.crossSectionActive ? 0 : 1
                        title: modelData.title
                        singleLineTitle: true
                        subtitle: deleteBtn.confirming ? I18n.tr("Confirm Delete") : ""
                        subtitleColor: Theme.error
                        iconName: root.iconForNode(modelData)
                        iconColor: isSelected ? Theme.accentOnSelectedContainer : (canReorderItem ? Theme.primary : Theme.onSurfaceVariant)
                        titleColor: isSelected ? Theme.onSelectedContainer : (canReorderItem ? Theme.surfaceText : Theme.onSurfaceVariant)
                        clickable: true
                        onHeaderHoveredChanged: {
                            if (headerHovered)
                                root.hoveredKey = nodeRow.modelData.key;
                            else if (root.hoveredKey === nodeRow.modelData.key)
                                root.hoveredKey = "";
                        }
                        onClicked: {
                            root.selectItem(nodeRow.modelData.key, nodeRow.modelData.instanceId);
                            if (nodeRow.isWidget && root.allowConfigure && !root.compact)
                                root.configureRequested(nodeRow.modelData.instanceId, nodeRow.modelData.title);
                        }

                        trailing: [
                            DIcon {
                                visible: nodeRow.isWidget && root.allowConfigure && !root.compact
                                anchors.verticalCenter: parent.verticalCenter
                                name: "chevron_right"
                                size: Theme.iconSize
                                color: nodeRow.isSelected ? Theme.onSelectedContainer : Theme.onSurfaceVariant
                                rotation: I18n.isRtl ? 180 : 0
                            },
                            SettingsDivider {
                                visible: nodeRow.isWidget && !root.compact
                                vertical: true
                            },
                            DToggle {
                                visible: nodeRow.isWidget && !root.compact
                                anchors.verticalCenter: parent.verticalCenter
                                hideText: true
                                text: nodeRow.modelData.title
                                checked: nodeRow.modelData.enabled
                                onToggled: isChecked => SettingsData.updateDesktopWidgetInstance(nodeRow.modelData.instanceId, {
                                    enabled: isChecked
                                })
                            },
                            DActionButton {
                                visible: nodeRow.isWidget && !root.compact
                                anchors.verticalCenter: parent.verticalCenter
                                iconName: "content_copy"
                                tooltipText: I18n.tr("Duplicate", "verb, desktop widget menu action")
                                onClicked: SettingsData.duplicateDesktopWidgetInstance(nodeRow.modelData.instanceId)
                            },
                            SettingsDeleteButton {
                                id: deleteBtn
                                visible: nodeRow.isWidget && !root.compact
                                anchors.verticalCenter: parent.verticalCenter
                                onDeleteRequested: {
                                    SettingsData.removeDesktopWidgetInstance(nodeRow.modelData.instanceId);
                                    ToastService.showInfo(I18n.tr("Widget removed"));
                                }
                            },
                            DActionButton {
                                visible: nodeRow.isWidget && root.allowConfigure && root.compact
                                anchors.verticalCenter: parent.verticalCenter
                                iconName: "tune"
                                iconColor: nodeRow.isSelected ? Theme.onSelectedContainer : Theme.onSurfaceVariant
                                tooltipText: I18n.tr("Widget settings")
                                onClicked: {
                                    root.selectItem(nodeRow.modelData.key, nodeRow.modelData.instanceId);
                                    root.configureRequested(nodeRow.modelData.instanceId, nodeRow.modelData.title);
                                }
                            }
                        ]
                    }
                }

                Rectangle {
                    id: emptyDropZone
                    width: parent.width
                    height: Theme.listItemHeight
                    radius: Theme.groupedListOuterRadius
                    visible: root.dragActive && sectionCol.sectionItems.length === 0
                    color: sectionCol.isDropTarget ? Theme.selectedContainer : "transparent"
                    border.width: Theme.outlineWidth
                    border.color: sectionCol.isDropTarget ? Theme.primary : Theme.outline

                    StyledText {
                        anchors.centerIn: parent
                        text: I18n.tr("Drop here")
                        font.pixelSize: Theme.fontSizeSmall
                        color: sectionCol.isDropTarget ? Theme.onSelectedContainer : Theme.surfaceVariantText
                    }
                }

                StyledText {
                    id: emptyLabel
                    visible: !root.dragActive && sectionCol.sectionItems.length === 0
                    width: parent.width
                    y: Theme.spacingXS
                    leftPadding: Theme.spacingS
                    text: I18n.tr("No widgets on this layer", "empty layer placeholder in desktop layer manager")
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.onSurfaceVariant
                }
            }
        }
    }

    SettingsReorderPreview {
        group: layerDragGroup
    }
}
