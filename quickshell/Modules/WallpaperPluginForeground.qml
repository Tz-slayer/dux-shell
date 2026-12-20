pragma ComponentBehavior: Bound

import QtQuick
import qs.Services
import "../Common/WidgetZOrder.js" as WidgetZOrder

// Registers logical wallpaper foreground layers with BackgroundLayerHost so Edit Widgets can
// interleave desktop widgets between them, and spawns coalesced slice windows only for
// intervals that actually sit above visible background widgets.
Item {
    id: root

    required property var screenData
    property var wallpaperWindow: null
    property bool wallpaperWindowVisible: false
    property string pluginId: ""
    property var stackLayers: []
    property Component foregroundSliceComponent: null
    property bool inOverview: false

    readonly property string screenName: screenData?.name ?? ""

    readonly property var resolvedLayers: {
        if (!screenName || !stackLayers || !stackLayers.length)
            return [];
        const pid = pluginId || "plugin";
        const out = [];
        for (let i = 0; i < stackLayers.length; ++i) {
            const entry = stackLayers[i];
            if (!entry || !entry.id)
                continue;
            const role = entry.defaultRole === "back" ? "back" : "front";
            out.push({
                id: String(entry.id),
                title: String(entry.title || entry.id),
                defaultRole: role,
                stackId: "wallpaper:" + pid + ":" + entry.id,
                surfaceKey: "wp-layer:" + screenName + ":" + pid + ":" + entry.id
            });
        }
        return out;
    }

    readonly property var bgStackOrder: BackgroundLayerHost.orderedBackgroundStack
    readonly property var bgZMap: BackgroundLayerHost.backgroundZMap
    readonly property var visibleBgWidgetIds: BackgroundLayerHost.visibleBackgroundWidgetIds(screenName)

    readonly property var _nextCoalesced: WidgetZOrder.coalesceWallpaperLayers(
        bgStackOrder,
        bgZMap,
        resolvedLayers,
        visibleBgWidgetIds,
        inOverview
    )

    property var splitStackLayerIds: []
    property var activeSlices: []
    property string _targetSig: ""
    property string _activeSlicesSig: ""
    property var _pendingCoalesced: ({ splitLayerIds: [], slices: [] })
    property string _phase: "idle"
    property int _hostSwapsRemaining: 0

    function _allSlicesCommitted() {
        if (activeSlices.length === 0 || sliceRepeater.count !== activeSlices.length)
            return false;
        for (let i = 0; i < sliceRepeater.count; ++i) {
            const loader = sliceRepeater.itemAt(i);
            if (!loader || !loader.item || !loader.item.committed)
                return false;
        }
        return true;
    }

    function _clearSlices() {
        handoffTimer.stop();
        _hostSwapsRemaining = 0;
        _activeSlicesSig = "";
        activeSlices = [];
        _phase = "idle";
        syncTimer.restart();
    }

    function _checkSliceCommits() {
        if (_phase !== "waitingSliceCommit")
            return;
        if (!_allSlicesCommitted())
            return;
        handoffTimer.stop();
        splitStackLayerIds = _pendingCoalesced.splitLayerIds;
        _phase = "idle";
        syncTimer.restart();
    }

    function _finishHostCommit() {
        if (_phase !== "waitingHostCommit")
            return;
        _clearSlices();
    }

    function _reconcileTransition() {
        handoffTimer.stop();
        _hostSwapsRemaining = 0;

        const next = _pendingCoalesced;
        if (next.slices.length > 0) {
            const nextSlicesSig = JSON.stringify(next.slices);
            if (nextSlicesSig === _activeSlicesSig && _allSlicesCommitted()) {
                splitStackLayerIds = next.splitLayerIds;
                _phase = "idle";
                syncTimer.restart();
                return;
            }
            _phase = "waitingSliceCommit";
            if (nextSlicesSig !== _activeSlicesSig) {
                _activeSlicesSig = nextSlicesSig;
                activeSlices = next.slices;
            }
            handoffTimer.restart();
            Qt.callLater(_checkSliceCommits);
            return;
        }

        // Restore full layers onto the base wallpaper surface before tearing down overlay slices.
        splitStackLayerIds = next.splitLayerIds;
        if (activeSlices.length === 0 || !wallpaperWindow || !wallpaperWindowVisible || !_allSlicesCommitted()) {
            _clearSlices();
            return;
        }
        _phase = "waitingHostCommit";
        _hostSwapsRemaining = 2;
        wallpaperWindow.update();
        handoffTimer.restart();
    }

    function _applyCoalesced() {
        const next = _nextCoalesced;
        const sig = JSON.stringify(next);
        if (sig === _targetSig)
            return;
        _targetSig = sig;
        _pendingCoalesced = next;
        _reconcileTransition();
    }

    on_NextCoalescedChanged: _applyCoalesced()

    property var _registeredKeys: []

    function _syncRegistration() {
        const nextKeys = [];
        const splitSet = new Set(splitStackLayerIds);
        const w = screenData?.width ?? 0;
        const h = screenData?.height ?? 0;

        for (let i = 0; i < resolvedLayers.length; ++i) {
            const layer = resolvedLayers[i];
            nextKeys.push(layer.surfaceKey);
            const activeSlice = !root.inOverview && splitSet.has(layer.id);
            const resolvedZ = BackgroundLayerHost.stackZFor(layer.stackId, 500 + (resolvedLayers.length - i));
            BackgroundLayerHost.registerSurface(layer.surfaceKey, {
                screenName: root.screenName,
                layer: "background",
                hostKind: BackgroundLayerHost.supported ? "subsurface" : "panel",
                kind: "plugin",
                stackId: layer.stackId,
                defaultRole: layer.defaultRole,
                instanceId: "",
                title: layer.title,
                namespace: BackgroundLayerHost.supported ? "dms:background" : ("dms:" + layer.stackId),
                z: BackgroundLayerHost.supported ? resolvedZ : 0,
                x: 0,
                y: 0,
                width: w,
                height: h,
                visible: activeSlice,
                backingVisible: activeSlice
            });
        }

        const nextSet = new Set(nextKeys);
        for (let i = 0; i < _registeredKeys.length; ++i) {
            const oldKey = _registeredKeys[i];
            if (!nextSet.has(oldKey))
                BackgroundLayerHost.unregisterSurface(oldKey);
        }
        _registeredKeys = nextKeys;
    }

    Timer {
        id: syncTimer
        interval: 0
        onTriggered: root._syncRegistration()
    }

    onResolvedLayersChanged: syncTimer.restart()
    onBgZMapChanged: syncTimer.restart()
    onInOverviewChanged: syncTimer.restart()

    Component.onCompleted: {
        _applyCoalesced();
        syncTimer.restart();
    }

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
        for (let i = 0; i < _registeredKeys.length; ++i)
            BackgroundLayerHost.unregisterSurface(_registeredKeys[i]);
        _registeredKeys = [];
    }

    Timer {
        id: handoffTimer
        interval: 150
        repeat: false
        onTriggered: {
            if (root._phase === "waitingSliceCommit") {
                root.splitStackLayerIds = root._pendingCoalesced.splitLayerIds;
                root._phase = "idle";
                syncTimer.restart();
                return;
            }
            if (root._phase === "waitingHostCommit")
                root._finishHostCommit();
        }
    }

    Connections {
        target: root.wallpaperWindow
        enabled: root.wallpaperWindow !== null && root._phase === "waitingHostCommit" && root._hostSwapsRemaining > 0
        function onFrameSwapped() {
            root._hostSwapsRemaining = Math.max(0, root._hostSwapsRemaining - 1);
            if (root._hostSwapsRemaining === 0)
                root._finishHostCommit();
            else
                root.wallpaperWindow?.update();
        }
    }

    Repeater {
        id: sliceRepeater
        model: root.foregroundSliceComponent ? root.activeSlices : []

        delegate: Loader {
            id: sliceWindowLoader
            required property var modelData
            required property int index

            readonly property bool sliceCommitted: item ? item.committed : false
            onSliceCommittedChanged: root._checkSliceCommits()

            active: true
            asynchronous: false
            source: BackgroundLayerHost.supported
                ? Qt.resolvedUrl("WallpaperPluginForegroundSubsurface.qml")
                : Qt.resolvedUrl("WallpaperPluginForegroundPanel.qml")

            function syncProps() {
                if (!item)
                    return;
                item.screenData = Qt.binding(() => root.screenData);
                item.layerIds = Qt.binding(() => sliceWindowLoader.modelData.layerIds);
                item.sliceComponent = Qt.binding(() => root.foregroundSliceComponent);
                item.stackZ = Qt.binding(() => sliceWindowLoader.modelData.z);
                item.sliceVisible = Qt.binding(() => root.activeSlices.length > 0);
            }

            onLoaded: syncProps()
        }
    }
}
