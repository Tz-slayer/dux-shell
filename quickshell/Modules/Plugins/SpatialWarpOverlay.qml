pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes
import qs.Common
import qs.Services
import "../../Common/SpatialTransform.js" as SpatialTransform

// Photoshop-style 4-corner perspective/distort overlay for desktop widgets that support 2D spatial transform.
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
    readonly property var safeQuad: SpatialTransform.normalizeQuad(quad)

    readonly property var homography: SpatialTransform.forwardHomography(root.safeQuad)

    function projectPt(u, v) {
        const m = root.homography;
        const denom = Math.max(1e-4, m[6] * u + m[7] * v + m[8]);
        return Qt.point(
            ((m[0] * u + m[1] * v + m[2]) / denom) * root.w,
            ((m[3] * u + m[4] * v + m[5]) / denom) * root.h
        );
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

                    if (!SpatialTransform.isConvexPositive(cand))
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
