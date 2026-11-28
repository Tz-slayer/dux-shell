pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.DCommon.Widgets
import qs.Services

Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    required property var screen
    required property var layerTree
    property string selectedKey: ""
    property string selectedInstanceId: ""
    property real maxHeight: 240

    signal itemSelected(string key, string instanceId)

    readonly property string screenName: screen?.name ?? ""
    readonly property real screenW: Math.max(1, screen?.width ?? 1920)
    readonly property real screenH: Math.max(1, screen?.height ?? 1080)
    readonly property real aspect: screenH / screenW
    readonly property real frameWidth: width > 0 ? Math.min(width, Math.round(maxHeight / aspect)) : 320
    readonly property real frameHeight: Math.max(80, Math.round(frameWidth * aspect))
    readonly property real scaleX: frame.width / screenW
    readonly property real scaleY: frame.height / screenH
    readonly property string wallpaperPath: screenName ? (SessionData.getMonitorWallpaper(screenName) || "") : ""
    readonly property var renderItems: {
        const sections = layerTree?.sections ?? [];
        const ordered = [];
        // Draw back-to-front: background -> bottom -> overlay, reversed within each section.
        for (let si = sections.length - 1; si >= 0; si--) {
            const list = sections[si]?.items ?? [];
            for (let ii = list.length - 1; ii >= 0; ii--) {
                const it = list[ii];
                if (it && it.enabled && it.kind !== "wallpaper" && it.widgetType !== undefined)
                    ordered.push(it);
            }
        }
        return ordered;
    }

    implicitHeight: frameHeight

    function encodeFileUrl(path) {
        if (!path)
            return "";
        return "file://" + path.split("/").map(s => encodeURIComponent(s)).join("/");
    }

    function accentForLayer(layer) {
        switch (layer) {
        case "overlay":
            return _pal.tertiary;
        case "bottom":
            return _pal.secondary;
        default:
            return _pal.primary;
        }
    }

    Rectangle {
        id: frame
        anchors.horizontalCenter: parent.horizontalCenter
        width: root.frameWidth
        height: root.frameHeight
        radius: Theme.cornerRadius
        color: SettingsData.effectiveWallpaperBackgroundColor
        border.width: Theme.layerOutlineWidth
        border.color: _pal.outlineMedium
        clip: true

        Image {
            anchors.fill: parent
            visible: root.wallpaperPath !== ""
            source: root.encodeFileUrl(root.wallpaperPath)
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            cache: true
            sourceSize: Qt.size(Math.max(64, Math.round(frame.width * 2)), Math.max(64, Math.round(frame.height * 2)))
        }

        Repeater {
            model: root.renderItems

            delegate: Item {
                id: previewBox
                readonly property var _pal: Theme.ofWindow(Window.window)
                required property var modelData
                required property int index

                readonly property bool isSelected: (root.selectedKey !== "" && modelData.key === root.selectedKey)
                    || (root.selectedInstanceId !== "" && modelData.instanceId !== "" && modelData.instanceId === root.selectedInstanceId)
                readonly property bool isFullScreenSurface: modelData.kind === "plugin"
                readonly property color layerAccent: root.accentForLayer(modelData.layer)

                x: Math.round((modelData.x ?? 0) * root.scaleX)
                y: Math.round((modelData.y ?? 0) * root.scaleY)
                width: Math.max(16, Math.round((modelData.width > 0 ? modelData.width : root.screenW) * root.scaleX))
                height: Math.max(12, Math.round((modelData.height > 0 ? modelData.height : root.screenH) * root.scaleY))
                z: previewBox.isSelected ? 1000 : index + 1

                Rectangle {
                    anchors.fill: parent
                    radius: previewBox.isFullScreenSurface ? 0 : Math.max(2, Theme.cornerRadius / 2)
                    color: previewBox.isFullScreenSurface
                        ? (previewBox.isSelected ? _pal.withAlpha(previewBox.layerAccent, 0.14) : "transparent")
                        : _pal.withAlpha(previewBox.layerAccent, previewBox.isSelected ? 0.36 : 0.22)
                    border.width: previewBox.isSelected ? Math.max(2, Theme.outlineWidthFocused) : 1
                    border.color: previewBox.isSelected ? _pal.primary : _pal.withAlpha(previewBox.layerAccent, previewBox.isFullScreenSurface ? 0.55 : 0.85)
                    opacity: previewBox.modelData.visible ? 1.0 : 0.45
                }

                Rectangle {
                    visible: previewBox.isFullScreenSurface
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: screenBadge.height + Theme.spacingXS * 2
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacingXS
                    width: Math.min(parent.width - Theme.spacingS, fgBadgeText.implicitWidth + Theme.spacingS * 2)
                    height: fgBadgeText.implicitHeight + Theme.spacingXXS * 2
                    radius: Theme.cornerRadius / 2
                    color: _pal.withAlpha(_pal.surfaceContainer, 0.88)
                    border.width: 1
                    border.color: previewBox.isSelected ? _pal.primary : _pal.outlineMedium

                    StyledText {
                        id: fgBadgeText
                        anchors.centerIn: parent
                        width: parent.width - Theme.spacingS
                        text: previewBox.modelData.title
                        font.pixelSize: Math.max(9, Theme.fontSizeSmall - 2)
                        color: _pal.surfaceText
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                    }
                }

                StyledText {
                    visible: !previewBox.isFullScreenSurface && parent.width >= 36 && parent.height >= 16
                    anchors.centerIn: parent
                    width: parent.width - Theme.spacingXS * 2
                    text: previewBox.modelData.title
                    font.pixelSize: Math.max(9, Theme.fontSizeSmall - 2)
                    font.weight: previewBox.isSelected ? Theme.fontWeightBold : Theme.fontWeightMedium
                    color: _pal.surfaceText
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.itemSelected(previewBox.modelData.key, previewBox.modelData.instanceId)
                }
            }
        }

        Rectangle {
            id: screenBadge
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.margins: Theme.spacingXS
            width: screenBadgeText.implicitWidth + Theme.spacingS * 2
            height: screenBadgeText.implicitHeight + Theme.spacingXXS * 2
            radius: Theme.cornerRadius / 2
            color: _pal.withAlpha(_pal.surfaceContainer, 0.88)

            StyledText {
                id: screenBadgeText
                anchors.centerIn: parent
                text: root.screenName + " · " + Math.round(root.screenW) + "×" + Math.round(root.screenH)
                font.pixelSize: Math.max(9, Theme.fontSizeSmall - 2)
                color: _pal.surfaceText
            }
        }
    }
}
