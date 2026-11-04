pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Quickshell.Wayland
import Quickshell.Services.Notifications
import qs.Common
import qs.Modules.Notifications
import qs.Services
import "../../../Common/EdgeGlowPolicy.js" as EdgeGlowPolicy

// One physical screen side edge's notification light. The selected style is a
// self-contained fragment shader (look constants baked in); this window only
// feeds the shared uniform block and swaps the shader per style. Unmapped
// between bursts, so an idle desktop pays nothing for it.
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

    // Per-burst geometry and tint inputs; the shader owns the look.
    property real originY: 0
    property real sigmaAlongPx: NotificationMetrics.edgeGlowSigmaMinPx
    property real time: 0

    readonly property color glowColor: critical ? Theme.error : Theme.primary
    readonly property real screenWidth: targetScreen?.width ?? 0
    readonly property real screenHeight: targetScreen?.height ?? 0
    readonly property var style: EdgeGlowPolicy.style(SettingsData.notificationEdgeGlowStyle)
    // Reduced motion degrades every style to the gentle static shimmer breath:
    // a frozen comet or parked particles would just look broken.
    readonly property var effectiveStyle: NotificationMetrics.animationsEnabled ? root.style : EdgeGlowPolicy.style("shimmer")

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
            "staticMs": NotificationMetrics.edgeGlowStaticMs,
            "inhaleMul": root.style.inhaleMul,
            "holdMul": root.style.holdMul,
            "exhaleMul": root.style.exhaleMul
        });
        const edge = EdgeGlowPolicy.edgePlan({
            "island": NotificationService.popupIslandAnchors[root.targetScreen?.name || ""],
            "screenH": root.screenHeight,
            "sigmaMinPx": NotificationMetrics.edgeGlowSigmaMinPx,
            "sigmaIslandMul": NotificationMetrics.edgeGlowSigmaIslandMul,
            "sigmaScreenCap": NotificationMetrics.edgeGlowSigmaScreenCap
        });

        root.critical = !!wrapper && wrapper.urgency === NotificationUrgency.Critical;
        root.burstAlpha = burst.alpha;
        root.pulses = burst.pulses;
        root.inhaleMs = burst.inhaleMs;
        root.holdMs = burst.holdMs;
        root.exhaleMs = burst.exhaleMs;
        root.originY = edge.originY;
        root.sigmaAlongPx = edge.sigmaAlongPx;
        root.lastFiredMs = now;
        root.time = 0;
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

    // Style motion (comet travel, particle drift, flicker) only runs while a
    // breath is visible; resetting time at fire keeps wave arguments small.
    Timer {
        interval: 33
        repeat: true
        running: root.breath > 0 && root.effectiveStyle.needsTime
        onTriggered: root.time += 0.033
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

    ShaderEffect {
        anchors.fill: parent
        blending: true
        fragmentShader: Qt.resolvedUrl("../../../Shaders/qsb/" + root.effectiveStyle.file)

        property real widthPx: width
        property real heightPx: height
        property real edgeLeft: root.nearLeft ? 1.0 : 0.0
        property real originY: root.originY
        property real sigmaAlongPx: root.sigmaAlongPx
        property real breath: root.breath
        property real intensity: root.burstAlpha
        property real time: root.time
        property vector4d tint: Qt.vector4d(root.glowColor.r, root.glowColor.g, root.glowColor.b, root.glowColor.a)
    }
}
