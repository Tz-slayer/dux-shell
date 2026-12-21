import QtQuick
import QtQuick.Shapes
import qs.Common
import qs.Services
import qs.Widgets

Item {
    id: root
    required property var instanceData
    required property var screen
    required property var hostLayer
    property var lockHost: null
    property bool editMode: false
    property string neighborRole: ""
    property real selectionFrameGap: 0

    readonly property string instanceId: instanceData?.id ?? ""
    readonly property string widgetType: instanceData?.widgetType ?? ""
    readonly property bool lockScreen: hostLayer.lockScreen
    readonly property bool liveHosted: hostLayer.liveDesktopMode === true
    readonly property var liveMetrics: liveHosted ? DesktopWidgetRegistry.liveMetricsFor(hostLayer.screenName, instanceId) : null
    readonly property var widgetDef: liveHosted ? DesktopWidgetRegistry.getWidget(widgetType) : null
    readonly property bool removable: widgetType !== "lockAuth" && widgetType !== "greeterSession"
    readonly property bool selected: hostLayer.selectedInstanceId === instanceId
    readonly property bool interacting: editChrome.item?.interacting ?? false
    readonly property var contrastColors: content.item?.contrastColors ?? []
    readonly property real bottomOverflow: content.item?.bottomOverflow ?? 0
    readonly property bool hasSavedPosition: widgetGeometry.hasSavedPosition
    readonly property bool automaticPlacement: lockScreen && widgetType === "desktopClock" && (instanceData?.config?.autoPosition ?? true)
    readonly property bool dragging: editChrome.item?.dragging ?? false
    readonly property real chromeOutset: editChrome.item?.chromeOutset ?? 0
    readonly property bool supportsSpatialQuad: root.liveHosted ? (root.liveMetrics?.supportsSpatialQuad ?? false) : content.contentSupportsSpatialQuad
    readonly property string spatialEditMode: root.liveHosted ? (root.liveMetrics?.spatialEditMode ?? "quad") : content.contentSpatialEditMode
    property bool spatialEditActive: false
    property var _activeSpatialQuad: [0, 0, 1, 0, 1, 1, 0, 1]
    property var _activeCubeEnvelope: ({ edge: "bottom", cellSize: 56, cols: 8, rows: 3, backX: 0, backY: -10, backW: 84, backH: 84, distance: 168 })
    readonly property var stock: hostLayer.stockRect(widgetType, root)
    // Stock-placed lock widgets grow around their stock anchor; everything else keeps its top-left corner.
    readonly property bool keepsCornerOnResize: !lockScreen || hasSavedPosition
    property bool snappedCenterX: false
    property bool snappedCenterY: false

    signal removeRequested
    signal optionsRequested

    readonly property bool loaded: liveHosted ? (liveMetrics !== null) : (content.item !== null)
    onLoadedChanged: {
        if (loaded)
            Qt.callLater(() => hostLayer.placeIfPending(root));
    }

    x: widgetGeometry.widgetX
    y: widgetGeometry.widgetY
    width: widgetGeometry.widgetWidth
    height: widgetGeometry.widgetHeight
    activeFocusOnTab: editMode
    Accessible.name: instanceData?.name || I18n.tr("Widget", "fallback accessible name for an unnamed plugin widget")
    Accessible.role: Accessible.Button
    onSelectedChanged: {
        if (!selected)
            spatialEditActive = false;
    }
    onEditModeChanged: {
        if (!editMode)
            spatialEditActive = false;
    }
    onActiveFocusChanged: {
        if (editMode && activeFocus)
            hostLayer.selectedInstanceId = instanceId;
    }

    function _defaultQuad() {
        return [0, 0, 1, 0, 1, 1, 0, 1];
    }

    function _defaultCubeEnvelope() {
        return { edge: "bottom", cellSize: 56, cols: 8, rows: 3, backX: 0, backY: -10, backW: 84, backH: 84, distance: 168 };
    }

    function _syncInitialSpatial() {
        if (root.spatialEditMode === "cube") {
            const preview = root.liveHosted ? root.liveMetrics?.spatialCubePreview : content.contentSpatialCubePreview;
            if (preview && typeof preview === "object") {
                _activeCubeEnvelope = Object.assign(_defaultCubeEnvelope(), preview);
            } else {
                const cfg = instanceData?.config ?? {};
                _activeCubeEnvelope = {
                    edge: String(cfg.edge ?? "bottom"),
                    cellSize: Number(cfg.cubeCellSize ?? 56),
                    cols: 8,
                    rows: 3,
                    backX: Number(cfg.cubeBackX ?? 0),
                    backY: Number(cfg.cubeBackY ?? -10),
                    backW: Number(cfg.cubeBackW ?? 84),
                    backH: Number(cfg.cubeBackH ?? 84),
                    distance: Number(cfg.cubeDistance ?? 168)
                };
            }
            return;
        }
        _syncInitialSpatialQuad();
    }

    function _syncInitialSpatialQuad() {
        const preview = root.liveHosted ? root.liveMetrics?.spatialQuadPreview : content.contentSpatialQuadPreview;
        const src = Array.isArray(preview) && preview.length === 8
            ? preview
            : (Array.isArray(instanceData?.config?.spatialQuad) && instanceData.config.spatialQuad.length === 8
                ? instanceData.config.spatialQuad
                : _defaultQuad());
        _activeSpatialQuad = src.map(v => Math.max(0, Math.min(1, Number(v) || 0)));
    }

    function _resetCubeEnvelope() {
        const def = _defaultCubeEnvelope();
        def.edge = String(_activeCubeEnvelope?.edge ?? "bottom");
        def.cellSize = Number(_activeCubeEnvelope?.cellSize ?? 56);
        _activeCubeEnvelope = def;
        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
        SettingsData.updateDesktopWidgetInstanceConfig(root.instanceId, {
            spatialEnabled: false,
            cubeBackX: 0,
            cubeBackY: -10,
            cubeBackW: 84,
            cubeBackH: 84,
            cubeDistance: 168
        });
    }

    function _resetSpatialQuad() {
        if (root.spatialEditMode === "cube") {
            _resetCubeEnvelope();
            return;
        }
        const def = _defaultQuad();
        _activeSpatialQuad = def;
        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
        SettingsData.updateDesktopWidgetInstanceConfig(root.instanceId, {
            spatialEnabled: true,
            spatialMode: "quad",
            spatialQuad: def
        });
    }
    Keys.onReturnPressed: {
        if (editMode)
            optionsRequested();
    }
    Keys.onSpacePressed: {
        if (editMode)
            optionsRequested();
    }

    function guideFor(value, guides) {
        const threshold = widgetGeometry.gridEnabled ? widgetGeometry.gridSize : Theme.spacingXL;
        let best;
        let bestDistance = threshold;
        for (const guide of guides) {
            const distance = Math.abs(value - guide);
            if (distance > bestDistance)
                continue;
            best = guide;
            bestDistance = distance;
        }
        return best;
    }

    function guidedPosition(startX, startY, dx, dy) {
        const rawX = Math.max(0, Math.min(startX + dx, widgetGeometry.screenWidth - width));
        const rawY = Math.max(0, Math.min(startY + dy, widgetGeometry.screenHeight - height));
        const snapped = widgetGeometry.dragMoveTo(startX, startY, dx, dy);
        const centerX = (hostLayer.width - width) / 2;
        const centerY = (hostLayer.height - height) / 2;
        const guidesX = [centerX, 0, hostLayer.width - width];
        const guidesY = [centerY, 0, hostLayer.height - height];
        if (stock) {
            guidesX.push(stock.x);
            guidesY.push(stock.y);
        }
        const guideX = guideFor(rawX, guidesX);
        const guideY = guideFor(rawY, guidesY);
        snappedCenterX = guideX === centerX;
        snappedCenterY = guideY === centerY;
        return Qt.point(guideX ?? snapped.x, guideY ?? snapped.y);
    }

    function pinPosition() {
        widgetGeometry.savePosition(widgetGeometry.widgetX, widgetGeometry.widgetY);
        SettingsData.updateDesktopWidgetInstanceConfig(instanceId, {
            autoPosition: false
        });
    }

    function commitPosition(finalX, finalY) {
        if (stock && finalX === stock.x && finalY === stock.y) {
            SessionData.resetDesktopWidgetInstanceGeometry(instanceId, ["x", "y"]);
            return;
        }
        widgetGeometry.savePosition(finalX, finalY);
        if (lockScreen && widgetType === "desktopClock" && (instanceData?.config?.autoPosition ?? true))
            SettingsData.updateDesktopWidgetInstanceConfig(instanceId, {
                autoPosition: false
            });
    }

    DesktopWidgetGeometry {
        id: widgetGeometry
        instanceId: root.instanceId
        instanceData: root.instanceData
        screen: root.screen
        lockScreen: root.lockScreen
        ignoreSavedPosition: root.automaticPlacement
        minWidth: root.liveHosted ? (root.liveMetrics?.minWidth ?? 100) : content.contentMinWidth
        minHeight: root.liveHosted ? (root.liveMetrics?.minHeight ?? 100) : content.contentMinHeight
        forceSquare: root.liveHosted ? (root.liveMetrics?.forceSquare ?? false) : content.contentForceSquare
        aspectRatio: root.liveHosted ? (root.liveMetrics?.aspectRatio ?? 0) : content.contentAspectRatio
        defaultWidth: root.liveHosted ? (root.liveMetrics?.defaultWidth ?? root.widgetDef?.defaultSize?.width ?? 280) : content.contentDefaultWidth
        defaultHeight: root.liveHosted ? (root.liveMetrics?.defaultHeight ?? root.widgetDef?.defaultSize?.height ?? 180) : content.contentDefaultHeight
        defaultX: root.stock ? root.stock.x : screenWidth / 2 - savedWidth / 2
        defaultY: root.stock ? root.stock.y : screenHeight / 2 - savedHeight / 2
    }

    DesktopWidgetContent {
        id: content
        anchors.fill: parent
        active: root.visible && !root.liveHosted
        focus: root.widgetType === "lockAuth"
        pluginId: root.widgetType
        instanceId: root.instanceId
        instanceData: root.instanceData
        screen: root.screen
        geometry: widgetGeometry
        lockScreen: root.lockScreen
        lockHost: root.lockHost
        editMode: root.editMode
        persistDefaults: false
    }

    Loader {
        id: editChrome
        anchors.fill: parent
        active: root.editMode

        sourceComponent: Item {
            readonly property bool interacting: dragArea.pressed || chrome.resizing || (spatialWarpLoader.item?.cornerDragging ?? false)
            readonly property bool dragging: dragArea.pressed
            readonly property real chromeOutset: chrome.contentInset + Math.max(0, root.selectionFrameGap)

            TapHandler {
                acceptedButtons: Qt.RightButton
                gesturePolicy: TapHandler.WithinBounds
                onTapped: {
                    root.forceActiveFocus();
                    root.optionsRequested();
                }
            }

            Rectangle {
                anchors.fill: parent
                radius: Theme.cornerRadius
                color: "transparent"
                border.width: Theme.outlineWidth
                border.color: dragArea.containsMouse ? Theme.withAlpha(Theme.primary, 0.7) : Theme.withAlpha(Theme.outline, 0.35)
                visible: root.liveHosted && !root.selected && root.neighborRole === ""
            }

            Loader {
                id: neighborOutline
                anchors.fill: parent
                active: root.editMode && !root.selected && root.neighborRole !== ""

                sourceComponent: Shape {
                    id: neighborShape
                    preferredRendererType: Shape.CurveRenderer

                    ShapePath {
                        strokeColor: {
                            const base = root.neighborRole === "above" ? Theme.info : Theme.warning;
                            return dragArea.containsMouse ? base : Theme.withAlpha(base, 0.85);
                        }
                        strokeWidth: Theme.outlineWidthFocused
                        strokeStyle: ShapePath.DashLine
                        dashPattern: [6, 4]
                        fillColor: "transparent"

                        PathRectangle {
                            x: Theme.outlineWidthFocused / 2
                            y: Theme.outlineWidthFocused / 2
                            width: Math.max(0, neighborShape.width - Theme.outlineWidthFocused)
                            height: Math.max(0, neighborShape.height - Theme.outlineWidthFocused)
                            radius: Math.max(0, Theme.cornerRadius - Theme.outlineWidthFocused / 2)
                        }
                    }
                }
            }

            MouseArea {
                id: dragArea
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                hoverEnabled: true
                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor

                property point startPos
                property real startX
                property real startY
                property bool moved: false

                onPressed: mouse => {
                    root.hostLayer.selectedInstanceId = root.instanceId;
                    root.forceActiveFocus();
                    moved = false;
                    startPos = mapToItem(root.parent, mouse.x, mouse.y);
                    startX = widgetGeometry.widgetX;
                    startY = widgetGeometry.widgetY;
                    widgetGeometry.dragOverrideX = startX;
                    widgetGeometry.dragOverrideY = startY;
                }

                onPositionChanged: mouse => {
                    if (!pressed)
                        return;
                    const current = mapToItem(root.parent, mouse.x, mouse.y);
                    if (!moved && Math.hypot(current.x - startPos.x, current.y - startPos.y) < Qt.styleHints.startDragDistance)
                        return;
                    moved = true;
                    const next = root.guidedPosition(startX, startY, current.x - startPos.x, current.y - startPos.y);
                    widgetGeometry.dragOverrideX = next.x;
                    widgetGeometry.dragOverrideY = next.y;
                    if (root.liveHosted)
                        DesktopWidgetRegistry.setLiveGeometryOverride(root.instanceId, {
                            x: next.x,
                            y: next.y
                        });
                }

                onReleased: {
                    const finalX = widgetGeometry.dragOverrideX;
                    const finalY = widgetGeometry.dragOverrideY;
                    if (moved)
                        root.commitPosition(finalX, finalY);
                    widgetGeometry.clearDragOverrides();
                    if (root.liveHosted)
                        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                    root.snappedCenterX = false;
                    root.snappedCenterY = false;
                }

                onCanceled: {
                    widgetGeometry.clearDragOverrides();
                    if (root.liveHosted)
                        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                    root.snappedCenterX = false;
                    root.snappedCenterY = false;
                }
            }

            DGridEditChrome {
                id: chrome
                property real startWidth
                property real startHeight
                property point startPos

                z: 3
                anchors.fill: parent
                anchors.margins: -parent.chromeOutset
                visible: root.selected
                cornerRadius: Theme.cornerRadius
                iconSize: Theme.iconSize
                dragging: dragArea.pressed
                removable: root.removable
                hasOptions: true
                cornerResize: !root.spatialEditActive && (root.liveHosted ? (root.liveMetrics?.resizable ?? true) : content.contentResizable)
                hasSpatial: root.supportsSpatialQuad
                spatialActive: root.spatialEditActive
                sizeText: Math.round(root.width) + "×" + Math.round(root.height)
                snapped: widgetGeometry.squareSnapped
                onRemoveRequested: root.removeRequested()
                onOptionsRequested: root.optionsRequested()
                onSpatialToggled: {
                    if (!root.spatialEditActive)
                        root._syncInitialSpatial();
                    root.spatialEditActive = !root.spatialEditActive;
                }
                onSpatialResetRequested: root._resetSpatialQuad()
                // The chrome moves with the widget, so pointer deltas are taken in the layer's frame.
                onResizeStarted: (px, py) => {
                    startPos = chrome.mapToItem(root.hostLayer, px, py);
                    startWidth = widgetGeometry.widgetWidth;
                    startHeight = widgetGeometry.widgetHeight;
                    widgetGeometry.dragOverrideW = startWidth;
                    widgetGeometry.dragOverrideH = startHeight;
                    if (root.keepsCornerOnResize) {
                        widgetGeometry.dragOverrideX = widgetGeometry.widgetX;
                        widgetGeometry.dragOverrideY = widgetGeometry.widgetY;
                    }
                    resizing = true;
                }
                onResizeMoved: (px, py, modifiers) => {
                    const current = chrome.mapToItem(root.hostLayer, px, py);
                    const next = widgetGeometry.dragResizeTo(startWidth, startHeight, current.x - startPos.x, current.y - startPos.y, !!(modifiers & Qt.ShiftModifier));
                    widgetGeometry.dragOverrideW = next.width;
                    widgetGeometry.dragOverrideH = next.height;
                    if (root.liveHosted)
                        DesktopWidgetRegistry.setLiveGeometryOverride(root.instanceId, {
                            x: widgetGeometry.widgetX,
                            y: widgetGeometry.widgetY,
                            w: next.width,
                            h: next.height
                        });
                }
                onResizeEnded: {
                    widgetGeometry.saveSize(widgetGeometry.dragOverrideW, widgetGeometry.dragOverrideH);
                    if (root.automaticPlacement)
                        root.pinPosition();
                    else if (root.keepsCornerOnResize)
                        widgetGeometry.savePosition(widgetGeometry.widgetX, widgetGeometry.widgetY);
                    resizing = false;
                    if (root.liveHosted)
                        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                    widgetGeometry.clearDragOverrides();
                }
                onResizeCanceled: {
                    resizing = false;
                    widgetGeometry.clearDragOverrides();
                    if (root.liveHosted)
                        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                }
            }

            Loader {
                id: spatialWarpLoader
                anchors.fill: parent
                active: root.selected && root.editMode && root.spatialEditActive && root.supportsSpatialQuad
                z: 2

                sourceComponent: root.spatialEditMode === "cube" ? cubeEnvelopeComponent : spatialWarpComponent
            }

            Component {
                id: spatialWarpComponent

                SpatialWarpOverlay {
                    anchors.fill: parent
                    instanceId: root.instanceId
                    quad: root._activeSpatialQuad
                    onQuadEdited: next => root._activeSpatialQuad = next
                    onQuadCommitted: committed => {
                        SettingsData.updateDesktopWidgetInstanceConfig(root.instanceId, {
                            spatialEnabled: true,
                            spatialMode: "quad",
                            spatialQuad: committed
                        });
                    }
                    onResetRequested: root._resetSpatialQuad()
                }
            }

            Component {
                id: cubeEnvelopeComponent

                CubeEnvelopeOverlay {
                    anchors.fill: parent
                    instanceId: root.instanceId
                    envelope: root._activeCubeEnvelope
                    onEnvelopeEdited: next => root._activeCubeEnvelope = next
                    onEnvelopeCommitted: committed => {
                        SettingsData.updateDesktopWidgetInstanceConfig(root.instanceId, {
                            spatialEnabled: true,
                            cubeBackX: committed.backX,
                            cubeBackY: committed.backY,
                            cubeBackW: committed.backW,
                            cubeBackH: committed.backH,
                            cubeDistance: committed.distance
                        });
                    }
                    onResetRequested: root._resetCubeEnvelope()
                }
            }
        }
    }
}
