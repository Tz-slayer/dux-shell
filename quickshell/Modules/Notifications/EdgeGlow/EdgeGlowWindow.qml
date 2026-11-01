pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Quickshell.Wayland
import Quickshell.Services.Notifications
import qs.Common
import qs.Modules.Notifications
import qs.Services
import "../../../Common/EdgeGlowPolicy.js" as EdgeGlowPolicy

// One physical screen edge's notification light: nested layers of soft rim
// light breathing in from the edge. Unmapped between bursts, so an idle desktop
// pays nothing for it.
PanelWindow {
    id: root

    required property var targetScreen
    required property bool nearLeft

    // breath is the single animated value: brightness and reach move together,
    // which is what separates a breathing light from a blinking bar.
    property real breath: 0
    property real burstAlpha: 0
    property int pulses: 1
    property int inhaleMs: 0
    property int holdMs: 0
    property int exhaleMs: 0
    property real lastFiredMs: 0
    property bool critical: false

    readonly property color glowColor: critical ? Theme.error : Theme.primary
    readonly property real screenWidth: targetScreen?.width ?? 0
    readonly property real screenHeight: targetScreen?.height ?? 0
    readonly property int layerCount: NotificationMetrics.edgeGlowLayerAlpha.length
    // The rim is brightest alongside the island, then decays down the edge.
    readonly property real originY: root.screenHeight * NotificationMetrics.edgeGlowOriginRatio
    readonly property real swell: NotificationMetrics.edgeGlowSwell

    function fire(wrapper) {
        const now = Date.now();
        if (!EdgeGlowPolicy.canFire({
            "focusedScreen": NotificationService.isFocusedScreen(root.targetScreen),
            "nowMs": now,
            "lastFiredMs": root.lastFiredMs,
            "minIntervalMs": NotificationMetrics.edgeGlowMinIntervalMs
        }))
            return;

        const burst = EdgeGlowPolicy.plan({
            "intensity": SettingsData.notificationEdgeGlowIntensity,
            "animated": NotificationMetrics.animationsEnabled,
            "critical": !!wrapper && wrapper.urgency === NotificationUrgency.Critical,
            "maxPulses": NotificationMetrics.edgeGlowMaxPulses,
            "inhaleMs": NotificationMetrics.edgeGlowInhaleMs,
            "holdMs": NotificationMetrics.edgeGlowHoldMs,
            "exhaleMs": NotificationMetrics.edgeGlowExhaleMs,
            "staticMs": NotificationMetrics.edgeGlowStaticMs
        });

        root.critical = !!wrapper && wrapper.urgency === NotificationUrgency.Critical;
        root.burstAlpha = burst.alpha;
        root.pulses = burst.pulses;
        root.inhaleMs = burst.inhaleMs;
        root.holdMs = burst.holdMs;
        root.exhaleMs = burst.exhaleMs;
        root.lastFiredMs = now;
        burstAnim.restart();
    }

    screen: targetScreen
    color: "transparent"
    visible: root.breath > 0
    WlrLayershell.namespace: "dms:notification-edge-glow"
    WlrLayershell.layer: WlrLayer.Overlay
    WlrLayershell.exclusiveZone: -1
    WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

    anchors {
        top: true
        bottom: true
        left: root.nearLeft
        right: !root.nearLeft
    }

    // An empty input region: light must never take a pointer off a window.
    mask: Region {}

    implicitWidth: root.screenWidth * NotificationMetrics.edgeGlowSpreadRatio
    implicitHeight: root.screenHeight

    Connections {
        target: SettingsData.notificationEdgeGlowEnabled ? NotificationService : null
        function onNotificationPresented(wrapper) {
            root.fire(wrapper);
        }
    }

    SequentialAnimation {
        id: burstAnim

        running: false
        loops: root.pulses

        // Sine both ways: an ease-in-out curve on the way in and a longer,
        // softer release on the way out reads as a breath, not a flash.
        NumberAnimation {
            target: root
            property: "breath"
            to: 1
            duration: root.inhaleMs
            easing.type: Easing.InOutSine
        }
        PauseAnimation {
            duration: root.holdMs
        }
        NumberAnimation {
            target: root
            property: "breath"
            to: 0
            duration: root.exhaleMs
            easing.type: Easing.InOutSine
        }
    }

    Item {
        anchors.fill: parent
        // Intensity scales the whole stack, so the layer colours stay static.
        opacity: root.breath * root.burstAlpha

        // Nested rectangles: each one narrower inward and shorter along the
        // edge, each one brighter. The stack approximates a two-axis falloff
        // that a single gradient cannot express, without a blur or shader pass.
        Repeater {
            model: root.layerCount

            delegate: Rectangle {
                id: rim

                required property int index

                readonly property real widthFraction: NotificationMetrics.edgeGlowLayerWidth[index]
                readonly property real heightFraction: NotificationMetrics.edgeGlowLayerHeight[index]
                readonly property real alpha: NotificationMetrics.edgeGlowLayerAlpha[index]

                // Light spills further inward as it peaks.
                width: root.screenWidth * NotificationMetrics.edgeGlowSpreadRatio * rim.widthFraction * (1 - root.swell + root.swell * root.breath)
                height: root.screenHeight * rim.heightFraction * (1 - root.swell + root.swell * root.breath)
                x: root.nearLeft ? 0 : root.width - width
                y: Math.max(0, Math.min(root.height - height, root.originY - height / 2))

                readonly property color innerColor: Theme.withAlpha(root.glowColor, rim.alpha * 0.3)
                readonly property color edgeColor: Theme.withAlpha(root.glowColor, rim.alpha)

                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    // Stops sit at 0 / 0.5 / 1 so both edges mirror exactly.
                    GradientStop {
                        position: 0.0
                        color: root.nearLeft ? rim.edgeColor : "transparent"
                    }
                    GradientStop {
                        position: 0.5
                        color: rim.innerColor
                    }
                    GradientStop {
                        position: 1.0
                        color: root.nearLeft ? "transparent" : rim.edgeColor
                    }
                }
            }
        }
    }
}
