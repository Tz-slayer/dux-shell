pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import Quickshell
import qs.Common
import qs.Services
import "../Common/WallpaperFormats.js" as WallpaperFormats

// Host arbiter per screen: selects the active WallpaperSourceBase subclass (plugin, video, static),
// computes shared output geometry/overview/pause state, and applies the single Overview blur pass.
Item {
    id: root

    required property var modelData
    required property var hostWindow
    required property var seenScreens
    property bool desktopMenuOnWallpaper: false
    property var depthController: null
    property bool spatialInputActive: false

    readonly property var log: Log.scoped("WallpaperBackground")
    readonly property string screenName: modelData?.name ?? ""
    readonly property var backingWindow: Window.window

    readonly property int maxTextureSize: 8192
    property real screenScale: 1
    readonly property int textureWidth: Math.min(Math.round((modelData?.width ?? 0) * screenScale), maxTextureSize)
    readonly property int textureHeight: Math.min(Math.round((modelData?.height ?? 0) * screenScale), maxTextureSize)

    property string wallpaperSource: screenName ? (SessionData.getMonitorWallpaper(screenName) || "") : ""
    readonly property string monitorFillMode: screenName ? SessionData.getMonitorWallpaperFillMode(screenName) : SettingsData.wallpaperFillMode

    readonly property var wallpaperPluginComponent: PluginService.activeWallpaperComponent
    readonly property string wallpaperPluginId: PluginService.activeWallpaperPluginId
    readonly property bool wallpaperPluginActive: wallpaperPluginComponent !== null
    readonly property bool isVideoSource: !wallpaperPluginActive && WallpaperFormats.isVideo(wallpaperSource)

    // Source arbiter state aggregated from the active WallpaperSourceBase subclass
    readonly property var activeSource: sourceLoader.item
    readonly property bool contentReady: activeSource?.contentReady ?? false
    readonly property bool surfaceBounce: activeSource?.surfaceBounce ?? false
    readonly property string source: activeSource?.resolvedPath ?? ""
    readonly property bool isColorSource: activeSource?.isColorSource ?? false
    readonly property bool allowsDepthEffects: activeSource?.allowsDepthEffects ?? false
    readonly property bool interactive: activeSource?.interactive ?? false
    readonly property bool effectActive: activeSource?.effectActive ?? false
    readonly property bool changePending: activeSource?.changePending ?? false
    readonly property bool transitioning: activeSource?.transitioning ?? false
    readonly property bool effectiveScrolling: activeSource?.effectiveScrolling ?? false
    readonly property var wallpaperPluginItem: wallpaperPluginActive ? activeSource : null
    readonly property var stackLayers: activeSource?.stackLayers ?? []
    readonly property Component foregroundSliceComponent: activeSource?.foregroundSliceComponent ?? null
    property var splitStackLayerIds: []

    readonly property bool inOverview: CompositorService.isNiri && NiriService.inOverview
    readonly property bool overviewBlurActive: inOverview && SettingsData.blurWallpaperOnOverview && (activeSource?.wantsBlurOverlay ?? false)
    readonly property bool fullscreenOnScreen: (activeSource?.pausesOnFullscreen ?? false) && CompositorService.fullscreenToplevelOnScreen(modelData)
    readonly property bool pausedOnBattery: SettingsData.pauseVideoWallpaperOnBattery && BatteryService.batteryAvailable && !BatteryService.isPluggedIn
    readonly property string pluginBackdropPath: wallpaperPluginActive ? (activeSource?.overviewBackdropPath ?? "") : ""
    readonly property string pluginPalettePath: wallpaperPluginActive ? (activeSource?.paletteSourcePath ?? "") : ""
    readonly property string pluginPaletteSeed: wallpaperPluginActive ? (activeSource?.paletteSeedColor ?? "") : ""
    readonly property bool pluginPalettePending: wallpaperPluginActive ? !!(activeSource?.paletteSourcePending) : false

    onPluginBackdropPathChanged: _syncPluginBackdrop()
    onPluginPalettePathChanged: _syncPluginPalette()
    onPluginPaletteSeedChanged: _syncPluginPalette()
    onPluginPalettePendingChanged: _syncPluginPalette()
    onScreenNameChanged: {
        _syncPluginBackdrop();
        _syncPluginPalette();
    }

    function _syncPluginBackdrop() {
        if (screenName)
            PluginService.setWallpaperBackdropPath(screenName, pluginBackdropPath);
    }

    function _syncPluginPalette() {
        if (screenName)
            PluginService.setWallpaperPaletteInfo(screenName, pluginPalettePath, pluginPaletteSeed, pluginPalettePending);
    }

    function _recheckScreenScale() {
        if (!modelData)
            return;
        const newScale = CompositorService.getScreenScale(modelData);
        if (newScale !== root.screenScale) {
            log.info("screen scale corrected for", screenName + ":", root.screenScale, "->", newScale);
            root.screenScale = newScale;
        }
    }

    function _handleOutputRebind() {
        _recheckScreenScale();
        activeSource?.onOutputRebind();
    }

    Component.onCompleted: {
        _recheckScreenScale();
        _syncPluginBackdrop();
        _syncPluginPalette();
    }

    Component.onDestruction: {
        if (screenName) {
            PluginService.setWallpaperBackdropPath(screenName, "");
            PluginService.setWallpaperPaletteInfo(screenName, "", "", false);
        }
    }

    Connections {
        target: SessionData
        enabled: SessionData.perModeWallpaper

        function onIsLightModeChanged() {
            const newSource = root.screenName ? (SessionData.getMonitorWallpaper(root.screenName) || "") : "";
            if (newSource !== root.wallpaperSource)
                root.wallpaperSource = newSource;
        }
    }

    Connections {
        target: Quickshell
        function onScreensChanged() {
            root._handleOutputRebind();
        }
    }

    Connections {
        target: NiriService
        function onDisplayScalesChanged() {
            root._handleOutputRebind();
        }
    }

    Connections {
        target: WlrOutputService
        function onWlrOutputAvailableChanged() {
            root._handleOutputRebind();
        }
    }

    Connections {
        target: CompositorService
        function onRandrDataReady() {
            root._handleOutputRebind();
        }
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.desktopMenuOnWallpaper
        acceptedButtons: Qt.RightButton
        onClicked: mouse => PopoutService.desktopMenu()?.open(root.modelData, mouse.x, mouse.y, false)
    }

    Rectangle {
        anchors.fill: parent
        color: SettingsData.effectiveWallpaperBackgroundColor
    }

    Component {
        id: staticSourceComp

        StaticImageWallpaperSource {
            anchors.fill: parent
            modelData: root.modelData
            hostWindow: root.hostWindow
            seenScreens: root.seenScreens
            rawSource: root.wallpaperSource
            fillMode: root.monitorFillMode
            depthController: root.depthController
            spatialInputActive: root.spatialInputActive
            inOverview: root.inOverview
            overviewBlurActive: root.overviewBlurActive
            fullscreenOnScreen: root.fullscreenOnScreen
            pausedOnBattery: root.pausedOnBattery
            screenScale: root.screenScale
            textureWidth: root.textureWidth
            textureHeight: root.textureHeight
        }
    }

    Component {
        id: videoSourceComp

        VideoWallpaperSource {
            anchors.fill: parent
            modelData: root.modelData
            hostWindow: root.hostWindow
            seenScreens: root.seenScreens
            rawSource: root.wallpaperSource
            fillMode: root.monitorFillMode
            depthController: root.depthController
            spatialInputActive: root.spatialInputActive
            inOverview: root.inOverview
            overviewBlurActive: root.overviewBlurActive
            fullscreenOnScreen: root.fullscreenOnScreen
            pausedOnBattery: root.pausedOnBattery
            screenScale: root.screenScale
            textureWidth: root.textureWidth
            textureHeight: root.textureHeight
        }
    }

    Loader {
        id: sourceLoader
        anchors.fill: parent
        sourceComponent: root.wallpaperPluginActive
            ? root.wallpaperPluginComponent
            : (root.isVideoSource ? videoSourceComp : staticSourceComp)

        Binding {
            target: sourceLoader.item
            property: "pluginId"
            value: root.wallpaperPluginId
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "pluginService"
            value: PluginService
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "modelData"
            value: root.modelData
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "hostWindow"
            value: root.hostWindow
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "seenScreens"
            value: root.seenScreens
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "rawSource"
            value: root.wallpaperSource
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "fillMode"
            value: root.monitorFillMode
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "depthController"
            value: root.depthController
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "spatialInputActive"
            value: root.spatialInputActive
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "inOverview"
            value: root.inOverview
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "overviewBlurActive"
            value: root.overviewBlurActive
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "fullscreenOnScreen"
            value: root.fullscreenOnScreen
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "pausedOnBattery"
            value: root.pausedOnBattery
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "screenScale"
            value: root.screenScale
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "textureWidth"
            value: root.textureWidth
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "textureHeight"
            value: root.textureHeight
            when: sourceLoader.item !== null && root.wallpaperPluginActive
        }

        Binding {
            target: sourceLoader.item
            property: "splitStackLayerIds"
            value: root.splitStackLayerIds
            when: sourceLoader.item !== null && ("splitStackLayerIds" in sourceLoader.item)
        }
    }

    Loader {
        id: overviewBlurLoader
        anchors.fill: parent
        active: root.overviewBlurActive && !!(root.activeSource?.blurCaptureTarget)
        z: 1

        sourceComponent: Item {
            // Composite into an offscreen layer first so blur edges sample the source rather than transparent borders.
            Item {
                id: overviewPreBlur
                anchors.fill: parent
                visible: false
                layer.enabled: true

                ShaderEffectSource {
                    anchors.fill: parent
                    sourceItem: root.activeSource?.blurCaptureTarget ?? null
                    hideSource: false
                    live: true
                    textureSize: Qt.size(root.textureWidth, root.textureHeight)
                }
            }

            MultiEffect {
                anchors.fill: parent
                source: overviewPreBlur
                blurEnabled: true
                blur: 0.8
                blurMax: 75
                autoPaddingEnabled: false
            }
        }
    }
}
