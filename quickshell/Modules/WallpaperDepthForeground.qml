pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Services

Item {
    id: root

    required property var screenData
    required property var depthController
    property string wallpaperPath: ""
    property real screenScale: 1
    property bool transitioning: false
    property bool scrolling: false
    property bool overviewBlurActive: false

    property bool _keepOcclusionAcrossOverview: false
    onOverviewBlurActiveChanged: {
        if (overviewBlurActive)
            _keepOcclusionAcrossOverview = hasBackgroundWidgets;
        else
            _keepOcclusionAcrossOverview = false;
    }

    readonly property string screenName: screenData?.name ?? ""
    readonly property string stackId: "dms:depth-foreground"
    readonly property string surfaceKey: screenName ? ("depth-fg:" + screenName) : ""
    readonly property bool hasBackgroundWidgets: {
        void BackgroundLayerHost.surfaceRevision;
        return screenName ? BackgroundLayerHost.hasVisibleBackgroundWidget(screenName) : false;
    }
    readonly property bool active: {
        if (!depthController || !screenName)
            return false;
        if (depthController.hasSpatial)
            return true;
        return depthController.occlusionOn && depthController.maskPath !== ""
            && (hasBackgroundWidgets || (overviewBlurActive && _keepOcclusionAcrossOverview));
    }
    readonly property real resolvedZ: BackgroundLayerHost.supported ? BackgroundLayerHost.stackZFor(stackId, 500) : 500
    readonly property var surfaceSnapshot: {
        if (!active || !screenName)
            return null;
        const win = fgWindowLoader.item;
        return {
            screenName: screenName,
            layer: "background",
            hostKind: BackgroundLayerHost.supported ? "subsurface" : "panel",
            kind: "plugin",
            stackId: stackId,
            defaultRole: "front",
            instanceId: "",
            title: I18n.tr("Wallpaper foreground"),
            namespace: BackgroundLayerHost.supported ? "dms:background" : "dms:depth-foreground",
            z: BackgroundLayerHost.supported ? resolvedZ : 0,
            x: 0,
            y: 0,
            width: win?.width || (screenData?.width ?? 0),
            height: win?.height || (screenData?.height ?? 0),
            visible: !!(win?.contentVisible),
            backingVisible: !!(win?.backingWindowVisible)
        };
    }

    Timer {
        id: syncTimer
        interval: 0
        onTriggered: root._syncRegistration()
    }

    function _syncRegistration() {
        if (!surfaceKey)
            return;
        if (surfaceSnapshot)
            BackgroundLayerHost.registerSurface(surfaceKey, surfaceSnapshot);
        else
            BackgroundLayerHost.unregisterSurface(surfaceKey);
    }

    onSurfaceSnapshotChanged: syncTimer.restart()

    Component.onCompleted: syncTimer.restart()

    Connections {
        target: IdleService
        function onMonitorsOffChanged() {
            if (!IdleService.monitorsOff)
                syncTimer.restart();
        }
        function onIsShellLockedChanged() {
            if (!IdleService.isShellLocked)
                syncTimer.restart();
        }
    }

    Component.onDestruction: {
        syncTimer.stop();
        if (surfaceKey)
            BackgroundLayerHost.unregisterSurface(surfaceKey);
    }

    Loader {
        id: fgWindowLoader
        active: root.active
        asynchronous: false
        source: active
            ? (BackgroundLayerHost.supported
                ? Qt.resolvedUrl("WallpaperDepthForegroundSubsurface.qml")
                : Qt.resolvedUrl("WallpaperDepthForegroundPanel.qml"))
            : ""

        onLoaded: syncProps()

        function syncProps() {
            if (!item)
                return;
            item.screenData = Qt.binding(() => root.screenData);
            item.depthController = Qt.binding(() => root.depthController);
            item.wallpaperPath = Qt.binding(() => root.wallpaperPath);
            item.screenScale = Qt.binding(() => root.screenScale);
            item.transitioning = Qt.binding(() => root.transitioning);
            item.scrolling = Qt.binding(() => root.scrolling);
            item.overviewBlurActive = Qt.binding(() => root.overviewBlurActive);
            item.active = Qt.binding(() => root.active);
            item.stackZ = Qt.binding(() => root.resolvedZ);
        }
    }
}
