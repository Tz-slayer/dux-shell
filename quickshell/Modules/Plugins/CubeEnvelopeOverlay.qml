pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes
import qs.Common
import qs.Services
import qs.Widgets
import "../../Common/SpatialFrustum.js" as SpatialFrustum

// Interactive back-face & longitudinal distance overlay for 3D cube-array desktop widgets.
// Moving/resizing the widget frame edits Front; this overlay edits Back position/size and depth distance.
Item {
    id: root

    required property string instanceId
    required property var envelope
    property bool dragging: false
    readonly property bool cornerDragging: dragging
    property var _lastCand: null

    signal envelopeEdited(var nextEnvelope)
    signal envelopeCommitted(var finalEnvelope)
    signal resetRequested

    readonly property real w: Math.max(1, width)
    readonly property real h: Math.max(1, height)

    readonly property var safeEnv: SpatialFrustum.normalizeEnvelope(envelope)
    readonly property int liveCols: SpatialFrustum.computeGridDimensions((safeEnv.edge === "left" || safeEnv.edge === "right") ? root.h : root.w, safeEnv.distance, safeEnv.cellSize).cols
    readonly property int liveRows: SpatialFrustum.computeGridDimensions((safeEnv.edge === "left" || safeEnv.edge === "right") ? root.h : root.w, safeEnv.distance, safeEnv.cellSize).rows

    function _clamp(v, lo, hi) {
        return SpatialFrustum.clamp(v, lo, hi);
    }

    readonly property var frontRect: ({ x: 0, y: 0, w: 1, h: 1 })
    readonly property var backRect: SpatialFrustum.toScreenRect(safeEnv.backX, safeEnv.backY, safeEnv.backW, safeEnv.backH, safeEnv.edge)

    function _pushLive(cand) {
        _lastCand = cand;
        root.envelopeEdited(cand);
        DesktopWidgetRegistry.setLiveGeometryOverride(root.instanceId, {
            spatialCube: cand
        });
    }

    function _commit(cand) {
        const finalEnv = cand || _lastCand || root.safeEnv;
        _lastCand = null;
        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
        root.envelopeCommitted(finalEnv);
    }

    Timer {
        id: wheelCommitTimer
        interval: 220
        repeat: false
        onTriggered: root._commit(null)
    }

    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            const delta = event.angleDelta.y !== 0 ? event.angleDelta.y : event.angleDelta.x;
            if (delta === 0)
                return;
            const step = delta > 0 ? 14 : -14;
            const cand = Object.assign({}, root.safeEnv, {
                distance: Math.round(root._clamp(root.safeEnv.distance + step, 20, 600))
            });
            root._pushLive(cand);
            wheelCommitTimer.restart();
            event.accepted = true;
        }
    }

    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        antialiasing: true

        ShapePath {
            strokeColor: Theme.withAlpha(Theme.primary, 0.55)
            strokeWidth: 1.5
            fillColor: "transparent"
            PathPolyline {
                path: [
                    Qt.point(0, 0),
                    Qt.point(root.w, 0),
                    Qt.point(root.w, root.h),
                    Qt.point(0, root.h),
                    Qt.point(0, 0)
                ]
            }
        }

        ShapePath {
            strokeColor: Theme.withAlpha(Theme.primary, 0.55)
            strokeWidth: 1.25
            strokeStyle: ShapePath.DashLine
            dashPattern: [4, 4]
            fillColor: "transparent"

            PathMove { x: 0; y: 0 }
            PathLine { x: root.backRect.x * root.w; y: root.backRect.y * root.h }
            PathMove { x: root.w; y: 0 }
            PathLine { x: (root.backRect.x + root.backRect.w) * root.w; y: root.backRect.y * root.h }
            PathMove { x: root.w; y: root.h }
            PathLine { x: (root.backRect.x + root.backRect.w) * root.w; y: (root.backRect.y + root.backRect.h) * root.h }
            PathMove { x: 0; y: root.h }
            PathLine { x: root.backRect.x * root.w; y: (root.backRect.y + root.backRect.h) * root.h }
        }
    }

    Rectangle {
        id: backBox
        x: root.backRect.x * root.w
        y: root.backRect.y * root.h
        width: Math.max(16, root.backRect.w * root.w)
        height: Math.max(16, root.backRect.h * root.h)
        color: Theme.withAlpha(Theme.primary, bodyDrag.pressed || bodyDrag.containsMouse ? 0.18 : 0.11)
        border.color: Theme.primary
        border.width: 2
        radius: 2

        MouseArea {
            id: bodyDrag
            anchors.fill: parent
            hoverEnabled: true
            preventStealing: true
            cursorShape: Qt.SizeAllCursor

            property var startBack: null
            property point startPtr

            onPressed: mouse => {
                startBack = Object.assign({}, root.backRect);
                startPtr = mapToItem(root, mouse.x, mouse.y);
                root.dragging = true;
            }

            onPositionChanged: mouse => {
                if (!pressed || !startBack)
                    return;
                const cur = mapToItem(root, mouse.x, mouse.y);
                const dx = (cur.x - startPtr.x) / root.w;
                const dy = (cur.y - startPtr.y) / root.h;
                const nx = root._clamp(startBack.x + dx, -0.35, 1.35 - startBack.w);
                const ny = root._clamp(startBack.y + dy, -0.35, 1.35 - startBack.h);
                const mapped = SpatialFrustum.fromScreenRect(nx, ny, startBack.w, startBack.h, root.safeEnv.edge);
                const cand = Object.assign({}, root.safeEnv, {
                    backX: mapped.cx,
                    backY: mapped.cy,
                    backW: mapped.w,
                    backH: mapped.h
                });
                root._pushLive(cand);
            }

            onReleased: {
                root.dragging = false;
                if (startBack)
                    root._commit(null);
                startBack = null;
            }

            onCanceled: {
                root.dragging = false;
                DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                startBack = null;
            }

            onDoubleClicked: root.resetRequested()
        }

        Repeater {
            model: 4

            delegate: Item {
                id: cornerHandle
                required property int index

                readonly property bool isRight: index === 1 || index === 2
                readonly property bool isBottom: index === 2 || index === 3

                x: (isRight ? backBox.width : 0) - width / 2
                y: (isBottom ? backBox.height : 0) - height / 2
                width: 24
                height: 24

                Rectangle {
                    anchors.centerIn: parent
                    width: 11
                    height: 11
                    rotation: 45
                    radius: 2
                    color: cornerMouse.pressed || cornerMouse.containsMouse ? Theme.primary : Theme.cardSurface
                    border.color: Theme.primary
                    border.width: 2
                }

                MouseArea {
                    id: cornerMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    preventStealing: true
                    cursorShape: (cornerHandle.index === 0 || cornerHandle.index === 2) ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor

                    property var startRect: null

                    onPressed: {
                        startRect = Object.assign({}, root.backRect);
                        root.dragging = true;
                    }

                    onPositionChanged: mouse => {
                        if (!pressed || !startRect)
                            return;
                        const cur = mapToItem(root, mouse.x, mouse.y);
                        const px = root._clamp(cur.x / root.w, -0.25, 1.25);
                        const py = root._clamp(cur.y / root.h, -0.25, 1.25);
                        const minSize = 0.14;

                        let x0 = startRect.x;
                        let y0 = startRect.y;
                        let x1 = startRect.x + startRect.w;
                        let y1 = startRect.y + startRect.h;

                        if (cornerHandle.isRight)
                            x1 = Math.max(x0 + minSize, px);
                        else
                            x0 = Math.min(x1 - minSize, px);

                        if (cornerHandle.isBottom)
                            y1 = Math.max(y0 + minSize, py);
                        else
                            y0 = Math.min(y1 - minSize, py);

                        if (mouse.modifiers & Qt.ShiftModifier) {
                            const aspect = Math.max(0.2, startRect.w / Math.max(0.05, startRect.h));
                            const curW = x1 - x0;
                            const curH = y1 - y0;
                            const fitH = curW / aspect;
                            if (Math.abs(fitH - curH) > 0.002) {
                                if (cornerHandle.isBottom)
                                    y1 = y0 + Math.max(minSize, fitH);
                                else
                                    y0 = y1 - Math.max(minSize, fitH);
                            }
                        }

                        const mapped = SpatialFrustum.fromScreenRect(x0, y0, x1 - x0, y1 - y0, root.safeEnv.edge);
                        const cand = Object.assign({}, root.safeEnv, {
                            backX: mapped.cx,
                            backY: mapped.cy,
                            backW: mapped.w,
                            backH: mapped.h
                        });
                        root._pushLive(cand);
                    }

                    onReleased: {
                        root.dragging = false;
                        if (startRect)
                            root._commit(null);
                        startRect = null;
                    }

                    onCanceled: {
                        root.dragging = false;
                        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                        startRect = null;
                    }

                    onDoubleClicked: root.resetRequested()
                }
            }
        }
    }

    Rectangle {
        id: depthHud
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.spacingXS
        width: hudRow.implicitWidth + Theme.spacingM * 2
        height: Math.max(24, hudRow.implicitHeight + Theme.spacingXXS * 2)
        radius: Theme.fullRadius(width, height)
        color: Theme.withAlpha(Theme.hostSurface, 0.90)
        border.color: Theme.withAlpha(Theme.primary, 0.45)
        border.width: 1

        Row {
            id: hudRow
            anchors.centerIn: parent
            spacing: Theme.spacingS

            StyledText {
                anchors.verticalCenter: parent.verticalCenter
                text: I18n.tr("%1×%2 · Back %3%×%4% · Dist %5px")
                    .arg(root.liveCols)
                    .arg(root.liveRows)
                    .arg(Math.round(root.safeEnv.backW))
                    .arg(Math.round(root.safeEnv.backH))
                    .arg(Math.round(root.safeEnv.distance))
                color: Theme.surfaceText
                font.pixelSize: Theme.fontSizeSmall
            }

            Rectangle {
                id: distTrack
                anchors.verticalCenter: parent.verticalCenter
                width: 84
                height: 6
                radius: 3
                color: Theme.withAlpha(Theme.surfaceVariantText, 0.30)

                readonly property real fracVal: root._clamp((root.safeEnv.distance - 20) / 580, 0, 1)

                Rectangle {
                    width: Math.max(0, Math.min(parent.width, distTrack.fracVal * parent.width))
                    height: parent.height
                    radius: parent.radius
                    color: Theme.primary
                }

                Rectangle {
                    x: Math.max(0, Math.min(parent.width - width, distTrack.fracVal * parent.width - width / 2))
                    anchors.verticalCenter: parent.verticalCenter
                    width: 12
                    height: 12
                    radius: 6
                    color: Theme.primary
                }

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -6
                    preventStealing: true
                    cursorShape: Qt.PointingHandCursor

                    function applyDist(mouseX) {
                        const frac = root._clamp(mouseX / Math.max(1, distTrack.width), 0, 1);
                        const cand = Object.assign({}, root.safeEnv, {
                            distance: Math.round(20 + frac * 580)
                        });
                        root._pushLive(cand);
                    }

                    onPressed: mouse => {
                        root.dragging = true;
                        applyDist(mouse.x - 6);
                    }
                    onPositionChanged: mouse => {
                        if (pressed)
                            applyDist(mouse.x - 6);
                    }
                    onReleased: {
                        root.dragging = false;
                        root._commit(null);
                    }
                    onCanceled: {
                        root.dragging = false;
                        DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                    }
                }
            }
        }
    }
}
