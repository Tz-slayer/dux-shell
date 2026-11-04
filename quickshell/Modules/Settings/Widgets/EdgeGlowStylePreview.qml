import QtQuick
import QtQuick.Effects
import Quickshell.Widgets
import qs.Common
import qs.Modules
import qs.Modules.Notifications
import qs.Services
import qs.Widgets
import "../../../DCommon/Common/MaterialWallpaper.js" as Art
import "../../../Common/EdgeGlowPolicy.js" as EdgeGlowPolicy

// Loops the selected edge glow style over a miniature screen, using the real
// shader and the real policy math, so the settings page shows exactly what a
// notification will do. It only animates while this is visible, so no shader
// runs in the background of a 24/7 shell.
Item {
    id: root

    implicitWidth: 400
    implicitHeight: 225

    property real breath: 0
    property real time: 0

    readonly property var style: EdgeGlowPolicy.style(SettingsData.notificationEdgeGlowStyle)
    // Reduced motion degrades every style to the gentle static shimmer breath.
    readonly property var effectiveStyle: NotificationMetrics.animationsEnabled ? root.style : EdgeGlowPolicy.style("shimmer")
    readonly property var burst: EdgeGlowPolicy.plan({
        "intensity": SettingsData.notificationEdgeGlowIntensity,
        "animated": NotificationMetrics.animationsEnabled,
        "critical": false,
        "maxPulses": 1,
        "inhaleMs": Theme.notificationAnimationBaseDuration * 1.1,
        "holdMs": Theme.notificationAnimationBaseDuration * 0.5,
        "exhaleMs": Theme.notificationAnimationBaseDuration * 2.2,
        "staticMs": 1100,
        "inhaleMul": root.style.inhaleMul,
        "holdMul": root.style.holdMul,
        "exhaleMul": root.style.exhaleMul
    })

    readonly property int islandMargin: 14
    readonly property int islandWidth: 96
    readonly property int islandHeight: 24
    // The pill sits where the real popup would, per the popup position setting.
    readonly property bool islandOnLeft: {
        const pos = SettingsData.notificationPopupPosition;
        return pos === SettingsData.Position.Left || pos === SettingsData.Position.Bottom || pos === SettingsData.Position.LeftCenter;
    }
    readonly property bool islandOnTop: {
        const pos = SettingsData.notificationPopupPosition;
        return pos === SettingsData.Position.Top || pos === SettingsData.Position.Left || pos === SettingsData.Position.TopCenter;
    }
    readonly property bool islandCenteredX: {
        const pos = SettingsData.notificationPopupPosition;
        return pos === SettingsData.Position.TopCenter || pos === SettingsData.Position.BottomCenter;
    }
    readonly property real islandX: root.islandCenteredX ? (width - root.islandWidth) / 2 : (root.islandOnLeft ? root.islandMargin : width - root.islandWidth - root.islandMargin)
    readonly property real islandY: root.islandOnTop ? root.islandMargin : height - root.islandHeight - root.islandMargin

    readonly property bool assetsReady: wallpaperPlate.ready

    function replay() {
        root.time = 0;
        root.breath = 0;
        loop.restart();
    }

    onVisibleChanged: {
        if (visible)
            root.replay();
    }
    onStyleChanged: {
        if (visible)
            root.replay();
    }

    ClippingRectangle {
        id: frame
        anchors.fill: parent
        radius: Theme.cornerRadiusM
        antialiasing: true
        color: Theme.surfaceContainerLow

        // The wallpaper plate is blurred and scrimmed: the preview's subject is
        // the glow, and sharp art edges (dank's softBurst outline reads as a
        // hard vertical seam) would compete with it for attention.
        MaterialWallpaper {
            id: wallpaperPlate
            anchors.fill: parent
            composition: Art.preset("dank")
            layer.enabled: true
            layer.effect: MultiEffect {
                blurEnabled: true
                blurMax: 64
                autoPaddingEnabled: false
            }
        }

        Rectangle {
            anchors.fill: parent
            color: Theme.scrimColor
            opacity: 0.45
        }

        // Two glow strips reusing the production shader, one per side edge;
        // the policy's own edgePlan centres each light beside the island.
        ShaderEffect {
            readonly property var plan: EdgeGlowPolicy.edgePlan({
                "island": {
                    "cx": root.islandX + root.islandWidth / 2,
                    "cy": root.islandY + root.islandHeight / 2,
                    "w": root.islandWidth,
                    "h": root.islandHeight
                },
                "screenH": height,
                "sigmaMinPx": 0,
                "sigmaIslandMul": 1.2,
                "sigmaScreenCap": 0.45
            })
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            width: parent.width * 0.28
            fragmentShader: Qt.resolvedUrl("../../../Shaders/qsb/" + root.effectiveStyle.file)
            blending: true

            property real widthPx: width
            property real heightPx: height
            property real edgeLeft: 1.0
            property real originY: plan.originY
            property real sigmaAlongPx: plan.sigmaAlongPx
            property real breath: root.breath
            property real intensity: root.burst.alpha
            property real time: root.time
            property vector4d tint: Qt.vector4d(Theme.primary.r, Theme.primary.g, Theme.primary.b, Theme.primary.a)
        }

        ShaderEffect {
            readonly property var plan: EdgeGlowPolicy.edgePlan({
                "island": {
                    "cx": root.islandX + root.islandWidth / 2,
                    "cy": root.islandY + root.islandHeight / 2,
                    "w": root.islandWidth,
                    "h": root.islandHeight
                },
                "screenH": height,
                "sigmaMinPx": 0,
                "sigmaIslandMul": 1.2,
                "sigmaScreenCap": 0.45
            })
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: parent.right
            width: parent.width * 0.28
            fragmentShader: Qt.resolvedUrl("../../../Shaders/qsb/" + root.effectiveStyle.file)
            blending: true

            property real widthPx: width
            property real heightPx: height
            property real edgeLeft: 0.0
            property real originY: plan.originY
            property real sigmaAlongPx: plan.sigmaAlongPx
            property real breath: root.breath
            property real intensity: root.burst.alpha
            property real time: root.time
            property vector4d tint: Qt.vector4d(Theme.primary.r, Theme.primary.g, Theme.primary.b, Theme.primary.a)
        }

        // The miniature island the light answers to.
        ClippingRectangle {
            x: root.islandX
            y: root.islandY
            width: root.islandWidth
            height: root.islandHeight
            radius: root.islandHeight / 2
            antialiasing: true
            color: Theme.surfaceContainerHighest
        }
    }

    // Shimmer/ripple travel; time resets per loop so the ripple ring fires
    // once per breath and the wave arguments stay small.
    Timer {
        interval: 33
        repeat: true
        running: root.visible && root.effectiveStyle.needsTime
        onTriggered: root.time += 0.033
    }

    SequentialAnimation {
        id: loop
        running: root.visible && root.assetsReady
        loops: Animation.Infinite

        NumberAnimation {
            target: root
            property: "breath"
            to: 1
            duration: root.burst.inhaleMs
            easing.type: Easing.InOutSine
        }
        PauseAnimation {
            duration: root.burst.holdMs
        }
        NumberAnimation {
            target: root
            property: "breath"
            to: 0
            duration: root.burst.exhaleMs
            easing.type: Easing.InOutSine
        }
        PauseAnimation {
            duration: 650
        }
        ScriptAction {
            script: root.time = 0
        }
    }
}
