import QtQuick
import qs.Common
import qs.DCommon.Widgets

Item {
    id: root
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
    property Component customContent: null

    readonly property var surface: IdleSurfaces.surfaceFor("tooltip", targetScreen?.name ?? "")
    readonly property bool attached: shown && !!surface
    readonly property Item hostItem: (root.animated ? (!!root.surface && (root.shown || root.animProgress > 0.01)) : root.attached) ? surface.hostItem : null
    readonly property Item customItem: customLoader.item as Item
    readonly property real tooltipWidth: Math.min(Theme.tooltipMaxWidth, customItem ? customItem.implicitWidth : textContent.implicitWidth) + Theme.spacingM * 2
    readonly property real tooltipHeight: (customItem ? customItem.implicitHeight : textContent.implicitHeight) + Theme.spacingS * 2
    readonly property bool animEnabled: animated && !Theme.reduceMotion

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

    // A host maps its window from childrenChanged, which Qt emits before the item leaves its old window.
    onHostItemChanged: {
        body.parent = null;
        body.parent = hostItem ?? root;
    }

    Rectangle {
        id: body
        readonly property var host: root
        readonly property bool glideEnabled: root.animEnabled && root.shown && root.animProgress > 0.2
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
        clip: true
        color: Theme.tooltipSurface
        radius: Theme.cornerRadiusXS

        Loader {
            id: customLoader

            anchors.centerIn: parent
            width: Math.min(Theme.tooltipMaxWidth, root.customItem?.implicitWidth ?? 0)
            active: root.customContent !== null
            visible: active
            sourceComponent: root.customContent
        }

        StyledText {
            id: textContent

            anchors.centerIn: parent
            visible: !customLoader.active
            text: root.text
            font.pixelSize: Theme.fontSizeSmall
            color: Theme.tooltipText
            wrapMode: Text.NoWrap
            maximumLineCount: 1
            elide: Text.ElideRight
            width: Math.min(implicitWidth, Theme.tooltipMaxWidth)
        }
    }
}
