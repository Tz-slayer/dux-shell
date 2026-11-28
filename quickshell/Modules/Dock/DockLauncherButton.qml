import QtQuick
import qs.Common
import qs.Services
import qs.Widgets

Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)
    required property var options

    clip: false
    property var dockApps: null
    property bool isVertical: root.options.position === SettingsData.Position.Left || root.options.position === SettingsData.Position.Right
    property bool isHovered: mouseArea.containsMouse
    property bool showTooltip: mouseArea.containsMouse
    property real actualIconSize: 40

    readonly property string tooltipText: I18n.tr("Applications")

    function activate() {
        PopoutService.toggleDankLauncherV2();
    }

    function secondaryActivate() {
        CompositorService.toggleOverview(root.dockApps?.surfaceContext?.screen?.name);
    }

    MouseArea {
        id: mouseArea

        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: mouse => {
            hoverBounce.triggerLaunchBounce();
            if (mouse.button === Qt.RightButton) {
                root.secondaryActivate();
            } else {
                root.activate();
            }
        }
    }

    readonly property real hoverAnimOffset: hoverBounce.offset

    DockHoverBounce {
        id: hoverBounce
        hovered: root.isHovered
        suppressed: mouseArea.pressed
        barHosted: root.dockApps?.barHosted ?? false
        magnificationActive: root.options.magnification ?? false
        hoverLiftEnabled: root.options.hoverLift ?? true
        launchBounceEnabled: root.options.launchBounce ?? false
        position: root.options.position
        distance: root.actualIconSize
    }

    Item {
        id: visualContent
        anchors.fill: parent

        transform: Translate {
            x: isVertical ? hoverAnimOffset : 0
            y: isVertical ? 0 : hoverAnimOffset
        }

        Item {
            anchors.centerIn: parent
            width: actualIconSize
            height: actualIconSize
            readonly property real hoverEnlarge: root.options?.enlargeOnHover && root.isHovered ? (root.options?.enlargePercentage ?? 125) / 100 : 1
            readonly property real pressScale: (root.options.pressFeedback ?? false) && mouseArea.pressed ? 0.88 : 1
            readonly property real targetSlotScale: hoverEnlarge * pressScale

            SpringMotion {
                id: launcherScaleSpring
                enabled: ((root.options.pressFeedback ?? false) || (root.options.enlargeOnHover ?? false)) && !SettingsData.reduceMotion && Theme.currentAnimationSpeed !== SettingsData.AnimationSpeed.None
                stiffness: 520
                damping: 24
                mass: 0.65
                positionEpsilon: 0.001
                velocityEpsilon: 0.005
                value: 1
            }

            onTargetSlotScaleChanged: launcherScaleSpring.retarget(targetSlotScale)
            scale: launcherScaleSpring.value

            LauncherLogo {
                anchors.centerIn: parent
                mode: root.options.launcherLogoMode
                size: actualIconSize + root.options.launcherLogoSizeOffset
                appsIconSize: actualIconSize - 4
                appsIconColor: _pal.widgetIconColor
                colorOverride: root.options.launcherLogoColorOverride
                brightness: root.options.launcherLogoBrightness
                contrast: root.options.launcherLogoContrast
                customPath: root.options.launcherLogoCustomPath
            }
        }
    }
}
