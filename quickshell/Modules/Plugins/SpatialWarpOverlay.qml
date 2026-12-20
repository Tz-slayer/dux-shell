pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes
import qs.Common
import qs.Services

// Photoshop-style 4-corner perspective/distort overlay for desktop widgets that opt in via supportsSpatialQuad.
Item {
    id: root

    required property string instanceId
    required property var quad
    property bool cornerDragging: false

    signal quadEdited(var nextQuad)
    signal quadCommitted(var finalQuad)
    signal resetRequested

    readonly property real w: Math.max(1, width)
    readonly property real h: Math.max(1, height)
    readonly property var safeQuad: (Array.isArray(quad) && quad.length === 8) ? quad : [0, 0, 1, 0, 1, 1, 0, 1]

    readonly property var homography: {
        const q = root.safeQuad;
        const x0 = q[0], y0 = q[1], x1 = q[2], y1 = q[3], x2 = q[4], y2 = q[5], x3 = q[6], y3 = q[7];
        const dx1 = x1 - x2, dx2 = x3 - x2, dx3 = x0 - x1 + x2 - x3;
        const dy1 = y1 - y2, dy2 = y3 - y2, dy3 = y0 - y1 + y2 - y3;
        const det = dx1 * dy2 - dx2 * dy1;
        if (Math.abs(det) <= 1e-6)
            return [1, 0, 0, 0, 1, 0, 0, 0, 1];
        const g = (dx3 * dy2 - dx2 * dy3) / det;
        const hc = (dx1 * dy3 - dx3 * dy1) / det;
        return [
            x1 - x0 + g * x1, x3 - x0 + hc * x3, x0,
            y1 - y0 + g * y1, y3 - y0 + hc * y3, y0,
            g, hc, 1
        ];
    }

    function projectPt(u, v) {
        const m = root.homography;
        const denom = Math.max(1e-4, m[6] * u + m[7] * v + m[8]);
        return Qt.point(
            ((m[0] * u + m[1] * v + m[2]) / denom) * root.w,
            ((m[3] * u + m[4] * v + m[5]) / denom) * root.h
        );
    }

    function _quadArea(q) {
        let area = 0;
        for (let i = 0; i < 4; ++i) {
            const j = (i + 1) % 4;
            area += q[i * 2] * q[j * 2 + 1] - q[j * 2] * q[i * 2 + 1];
        }
        return area * 0.5;
    }

    function _isConvexPositive(q) {
        for (let i = 0; i < 4; ++i) {
            const ax = q[i * 2], ay = q[i * 2 + 1];
            const bx = q[((i + 1) % 4) * 2], by = q[((i + 1) % 4) * 2 + 1];
            const cx = q[((i + 2) % 4) * 2], cy = q[((i + 2) % 4) * 2 + 1];
            if ((bx - ax) * (cy - by) - (by - ay) * (cx - bx) <= 0.008)
                return false;
        }
        return _quadArea(q) >= 0.03;
    }

    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        antialiasing: true

        ShapePath {
            strokeColor: Theme.primary
            strokeWidth: 2
            fillColor: Theme.withAlpha(Theme.primary, 0.06)
            PathPolyline {
                path: [
                    Qt.point(root.safeQuad[0] * root.w, root.safeQuad[1] * root.h),
                    Qt.point(root.safeQuad[2] * root.w, root.safeQuad[3] * root.h),
                    Qt.point(root.safeQuad[4] * root.w, root.safeQuad[5] * root.h),
                    Qt.point(root.safeQuad[6] * root.w, root.safeQuad[7] * root.h),
                    Qt.point(root.safeQuad[0] * root.w, root.safeQuad[1] * root.h)
                ]
            }
        }

        ShapePath {
            strokeColor: Theme.withAlpha(Theme.primary, 0.45)
            strokeWidth: 1
            strokeStyle: ShapePath.DashLine
            dashPattern: [4, 4]
            fillColor: "transparent"
            PathMove {
                readonly property point p: root.projectPt(0, 1 / 3)
                x: p.x; y: p.y
            }
            PathLine {
                readonly property point p: root.projectPt(1, 1 / 3)
                x: p.x; y: p.y
            }
            PathMove {
                readonly property point p: root.projectPt(0, 2 / 3)
                x: p.x; y: p.y
            }
            PathLine {
                readonly property point p: root.projectPt(1, 2 / 3)
                x: p.x; y: p.y
            }
            PathMove {
                readonly property point p: root.projectPt(1 / 3, 0)
                x: p.x; y: p.y
            }
            PathLine {
                readonly property point p: root.projectPt(1 / 3, 1)
                x: p.x; y: p.y
            }
            PathMove {
                readonly property point p: root.projectPt(2 / 3, 0)
                x: p.x; y: p.y
            }
            PathLine {
                readonly property point p: root.projectPt(2 / 3, 1)
                x: p.x; y: p.y
            }
        }
    }

    Repeater {
        model: 4

        delegate: Item {
            id: handlePin
            required property int index

            readonly property real normX: root.safeQuad[index * 2]
            readonly property real normY: root.safeQuad[index * 2 + 1]

            x: normX * root.w - width / 2
            y: normY * root.h - height / 2
            width: 26
            height: 26

            Rectangle {
                anchors.centerIn: parent
                width: 12
                height: 12
                rotation: 45
                radius: 2
                color: pinMouse.pressed || pinMouse.containsMouse ? Theme.primary : Theme.cardSurface
                border.color: Theme.primary
                border.width: 2
            }

            MouseArea {
                id: pinMouse
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: Qt.CrossCursor

                property var startQuad: null
                property point startPtr

                onPressed: mouse => {
                    startQuad = root.safeQuad.slice();
                    startPtr = mapToItem(root, mouse.x, mouse.y);
                    root.cornerDragging = true;
                }

                onPositionChanged: mouse => {
                    if (!pressed || !startQuad)
                        return;
                    const cur = mapToItem(root, mouse.x, mouse.y);
                    const nx = Math.max(0, Math.min(1, cur.x / root.w));
                    const ny = Math.max(0, Math.min(1, cur.y / root.h));
                    const cand = startQuad.slice();
                    const idx = handlePin.index;
                    cand[idx * 2] = nx;
                    cand[idx * 2 + 1] = ny;

                    if (mouse.modifiers & Qt.ShiftModifier) {
                        const dx = cur.x - startPtr.x;
                        const dy = cur.y - startPtr.y;
                        if (Math.abs(dx) >= Math.abs(dy)) {
                            const hPair = idx === 0 ? 1 : idx === 1 ? 0 : idx === 2 ? 3 : 2;
                            cand[hPair * 2] = Math.max(0, Math.min(1, 1.0 - nx));
                            cand[hPair * 2 + 1] = ny;
                        } else {
                            const vPair = idx === 0 ? 3 : idx === 3 ? 0 : idx === 1 ? 2 : 1;
                            cand[vPair * 2] = nx;
                            cand[vPair * 2 + 1] = Math.max(0, Math.min(1, 1.0 - ny));
                        }
                    }

                    if (!root._isConvexPositive(cand))
                        return;

                    root.quadEdited(cand);
                    DesktopWidgetRegistry.setLiveGeometryOverride(root.instanceId, {
                        spatialQuad: cand
                    });
                }

                onReleased: {
                    root.cornerDragging = false;
                    const committed = root.safeQuad.slice();
                    DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                    root.quadCommitted(committed);
                }

                onCanceled: {
                    root.cornerDragging = false;
                    DesktopWidgetRegistry.clearLiveGeometryOverride(root.instanceId);
                    if (startQuad)
                        root.quadEdited(startQuad);
                }

                onDoubleClicked: root.resetRequested()
            }
        }
    }
}
