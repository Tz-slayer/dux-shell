import QtQuick
import qs.Common
import qs.DCommon.Widgets

Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    property string text: ""
    property real targetX: 0
    property real targetY: 0
    property var screen: null
    property var targetScreen: screen
    property bool alignLeft: false
    property bool alignRight: false
    property bool persistent: false
    property bool shown: false
    property bool animated: false
    property int edgePosition: SettingsData.Position.Bottom

    readonly property var surface: IdleSurfaces.surfaceFor("tooltip", targetScreen?.name ?? "")
    readonly property bool attached: shown && !!surface
    readonly property real tooltipWidth: Math.min(Theme.tooltipMaxWidth, textContent.implicitWidth) + Theme.spacingM * 2
    readonly property real tooltipHeight: textContent.implicitHeight + Theme.spacingS * 2
    readonly property bool animEnabled: animated && !SettingsData.reduceMotion && Theme.currentAnimationSpeed !== SettingsData.AnimationSpeed.None

    SpringMotion {
        id: revealSpring
        enabled: root.animEnabled
        stiffness: 480
        damping: 30
        mass: 0.6
        positionEpsilon: 0.002
        velocityEpsilon: 0.01
        value: root.shown ? 1 : 0
    }

    onShownChanged: revealSpring.retarget(shown ? 1 : 0)
    onAnimEnabledChanged: revealSpring.snapTo(shown ? 1 : 0)

    readonly property real animProgress: animated ? revealSpring.value : (shown ? 1 : 0)
    readonly property real slideXOffset: (edgePosition === SettingsData.Position.Left ? -1 : (edgePosition === SettingsData.Position.Right ? 1 : 0)) * (1 - animProgress) * 6
    readonly property real slideYOffset: (edgePosition === SettingsData.Position.Top ? -1 : (edgePosition === SettingsData.Position.Bottom ? 1 : 0)) * (1 - animProgress) * 6

    function show(text, x, y, screen, leftAlign, rightAlign) {
        root.text = text;
        targetScreen = screen ?? null;
        targetX = x;
        targetY = y;
        alignLeft = leftAlign ?? false;
        alignRight = rightAlign ?? false;
        shown = true;
    }

    function hide() {
        shown = false;
    }

    Rectangle {
        id: body

        readonly property var host: root
        readonly property bool glideEnabled: root.animEnabled && root.shown && root.animProgress > 0.2
        parent: (root.animated ? (!!root.surface && (root.shown || root.animProgress > 0.01)) : root.attached) ? root.surface.hostItem : root
        visible: root.animated ? (!!root.surface && (root.shown || root.animProgress > 0.01)) : root.attached
        opacity: root.animProgress
        scale: root.animated ? (0.93 + 0.07 * root.animProgress) : 1
        transformOrigin: Item.Center
        width: root.tooltipWidth
        height: root.tooltipHeight
        x: {
            const screenWidth = root.targetScreen?.width ?? 0;
            const baseX = root.alignLeft
                ? Math.max(Theme.spacingS, Math.min(screenWidth - width - Theme.spacingS, root.targetX))
                : root.alignRight
                    ? Math.max(Theme.spacingS, Math.min(screenWidth - width - Theme.spacingS, root.targetX - width))
                    : Math.max(Theme.spacingS, Math.min(screenWidth - width - Theme.spacingS, root.targetX - width / 2));
            return Math.round(baseX + root.slideXOffset);
        }
        y: {
            const screenHeight = root.targetScreen?.height ?? 0;
            const baseY = (root.alignLeft || root.alignRight)
                ? Math.max(Theme.spacingS, Math.min(screenHeight - height - Theme.spacingS, root.targetY - height / 2))
                : Math.max(Theme.spacingS, Math.min(screenHeight - height - Theme.spacingS, root.targetY));
            return Math.round(baseY + root.slideYOffset);
        }

        Behavior on x {
            enabled: body.glideEnabled
            NumberAnimation {
                duration: 90
                easing.type: Easing.OutCubic
            }
        }

        Behavior on y {
            enabled: body.glideEnabled
            NumberAnimation {
                duration: 90
                easing.type: Easing.OutCubic
            }
        }
        color: _pal.tooltipSurface
        radius: Theme.cornerRadiusXS

        StyledText {
            id: textContent

            anchors.centerIn: parent
            text: root.text
            font.pixelSize: Theme.fontSizeSmall
            color: _pal.tooltipText
            wrapMode: Text.NoWrap
            maximumLineCount: 1
            elide: Text.ElideRight
            width: Math.min(implicitWidth, Theme.tooltipMaxWidth)
        }
    }
}
