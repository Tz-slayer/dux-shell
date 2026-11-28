pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Services

Item {
    id: root

    required property var screenData
    required property var depthController
    property var hostWindow: null
    property string wallpaperPath: ""
    property real screenScale: 1
    property bool transitioning: false
    property bool scrolling: false
    property bool overviewBlurActive: false
    property bool active: false

    readonly property int maxTextureSize: 8192
    readonly property int textureWidth: Math.min(Math.round((screenData?.width ?? 0) * screenScale), maxTextureSize)
    readonly property int textureHeight: Math.min(Math.round((screenData?.height ?? 0) * screenScale), maxTextureSize)

    readonly property bool hasSpatial: root.depthController?.hasSpatial ?? false
    readonly property bool spatialInputActive: root.hasSpatial && !root.overviewBlurActive && !root.transitioning && !root.scrolling
    readonly property bool spatialReady: (spatial3dLoader.item?.ready === true) || (spatialShaderLoader.item?.ready === true)

    readonly property string maskPath: (!root.hasSpatial && root.depthController?.occlusionOn) ? (root.depthController?.maskPath ?? "") : ""
    readonly property var bbox: (!root.hasSpatial && root.depthController?.occlusionOn) ? (root.depthController?.bbox ?? null) : null
    readonly property real imageWidth: root.depthController?.imageWidth ?? 0
    readonly property real imageHeight: root.depthController?.imageHeight ?? 0

    readonly property bool occlusionMode: root.active && !root.hasSpatial && root.wallpaperPath.startsWith("/") && root.maskPath !== ""
    readonly property bool occlusionImagesReady: root.occlusionMode && fgWallpaperSource.status === Image.Ready && fgMaskSource.status === Image.Ready
    readonly property bool occlusionShouldShow: root.occlusionImagesReady && !root._reloadingResources && !root.transitioning && !root.overviewBlurActive
    readonly property bool contentReady: root.active && (root.hasSpatial ? root.spatialReady : root.occlusionImagesReady)
    readonly property bool occlusionVisible: root.occlusionMode && (root.occlusionShouldShow || occlusionLayer.opacity > 0.001)
    readonly property bool spatialVisible: root.hasSpatial && (root.spatialInputActive || spatial3dLoader.opacity > 0.001 || spatialShaderLoader.opacity > 0.001)
    readonly property bool contentVisible: root.active && (root.hasSpatial ? spatialVisible : occlusionVisible)

    onOcclusionShouldShowChanged: {
        // Snap visible synchronously so deleteOnInvisible subsurface windows never deadlock waiting for a fade-in tick.
        occlusionFadeOut.stop();
        if (occlusionShouldShow) {
            occlusionLayer.opacity = 1.0;
            return;
        }
        if (!SettingsData.reduceMotion && (root.overviewBlurActive || root.transitioning) && occlusionLayer.opacity > 0.001) {
            occlusionFadeOut.restart();
            return;
        }
        occlusionLayer.opacity = 0.0;
    }

    onSpatialInputActiveChanged: {
        spatialFadeOut.stop();
        if (spatialInputActive) {
            spatial3dLoader.opacity = 1.0;
            spatialShaderLoader.opacity = 1.0;
            return;
        }
        if (!SettingsData.reduceMotion && (spatial3dLoader.opacity > 0.001 || spatialShaderLoader.opacity > 0.001)) {
            spatialFadeOut.restart();
            return;
        }
        spatial3dLoader.opacity = 0.0;
        spatialShaderLoader.opacity = 0.0;
    }

    readonly property point spatialPointer: WallpaperDepth.spatialPointerFor(screenData?.name ?? "")
    onSpatialPointerChanged: Window.window?.update()

    property bool _reloadingResources: false

    Timer {
        id: resourceReloadTimer
        interval: 0
        onTriggered: {
            root._reloadingResources = false;
            root.Window.window?.update();
        }
    }

    Connections {
        target: root.hostWindow
        enabled: root.hostWindow !== null
        function onResourcesLost() {
            root._reloadingResources = true;
            resourceReloadTimer.restart();
        }
    }

    Connections {
        target: IdleService
        function onMonitorsOffChanged() {
            if (!IdleService.monitorsOff)
                root.Window.window?.update();
        }
        function onIsShellLockedChanged() {
            if (!IdleService.isShellLocked)
                root.Window.window?.update();
        }
    }

    readonly property real srcAspect: fgWallpaperSource.implicitHeight > 0 ? fgWallpaperSource.implicitWidth / fgWallpaperSource.implicitHeight : 1
    readonly property real outAspect: height > 0 ? width / height : 1
    readonly property real cropX: (srcAspect > 0 && outAspect > 0 && srcAspect > outAspect) ? outAspect / srcAspect : 1
    readonly property real cropY: (srcAspect > 0 && outAspect > 0 && srcAspect <= outAspect) ? srcAspect / outAspect : 1

    readonly property vector4d subRect: {
        const w = root.imageWidth > 0 ? root.imageWidth : fgWallpaperSource.implicitWidth;
        const h = root.imageHeight > 0 ? root.imageHeight : fgWallpaperSource.implicitHeight;
        if (!root.bbox || root.bbox.length < 4 || w <= 0 || h <= 0)
            return Qt.vector4d(0, 0, 1, 1);
        const u0 = Math.max(0, (root.bbox[0] - 2) / w);
        const v0 = Math.max(0, (root.bbox[1] - 2) / h);
        const u1 = Math.min(1, (root.bbox[2] + 3) / w);
        const v1 = Math.min(1, (root.bbox[3] + 3) / h);
        const px0 = Math.max(0, Math.min(1, 0.5 + (u0 - 0.5) / root.cropX));
        const py0 = Math.max(0, Math.min(1, 0.5 + (v0 - 0.5) / root.cropY));
        const px1 = Math.max(0, Math.min(1, 0.5 + (u1 - 0.5) / root.cropX));
        const py1 = Math.max(0, Math.min(1, 0.5 + (v1 - 0.5) / root.cropY));
        if (px1 <= px0 || py1 <= py0)
            return Qt.vector4d(0, 0, 0, 0);
        return Qt.vector4d(px0, py0, px1 - px0, py1 - py0);
    }

    Item {
        id: foregroundRoot
        anchors.fill: parent

        NumberAnimation {
            id: occlusionFadeOut
            target: occlusionLayer
            property: "opacity"
            to: 0.0
            duration: 180
            easing.type: Easing.OutCubic
        }

        NumberAnimation {
            id: spatialFadeOut
            targets: [spatial3dLoader, spatialShaderLoader]
            property: "opacity"
            to: 0.0
            duration: 180
            easing.type: Easing.OutCubic
        }

        // Overview already blurs the full opaque wallpaper in WallpaperSurfaceContent;
        // blurring a masked cutout separately bleeds edge highlights into alpha=0 and costs an extra FBO pass.
        Item {
            id: occlusionLayer
            anchors.fill: parent
            opacity: root.occlusionShouldShow ? 1.0 : 0.0
            visible: root.occlusionShouldShow || opacity > 0.001

            Image {
                id: fgWallpaperSource
                anchors.fill: parent
                source: (root.occlusionMode && !root._reloadingResources) ? Paths.toFileUrl(root.wallpaperPath) : ""
                fillMode: Image.PreserveAspectCrop
                sourceSize: Qt.size(Math.max(1, root.textureWidth), Math.max(1, root.textureHeight))
                cache: true
                asynchronous: true
                smooth: true
                visible: false
            }

            Image {
                id: fgMaskSource
                anchors.fill: parent
                source: (root.occlusionMode && !root._reloadingResources) ? Paths.toFileUrl(root.maskPath) : ""
                fillMode: Image.PreserveAspectCrop
                sourceSize: Qt.size(Math.max(1, root.textureWidth), Math.max(1, root.textureHeight))
                cache: true
                asynchronous: true
                smooth: true
                visible: false
            }

            Loader {
                id: fgShaderLoader
                x: root.subRect.x * parent.width
                y: root.subRect.y * parent.height
                width: root.subRect.z * parent.width
                height: root.subRect.w * parent.height
                active: root.occlusionImagesReady && !root._reloadingResources && width > 0 && height > 0 && !!Window.window
                sourceComponent: Component {
                    ShaderEffect {
                        anchors.fill: parent
                        property var source: fgWallpaperSource
                        property var maskSource: fgMaskSource
                        property vector2d cropScale: Qt.vector2d(root.cropX, root.cropY)
                        property vector4d subRect: root.subRect
                        fragmentShader: Qt.resolvedUrl("../Shaders/qsb/masked_foreground.frag.qsb")
                    }
                }
            }
        }

        Loader {
            id: spatial3dLoader
            anchors.fill: parent
            active: root.active && root.hasSpatial && root.wallpaperPath !== "" && !root._reloadingResources
            source: active ? "WallpaperSpatial3DScene.qml" : ""
            opacity: root.spatialInputActive ? 1.0 : 0.0
            visible: root.spatialInputActive || opacity > 0.001

            onLoaded: {
                item.active = true;
                item.sceneLayer = "foreground";
                item.sourcePath = Qt.binding(() => root.wallpaperPath);
                item.backgroundPath = Qt.binding(() => root.depthController?.spatialBackgroundPath ?? "");
                item.mattePath = Qt.binding(() => root.depthController?.spatialMattePath ?? "");
                item.depthPath = Qt.binding(() => root.depthController?.spatialDepthPath ?? "");
                item.pointerX = Qt.binding(() => root.spatialPointer.x);
                item.pointerY = Qt.binding(() => root.spatialPointer.y);
                item.travel = Qt.binding(() => root.depthController?.spatialTravel ?? 0.03);
            }
        }

        Loader {
            id: spatialShaderLoader
            anchors.fill: parent
            active: root.active && root.hasSpatial && spatial3dLoader.status === Loader.Error
            opacity: root.spatialInputActive ? 1.0 : 0.0
            visible: root.spatialInputActive || opacity > 0.001

            sourceComponent: Component {
                WallpaperSpatialScene {
                    active: true
                    sceneLayer: "foreground"
                    sourcePath: root.wallpaperPath
                    backgroundPath: root.depthController?.spatialBackgroundPath ?? ""
                    foregroundPath: root.depthController?.spatialForegroundPath ?? ""
                    mattePath: root.depthController?.spatialMattePath ?? ""
                    influencePath: root.depthController?.spatialInfluencePath ?? ""
                    depthPath: root.depthController?.spatialDepthPath ?? ""
                    pointerX: root.spatialPointer.x
                    pointerY: root.spatialPointer.y
                    travel: root.depthController?.spatialTravel ?? 0.03
                }
            }
        }
    }
}
