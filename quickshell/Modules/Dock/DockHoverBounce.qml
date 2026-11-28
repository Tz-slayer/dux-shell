import QtQuick
import qs.Common

QtObject {
    id: root

    property bool hovered: false
    property bool suppressed: false
    property bool barHosted: false
    property bool magnificationActive: false
    property bool hoverLiftEnabled: true
    property bool launchBounceEnabled: true
    property int position: SettingsData.Position.Bottom
    property real distance: 40
    property real offset: 0
    readonly property bool enabled: !Theme.springMotionDisabled && !barHosted
    readonly property real direction: position === SettingsData.Position.Top || position === SettingsData.Position.Left ? 1 : -1
    readonly property real restOffset: hovered && hoverLiftEnabled && !magnificationActive ? direction * distance * 0.2 : 0

    function triggerLaunchBounce() {
        if (!enabled || suppressed || !launchBounceEnabled)
            return;
        bounce.stop();
        exit.stop();
        launchBounce.restart();
    }

    onSuppressedChanged: {
        if (suppressed && launchBounce.running) {
            launchBounce.stop();
            offset = 0;
        }
    }

    onHoverLiftEnabledChanged: {
        if (!hoverLiftEnabled && !launchBounce.running) {
            bounce.stop();
            exit.restart();
        }
    }

    onLaunchBounceEnabledChanged: {
        if (!launchBounceEnabled && launchBounce.running) {
            launchBounce.stop();
            offset = restOffset;
        }
    }

    onMagnificationActiveChanged: {
        if (magnificationActive && !launchBounce.running) {
            bounce.stop();
            exit.restart();
        }
    }

    onHoveredChanged: {
        if (!enabled || suppressed || launchBounce.running)
            return;
        if (!hoverLiftEnabled || magnificationActive)
            return;
        if (!hovered) {
            bounce.stop();
            exit.restart();
            return;
        }
        exit.stop();
        if (!bounce.running)
            bounce.restart();
    }

    readonly property SequentialAnimation bounce: SequentialAnimation {
        NumberAnimation {
            target: root
            property: "offset"
            to: root.direction * root.distance * 0.25
            duration: Anims.durShort
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Anims.emphasizedAccel
        }

        NumberAnimation {
            target: root
            property: "offset"
            to: root.direction * root.distance * 0.2
            duration: Anims.durShort
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Anims.emphasizedDecel
        }
    }

    readonly property SequentialAnimation launchBounce: SequentialAnimation {
        NumberAnimation {
            target: root
            property: "offset"
            to: root.direction * root.distance * 0.32
            duration: 120
            easing.type: Easing.OutCubic
        }
        NumberAnimation {
            target: root
            property: "offset"
            to: root.restOffset
            duration: 135
            easing.type: Easing.InQuad
        }
        NumberAnimation {
            target: root
            property: "offset"
            to: root.restOffset + root.direction * root.distance * 0.11
            duration: 95
            easing.type: Easing.OutCubic
        }
        NumberAnimation {
            target: root
            property: "offset"
            to: root.restOffset
            duration: 105
            easing.type: Easing.OutCubic
        }
    }

    readonly property NumberAnimation exit: NumberAnimation {
        target: root
        property: "offset"
        to: 0
        duration: Anims.durShort
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Anims.emphasizedDecel
    }
}
