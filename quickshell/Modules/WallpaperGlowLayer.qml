pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Services

// Coordinates per-screen wallpaper glow mask textures and hosts the surface in
// dms:background (SubsurfaceWindow) or PanelWindow fallback.
Item {
    id: root

    required property var screenData
    required property string wallpaperPath

    readonly property string screenName: screenData?.name ?? ""
    readonly property string imagePath: {
        const p = wallpaperPath || "";
        return p.startsWith("file://") ? decodeURIComponent(p.substring(7)) : p;
    }
    readonly property bool imageUsable: imagePath !== "" && !imagePath.startsWith("#")
    readonly property string maskKey: WallpaperGlowService.maskKeyFor(imagePath)
    readonly property var mask: WallpaperGlowService.maskFor(imagePath)
    readonly property int fillMode: {
        const m = Theme.getFillMode(SessionData.getMonitorWallpaperFillMode(screenName));
        if (m === Image.Stretch)
            return 0;
        if (m === Image.PreserveAspectFit)
            return 1;
        return 2;
    }

    readonly property alias coreTex: coreImage
    readonly property alias infoTex: infoImage
    readonly property alias distTex: distImage
    readonly property alias colorTex: colorImage

    property bool _readyCounted: false
    property bool _visibleCounted: false

    function syncMask() {
        if (SettingsData.wallpaperGlowEnabled && imageUsable)
            WallpaperGlowService.requestMask(imagePath);
    }

    onMaskKeyChanged: syncMask()
    Component.onCompleted: syncMask()

    Connections {
        target: WallpaperGlowService
        function onGlowEnabledChanged() {
            root.syncMask();
        }
    }

    Component.onDestruction: {
        if (_readyCounted)
            WallpaperGlowService.addReadyConsumer(-1);
        if (_visibleCounted)
            WallpaperGlowService.addVisibleConsumer(-1);
    }

    readonly property bool texturesReady: mask !== null
        && coreImage.status === Image.Ready
        && infoImage.status === Image.Ready
        && distImage.status === Image.Ready
        && (WallpaperGlowService.colorChoice === "accent" || !mask?.colors || colorImage.status === Image.Ready)

    readonly property bool shown: SettingsData.wallpaperGlowEnabled
        && texturesReady
        && !WallpaperGlowService.inOverview
        && (WallpaperGlowService.audioRunning || WallpaperGlowService.idleMode !== "off")

    onTexturesReadyChanged: {
        if (texturesReady === _readyCounted)
            return;
        _readyCounted = texturesReady;
        WallpaperGlowService.addReadyConsumer(texturesReady ? 1 : -1);
    }

    onShownChanged: {
        if (shown === _visibleCounted)
            return;
        _visibleCounted = shown;
        WallpaperGlowService.addVisibleConsumer(shown ? 1 : -1);
    }

    Image {
        id: coreImage
        visible: false
        smooth: true
        asynchronous: true
        cache: false
        source: root.mask?.core ? ("file://" + root.mask.core) : ""
    }

    Image {
        id: infoImage
        visible: false
        smooth: true
        asynchronous: true
        cache: false
        source: root.mask?.info ? ("file://" + root.mask.info) : ""
    }

    Image {
        id: distImage
        visible: false
        smooth: true
        asynchronous: true
        cache: false
        source: root.mask?.dist ? ("file://" + root.mask.dist) : ""
    }

    Image {
        id: colorImage
        visible: false
        smooth: true
        asynchronous: true
        cache: false
        source: (root.mask?.colors && WallpaperGlowService.colorChoice !== "accent") ? ("file://" + root.mask.colors) : ""
    }

    Loader {
        id: windowLoader
        active: root.screenData !== null

        Component.onCompleted: {
            const url = BackgroundLayerHost.supported
                ? Qt.resolvedUrl("WallpaperGlowSubsurfaceWindow.qml")
                : Qt.resolvedUrl("WallpaperGlowPanelWindow.qml");
            setSource(url, {
                "screenData": Qt.binding(() => root.screenData),
                "glowController": root
            });
        }
    }
}
