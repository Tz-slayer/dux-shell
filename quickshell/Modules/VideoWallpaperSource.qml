pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Widgets
import qs.Services

// Concrete WallpaperSourceBase for video wallpapers (VideoWallpaperLayer + extracted still frame fallback).
// Pauses playback cleanly in Overview and disables static depth/glow overlays.
WallpaperSourceBase {
    id: root

    readonly property var log: Log.scoped("VideoWallpaperSource")

    readonly property string stillFramePath: VideoWallpaperService.imageFor(rawSource)
    readonly property bool framePending: VideoWallpaperService.framePending(rawSource)
    readonly property bool showsBackdrop: (!stillFramePath && !framePending) || stillImage.status === Image.Error

    resolvedPath: stillFramePath
    overviewBackdropPath: stillFramePath
    paletteSourcePath: stillFramePath
    paletteSourcePending: framePending
    allowsDepthEffects: false
    pausesOnFullscreen: true
    wantsBlurOverlay: stillFramePath !== "" || (videoLoader.item?.shown ?? false) || showsBackdrop
    holdsProfileSwitch: ConfigProfileService.switching && framePending
    contentReady: !framePending && (!stillFramePath || stillImage.status === Image.Ready || stillImage.status === Image.Error)
    blurCaptureTarget: root

    function updateOverviewState(inOverview, blurActive) {
        invalidate();
    }

    readonly property color themePrimary: Theme.primary
    readonly property color themeBackground: Theme.background
    onThemePrimaryChanged: {
        if (showsBackdrop)
            invalidate();
    }
    onThemeBackgroundChanged: {
        if (showsBackdrop)
            invalidate();
    }

    Loader {
        id: backdropLoader
        anchors.fill: parent
        active: root.showsBackdrop
        asynchronous: true

        sourceComponent: DBackdrop {
            screenName: root.screenName
            onInvalidated: root.invalidate()
        }
    }

    Image {
        id: stillImage
        anchors.fill: parent
        visible: status === Image.Ready
        asynchronous: true
        retainWhileLoading: true
        smooth: true
        cache: true
        sourceSize: Qt.size(root.textureWidth, root.textureHeight)
        fillMode: Theme.getFillMode(root.fillMode)
        source: root.stillFramePath ? (root.stillFramePath.startsWith("file://") ? root.stillFramePath : root.encodeFileUrl(root.stillFramePath)) : ""
        onStatusChanged: root.invalidate()
    }

    Loader {
        id: videoLoader
        anchors.fill: parent
        active: true
        // By url, so without QtMultimedia only this layer fails and the still frame stays.
        source: "VideoWallpaperLayer.qml"
        onStatusChanged: {
            if (status === Loader.Error)
                root.log.warn("QtMultimedia not available, video wallpapers show their still frame");
        }

        Binding {
            target: videoLoader.item
            property: "screenName"
            value: root.screenName
            when: videoLoader.item !== null
        }

        Binding {
            target: videoLoader.item
            property: "wantedSource"
            value: root.rawSource
            when: videoLoader.item !== null
        }

        Binding {
            target: videoLoader.item
            property: "fillMode"
            value: root.fillMode
            when: videoLoader.item !== null
        }

        Binding {
            target: videoLoader.item
            property: "settled"
            value: !root.framePending
            when: videoLoader.item !== null
        }

        Binding {
            target: videoLoader.item
            property: "shouldPlay"
            value: root.playbackAllowed
            when: videoLoader.item !== null
        }
    }
}
