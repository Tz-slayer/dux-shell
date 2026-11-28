pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Modules.Notifications
import qs.DCommon.Widgets

Item {
    id: badge
    readonly property var _pal: Theme.ofWindow(Window.window)

    property int count: 0
    property bool dot: false
    property string colorMode: "primary"
    property bool pulse: true
    property real iconSize: 40
    readonly property real dotSize: Math.max(Theme.spacingXS + Theme.spacingXXS, Math.min(10, Math.round(iconSize * 0.20)))
    readonly property real badgeHeight: dot ? dotSize : Math.max(14, Math.min(18, Math.round(iconSize * 0.34)))
    readonly property real insetOffset: Math.min(3, Math.round(iconSize * 0.06))
    readonly property string targetText: displayCount > 99 ? "99+" : String(displayCount)
    readonly property color badgeFillColor: colorMode === "error" ? _pal.error : colorMode === "primaryContainer" ? _pal.primaryContainer : _pal.primary
    readonly property color badgeTextColor: colorMode === "error" ? _pal.onError : colorMode === "primaryContainer" ? _pal.onPrimaryContainer : _pal.onPrimary

    property int displayCount: 0
    property int _prevCount: 0
    property bool _initialized: false
    readonly property real badgeScale: badgeScaleSpring.value
    property real badgeOpacity: 0
    property real rollProgress: 1
    property string prevText: ""
    property string currText: ""
    property real pingScale: 1
    property real pingOpacity: 0

    width: dot ? dotSize : Math.max(badgeHeight, Math.ceil(badgeMetrics.width) + Theme.spacingXS * 1.5)
    height: badgeHeight
    visible: (badgeScale > 0.01 && badgeOpacity > 0.01) || count > 0

    Behavior on width {
        enabled: NotificationMetrics.animationsEnabled && badge._initialized
        NumberAnimation {
            duration: 160
            easing.type: Easing.OutCubic
        }
    }

    SpringMotion {
        id: badgeScaleSpring
        enabled: NotificationMetrics.animationsEnabled
        stiffness: 420
        damping: 22
        mass: 0.8
        positionEpsilon: 0.002
        velocityEpsilon: 0.01
        value: 0
    }

    function _stopAll() {
        enterOpacityAnim.stop();
        exitOpacityAnim.stop();
        rollAnim.stop();
        pingAnim.stop();
    }

    function _triggerPing() {
        if (!badge.pulse || !NotificationMetrics.animationsEnabled || badge.count <= 0) {
            pingAnim.stop();
            pingScale = 1;
            pingOpacity = 0;
            return;
        }
        pingAnim.restart();
    }

    Component.onCompleted: {
        _prevCount = count;
        if (count > 0) {
            displayCount = count;
            currText = count > 99 ? "99+" : String(count);
            badgeScaleSpring.snapTo(1);
            badgeOpacity = 1;
            rollProgress = 1;
        } else {
            displayCount = 0;
            currText = "";
            badgeScaleSpring.snapTo(0);
            badgeOpacity = 0;
            rollProgress = 1;
        }
        _initialized = true;
    }

    onCountChanged: {
        if (!_initialized)
            return;
        const prev = _prevCount;
        _prevCount = count;
        if (!NotificationMetrics.animationsEnabled) {
            _stopAll();
            if (count > 0) {
                displayCount = count;
                currText = targetText;
                prevText = "";
                rollProgress = 1;
                badgeScaleSpring.snapTo(1);
                badgeOpacity = 1;
            } else {
                badgeScaleSpring.snapTo(0);
                badgeOpacity = 0;
            }
            pingScale = 1;
            pingOpacity = 0;
            return;
        }
        if (count <= 0) {
            enterOpacityAnim.stop();
            pingAnim.stop();
            pingScale = 1;
            pingOpacity = 0;
            badgeScaleSpring.retarget(0);
            exitOpacityAnim.restart();
            return;
        }

        exitOpacityAnim.stop();
        const nextText = count > 99 ? "99+" : String(count);
        displayCount = count;

        if (prev <= 0) {
            rollAnim.stop();
            prevText = "";
            currText = nextText;
            rollProgress = 1;
            badgeScaleSpring.snapTo(0.35);
            badgeScaleSpring.retarget(1);
            badgeOpacity = 0;
            enterOpacityAnim.restart();
            _triggerPing();
        } else {
            if (nextText !== currText) {
                prevText = currText;
                currText = nextText;
                rollProgress = 0;
                rollAnim.restart();
            }
            if (count > prev) {
                badgeOpacity = 1;
                badgeScaleSpring.velocity = Math.max(badgeScaleSpring.velocity, 3.8);
                badgeScaleSpring.retarget(1);
                _triggerPing();
            }
        }
    }

    TextMetrics {
        id: badgeMetrics
        font: incomingText.font
        text: badge.targetText
    }

    Rectangle {
        id: pingRing
        anchors.centerIn: pill
        width: pill.width
        height: pill.height
        radius: pill.radius
        color: badge.badgeFillColor
        scale: badge.pingScale
        opacity: badge.pingOpacity
        visible: badge.pingOpacity > 0.01 && badge.count > 0
    }

    Rectangle {
        id: pill
        anchors.fill: parent
        radius: Math.min(height / 2, Theme.cornerRadiusFull)
        color: badge.badgeFillColor
        border.width: 1
        border.color: badge.colorMode === "primaryContainer" ? _pal.withAlpha(_pal.outlineStrong, 0.28) : _pal.withAlpha(_pal.surfaceContainerLowest, 0.35)
        antialiasing: true
        scale: badge.badgeScale
        opacity: badge.badgeOpacity
        transformOrigin: Item.Center

        Item {
            id: digitViewport
            anchors.fill: parent
            clip: true
            visible: !badge.dot

            StyledText {
                id: outgoingText
                anchors.horizontalCenter: parent.horizontalCenter
                y: (parent.height - height) / 2 - badge.rollProgress * parent.height * 0.65
                text: badge.prevText
                font.pixelSize: Math.max(9, Math.round(badge.badgeHeight * 0.62))
                font.weight: Theme.fontWeightMedium
                color: badge.badgeTextColor
                opacity: 1 - badge.rollProgress
                visible: rollAnim.running && badge.prevText !== ""
            }

            StyledText {
                id: incomingText
                anchors.horizontalCenter: parent.horizontalCenter
                y: (parent.height - height) / 2 + (1 - badge.rollProgress) * parent.height * 0.65
                text: badge.currText
                font.pixelSize: Math.max(9, Math.round(badge.badgeHeight * 0.62))
                font.weight: Theme.fontWeightMedium
                color: badge.badgeTextColor
                opacity: badge.rollProgress
            }
        }
    }

    NumberAnimation {
        id: enterOpacityAnim
        target: badge
        property: "badgeOpacity"
        from: 0
        to: 1
        duration: 100
        easing.type: Easing.OutCubic
    }

    NumberAnimation {
        id: rollAnim
        target: badge
        property: "rollProgress"
        from: 0
        to: 1
        duration: 190
        easing.type: Easing.OutCubic
    }

    // Bounded pulse-ring burst (3 soft pings) on arrival/increment so idle desktop stays at 0% CPU.
    SequentialAnimation {
        id: pingAnim
        loops: 3

        ParallelAnimation {
            NumberAnimation {
                target: badge
                property: "pingScale"
                from: 1
                to: 1.65
                duration: 900
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                target: badge
                property: "pingOpacity"
                from: 0.45
                to: 0
                duration: 900
                easing.type: Easing.OutCubic
            }
        }
        PauseAnimation {
            duration: 250
        }
    }

    NumberAnimation {
        id: exitOpacityAnim
        target: badge
        property: "badgeOpacity"
        to: 0
        duration: Theme.notificationExitDuration
        easing.type: Easing.OutCubic
    }
}
