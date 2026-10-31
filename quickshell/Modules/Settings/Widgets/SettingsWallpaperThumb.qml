import QtQuick
import Quickshell.Widgets
import qs.Common
import qs.Modules
import qs.DCommon.Widgets
import qs.Widgets

Rectangle {
    id: root

    property string path: ""
    property string placeholderIcon: "image"
    property string emptyText: I18n.tr("Not set", "wallpaper not set label")
    property bool showMaterial: false
    property var materialComposition: null
    property bool allowColor: true
    // Non-empty plays the wallpaper change transition over this thumbnail
    // while the pointer hovers it.
    property string transitionType: ""
    property int transitionDuration: 1000
    property real transitionProgress: 0
    property string activeTransition: "fade"

    readonly property bool transitionPlaying: root.isImage && root.transitionType !== ""
        && hoverArea.containsMouse && imageLoader.item?.status === Image.Ready

    readonly property bool isColor: path.startsWith("#")
    readonly property bool isImage: path !== "" && !isColor
    readonly property bool isMaterial: showMaterial && path === ""
    readonly property string fileName: path !== "" ? path.split("/").pop() : (showMaterial ? I18n.tr("Material", "wallpaper type") : emptyText)

    signal browse
    signal pickColor
    signal clear

    height: width * SettingsMetrics.wallpaperThumbRatio
    radius: Theme.cornerRadiusM
    color: isColor ? path : SettingsMetrics.controlColor

    ClippingRectangle {
        anchors.fill: parent
        radius: root.radius
        color: "transparent"

        Loader {
            anchors.fill: parent
            active: root.showMaterial && !root.isColor && (!root.isImage || imageLoader.item?.status === Image.Error)
            sourceComponent: MaterialWallpaper {
                composition: root.materialComposition
            }
        }

        Loader {
            id: imageLoader
            anchors.fill: parent
            active: root.isImage

            sourceComponent: CachingImage {
                imagePath: root.path
                maxCacheSize: SettingsMetrics.wallpaperThumbCache
                asynchronous: false
                animate: false
            }
        }

        Item {
            id: tintedCopy
            anchors.fill: parent
            visible: root.isImage

            Image {
                anchors.fill: parent
                source: root.path ? Paths.toFileUrl(root.path) : ""
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: true
            }

            Rectangle {
                anchors.fill: parent
                color: Theme.primary
                opacity: 0.55
            }
        }

        ShaderEffectSource {
            id: tintedSource
            sourceItem: tintedCopy
            live: root.transitionPlaying
            hideSource: true
            visible: false
        }

        WallpaperTransitionEffect {
            anchors.fill: parent
            visible: root.transitionPlaying && root.transitionProgress > 0
            transitionType: root.activeTransition
            sourceA: imageLoader.item
            sourceB: tintedSource
            progress: root.transitionProgress
            smoothness: 0.1
            centerX: 0.5
            centerY: 0.5
            stripesCount: 16
            stripesAngle: 20
            fillMode: Image.PreserveAspectCrop
            imageWidth: width
            imageHeight: height
            screenWidth: width
            screenHeight: height
        }
    }

    DIcon {
        anchors.centerIn: parent
        name: root.placeholderIcon
        size: Theme.iconSizeLarge
        color: Theme.surfaceVariantText
        visible: !root.showMaterial && !root.isColor && (!root.isImage || imageLoader.item?.status === Image.Error)
    }

    MouseArea {
        anchors.fill: parent
        onClicked: root.browse()
    }

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        color: Theme.withAlpha(Theme.scrimColor, Theme.scrimAlpha)
        // Keep the controls readable without hiding the transition preview.
        opacity: hoverArea.containsMouse ? (root.transitionPlaying ? 0.3 : 1) : 0
        visible: opacity > 0

        Behavior on opacity {
            enabled: Theme.currentAnimationSpeed !== SettingsData.AnimationSpeed.None
            NumberAnimation {
                duration: SettingsMetrics.fadeDuration
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.expressiveCurves.expressiveEffects
            }
        }

        Row {
            anchors.centerIn: parent
            spacing: Theme.spacingS

            DActionButton {
                buttonSize: Theme.iconButtonSize
                iconName: "folder_open"
                iconSize: Theme.iconSizeMedium
                backgroundColor: SettingsMetrics.controlSurface
                iconColor: Theme.surfaceText
                Accessible.name: I18n.tr("Browse")
                onClicked: root.browse()
            }

            DActionButton {
                buttonSize: Theme.iconButtonSize
                iconName: "palette"
                iconSize: Theme.iconSizeMedium
                backgroundColor: SettingsMetrics.controlSurface
                iconColor: Theme.surfaceText
                visible: root.allowColor
                tooltipText: I18n.tr("Custom")
                onClicked: root.pickColor()
            }

            DActionButton {
                buttonSize: Theme.iconButtonSize
                iconName: "close"
                iconSize: Theme.iconSizeMedium
                backgroundColor: SettingsMetrics.controlSurface
                iconColor: Theme.error
                visible: root.path !== ""
                Accessible.name: I18n.tr("Clear")
                onClicked: root.clear()
            }
        }
    }

    Rectangle {
        id: chip

        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spacingS
        // sized from unelided metrics: the elided text's own implicitWidth shrinks with the chip and collapses it
        width: Math.min(chipMetrics.advanceWidth + Theme.spacingS * 2, parent.width - Theme.spacingS * 2)
        height: chipText.implicitHeight + Theme.spacingXS * 2
        radius: Theme.cornerRadiusS
        color: Theme.withAlpha(Theme.scrimColor, Theme.scrimAlpha)

        TextMetrics {
            id: chipMetrics
            font: chipText.font
            text: root.fileName
        }

        StyledText {
            id: chipText
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingS
            anchors.rightMargin: Theme.spacingS
            text: chipMetrics.text
            font.pixelSize: Theme.fontSizeSmall
            color: Theme.contrastLight
            elide: Text.ElideMiddle
            maximumLineCount: 1
            verticalAlignment: Text.AlignVCenter
        }
    }

    function pickTransition() {
        if (root.transitionType !== "random") {
            root.activeTransition = root.transitionType;
            return;
        }
        const options = SessionData.includedTransitions.filter(t => t !== "none");
        root.activeTransition = options.length > 0 ? options[Math.floor(Math.random() * options.length)] : "fade";
    }

    onTransitionPlayingChanged: {
        root.transitionProgress = 0;
        if (root.transitionPlaying)
            root.pickTransition();
    }

    SequentialAnimation {
        running: root.transitionPlaying
        loops: Animation.Infinite

        NumberAnimation {
            target: root
            property: "transitionProgress"
            from: 0
            to: 1
            duration: Math.max(200, root.transitionDuration)
            easing.type: Easing.InOutCubic
        }
        PauseAnimation {
            duration: 650
        }
        ScriptAction {
            script: root.pickTransition()
        }
    }

    MouseArea {
        id: hoverArea
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.NoButton
        cursorShape: Qt.PointingHandCursor
    }
}
