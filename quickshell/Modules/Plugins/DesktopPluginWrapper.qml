pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Common
import qs.Services
import "DesktopOverviewEffects.js" as OverviewEffects
import qs.Widgets

Item {
    id: root

    required property string pluginId
    required property var screen

    property string instanceId: ""
    property var instanceData: null
    property bool widgetEnabled: true
    property real widgetZ: 0
    readonly property bool editingOnThisScreen: DesktopWidgetRegistry.isEditingScreen(root.screen)

    readonly property string configuredLayer: {
        const raw = instanceData?.config?.layer;
        if (raw === "wallpaper")
            return "background";
        if (raw === "background" || raw === "bottom" || raw === "overlay")
            return raw;
        return (instanceData?.config?.showOnOverlay ?? false) ? "overlay" : "bottom";
    }
    readonly property bool showOnOverlay: configuredLayer === "overlay"
    readonly property bool showOnOverview: instanceData?.config?.showOnOverview ?? false
    readonly property bool showOnOverviewOnly: instanceData?.config?.showOnOverviewOnly ?? false
    readonly property bool overviewActive: CompositorService.inOverview
    readonly property bool allowedInOverview: overviewActive ? (showOnOverview || showOnOverviewOnly) : !showOnOverviewOnly
    readonly property bool animationsEnabled: !Theme.reduceMotion
    readonly property var overviewEffect: OverviewEffects.getEffect(SettingsData.desktopWidgetOverviewAnimation)
    readonly property bool useShaderEffect: overviewEffect.shader !== ""
    readonly property bool clickThrough: instanceData?.config?.clickThrough ?? false

    property real overviewProgress: allowedInOverview ? 0 : 1
    property real shaderSeedX: 0.5
    property real shaderSeedY: 0.5
    property bool _lastEnter: allowedInOverview
    property bool _initialized: false
    readonly property bool overviewHidden: !allowedInOverview && overviewProgress >= 0.999
    // Unmapping with the widget still in the last buffer leaves a stale image in
    // Hyprland's blur cache behind transparent tiled windows (#2955), so hide the
    // content, present a transparent frame, then unmap.
    readonly property bool contentShowing: widgetEnabled && content.activeComponent !== null && !overviewHidden
    property bool surfaceLingering: false
    property bool awaitingFrame: false

    function settlePendingFrame() {
        if (!awaitingFrame)
            return;
        awaitingFrame = false;
        DesktopWidgetRegistry.pendingRestores = Math.max(0, DesktopWidgetRegistry.pendingRestores - 1);
    }

    readonly property bool elevatedForOverview: (root.overviewActive || (!root.allowedInOverview && root.contentShowing)) && (root.showOnOverview || root.showOnOverviewOnly)
    readonly property bool useSubsurfaceHost: BackgroundLayerHost.supported && configuredLayer === "background" && !elevatedForOverview
    readonly property var activeWindow: useSubsurfaceHost ? subsurfaceLoader.item : panelWindowLoader.item
    readonly property Item activeContentHost: (activeWindow?.contentItem) ?? fallbackHost
    readonly property real resolvedWidgetZ: useSubsurfaceHost ? BackgroundLayerHost.stackZFor(root.instanceId || root.pluginId, root.widgetZ) : root.widgetZ
    readonly property string surfaceKey: {
        const scr = root.screen?.name ?? "";
        const id = root.instanceId || root.pluginId;
        return (scr && id) ? ("widget:" + scr + ":" + id) : "";
    }
    readonly property string effectiveLayer: root.elevatedForOverview ? "overlay" : root.configuredLayer
    readonly property string effectiveNamespace: root.useSubsurfaceHost ? "dms:background" : ("dms:desktop-widget:" + root.pluginId + (root.instanceId ? ":" + root.instanceId : ""))
    readonly property var surfaceSnapshot: {
        const scr = root.screen?.name ?? "";
        if (!scr || !surfaceKey)
            return null;
        return {
            screenName: scr,
            layer: root.effectiveLayer,
            hostKind: root.useSubsurfaceHost ? "subsurface" : "panel",
            kind: "widget",
            instanceId: root.instanceId,
            title: DesktopWidgetRegistry.instanceDisplayName(root.instanceData) || root.pluginId,
            namespace: root.effectiveNamespace,
            z: root.useSubsurfaceHost ? root.resolvedWidgetZ : 0,
            x: Math.round(geometry.widgetX),
            y: Math.round(geometry.widgetY),
            width: Math.round(geometry.widgetWidth),
            height: Math.round(geometry.widgetHeight),
            visible: root.contentShowing || root.surfaceLingering,
            backingVisible: !!(root.activeWindow?.backingWindowVisible)
        };
    }

    readonly property string metricsKey: root.instanceId ? ((root.screen?.name ?? "") + ":" + root.instanceId) : ""
    readonly property var liveMetricsSnapshot: (!content.item) ? null : ({
        minWidth: content.contentMinWidth,
        minHeight: content.contentMinHeight,
        forceSquare: content.contentForceSquare,
        aspectRatio: content.contentAspectRatio,
        resizable: content.contentResizable,
        supportsSpatialQuad: content.contentSupportsSpatialQuad,
        spatialQuadPreview: content.contentSpatialQuadPreview,
        spatialEditMode: content.contentSpatialEditMode,
        spatialCubePreview: content.contentSpatialCubePreview,
        defaultWidth: content.contentDefaultWidth,
        defaultHeight: content.contentDefaultHeight
    })

    onLiveMetricsSnapshotChanged: {
        if (metricsKey && liveMetricsSnapshot)
            DesktopWidgetRegistry.setLiveWidgetMetrics(metricsKey, liveMetricsSnapshot);
    }

    onSurfaceSnapshotChanged: {
        if (surfaceKey && surfaceSnapshot)
            BackgroundLayerHost.registerSurface(surfaceKey, surfaceSnapshot);
    }

    Component.onCompleted: {
        overviewProgress = allowedInOverview ? 0 : 1;
        _initialized = true;
        if (surfaceKey && surfaceSnapshot)
            BackgroundLayerHost.registerSurface(surfaceKey, surfaceSnapshot);
        if (metricsKey && liveMetricsSnapshot)
            DesktopWidgetRegistry.setLiveWidgetMetrics(metricsKey, liveMetricsSnapshot);
    }

    Component.onDestruction: {
        settlePendingFrame();
        if (surfaceKey)
            BackgroundLayerHost.unregisterSurface(surfaceKey);
        if (metricsKey)
            DesktopWidgetRegistry.clearLiveWidgetMetrics(metricsKey);
    }

    NumberAnimation {
        id: overviewAnim
        target: root
        property: "overviewProgress"
    }

    onAllowedInOverviewChanged: {
        if (!_initialized || !animationsEnabled || !widgetEnabled || content.activeComponent === null) {
            overviewAnim.stop();
            overviewProgress = allowedInOverview ? 0 : 1;
            return;
        }
        if (!allowedInOverview && root.useSubsurfaceHost && BackgroundLayerHost.hasOccludingPluginAbove(root.screen?.name ?? "", root.resolvedWidgetZ)) {
            overviewAnim.stop();
            overviewProgress = 1;
            return;
        }
        _lastEnter = allowedInOverview;
        if (useShaderEffect) {
            shaderSeedX = Math.random();
            shaderSeedY = Math.random();
        }
        overviewAnim.stop();
        overviewAnim.to = allowedInOverview ? 0 : 1;
        overviewAnim.duration = allowedInOverview ? overviewEffect.enterMs : overviewEffect.exitMs;
        if (overviewEffect.useBezier) {
            overviewAnim.easing.type = Easing.BezierSpline;
            overviewAnim.easing.bezierCurve = allowedInOverview ? Theme.expressiveCurves.expressiveEffects : Theme.expressiveCurves.expressiveFastEffects;
        } else {
            overviewAnim.easing.type = Easing.Linear;
        }
        overviewAnim.start();
    }

    onWidgetEnabledChanged: {
        if (!widgetEnabled) {
            overviewAnim.stop();
            overviewProgress = allowedInOverview ? 0 : 1;
        }
    }

    onContentShowingChanged: {
        if (contentShowing) {
            lingerTimer.stop();
            surfaceLingering = false;
            if (DesktopWidgetRegistry.restoring && !awaitingFrame && !frameGate.ready) {
                awaitingFrame = true;
                DesktopWidgetRegistry.pendingRestores += 1;
            }
            return;
        }
        settlePendingFrame();
        surfaceLingering = true;
        lingerTimer.restart();
    }

    Timer {
        id: lingerTimer
        interval: Timing.settleShort
        onTriggered: root.surfaceLingering = false
    }

    DesktopWidgetGeometry {
        id: geometry
        instanceId: root.instanceId
        instanceData: root.instanceData
        screen: root.screen
        minWidth: content.contentMinWidth
        minHeight: content.contentMinHeight
        forceSquare: content.contentForceSquare
        aspectRatio: content.contentAspectRatio
    }

    Item {
        id: fallbackHost
        visible: false
    }

    Loader {
        id: subsurfaceLoader
        asynchronous: false
        active: root.useSubsurfaceHost
        source: active ? Qt.resolvedUrl("DesktopWidgetSubsurfaceWindow.qml") : ""
    }

    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "parentWindow"
        value: BackgroundLayerHost.windowForScreen(root.screen?.name ?? "")
    }
    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "visible"
        value: root.contentShowing || root.surfaceLingering
    }
    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "clickThrough"
        value: root.clickThrough || !root.allowedInOverview || overviewAnim.running || root.editingOnThisScreen
    }
    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "x"
        value: geometry.widgetX
    }
    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "y"
        value: geometry.widgetY
    }
    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "z"
        value: root.resolvedWidgetZ
    }
    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "implicitWidth"
        value: geometry.widgetWidth
    }
    Binding {
        when: subsurfaceLoader.item !== null
        target: subsurfaceLoader.item
        property: "implicitHeight"
        value: geometry.widgetHeight
    }

    Loader {
        id: panelWindowLoader
        asynchronous: false
        active: !root.useSubsurfaceHost

        sourceComponent: PanelWindow {
            id: widgetWindow
            screen: root.screen
            visible: root.contentShowing || root.surfaceLingering
            color: "transparent"

            Region {
                id: emptyMask
            }

            mask: (root.clickThrough || !root.allowedInOverview || overviewAnim.running || root.editingOnThisScreen) ? emptyMask : null

            WlrLayershell.namespace: "dms:desktop-widget:" + root.pluginId + (root.instanceId ? ":" + root.instanceId : "")
            WlrLayershell.layer: {
                if (root.elevatedForOverview)
                    return WlrLayer.Overlay;
                switch (root.configuredLayer) {
                case "background":
                    return WlrLayer.Background;
                case "overlay":
                    return WlrLayer.Overlay;
                case "bottom":
                default:
                    return WlrLayer.Bottom;
                }
            }
            WlrLayershell.exclusionMode: ExclusionMode.Ignore
            WlrLayershell.keyboardFocus: {
                if (PopoutManager.screenshotActive)
                    return WlrKeyboardFocus.None;
                if (content.acceptsKeyboardFocus)
                    return WlrKeyboardFocus.OnDemand;
                return WlrKeyboardFocus.None;
            }

            anchors {
                left: true
                top: true
            }

            WlrLayershell.margins {
                left: geometry.widgetX
                top: geometry.widgetY
            }

            implicitWidth: geometry.widgetWidth
            implicitHeight: geometry.widgetHeight
        }
    }

    Item {
        id: motionStage

        parent: root.activeContentHost
        anchors.fill: parent
        transformOrigin: Item.Center
        scale: root.useShaderEffect ? 1 : (1 - 0.06 * root.overviewProgress)
        opacity: root.useShaderEffect ? 1 : (1 - root.overviewProgress)

        MouseArea {
            anchors.fill: parent
            enabled: CompositorService.desktopContextMenuEnabled && root.allowedInOverview && !overviewAnim.running && !root.editingOnThisScreen
            acceptedButtons: Qt.RightButton
            onClicked: mouse => PopoutService.desktopMenu()?.openForWidget(root.screen, geometry.widgetX + mouse.x, geometry.widgetY + mouse.y, root.instanceId)
        }

        DesktopWidgetContent {
            id: content
            readonly property bool shaderActive: root.useShaderEffect && (overviewAnim.running || (root.overviewProgress > 0.0001 && root.overviewProgress < 0.9999))

            anchors.fill: parent
            active: root.widgetEnabled
            visible: root.contentShowing
            pluginId: root.pluginId
            instanceId: root.instanceId
            instanceData: root.instanceData
            screen: root.screen
            geometry: geometry
            editMode: root.editingOnThisScreen
            layer.enabled: shaderActive
            layer.effect: shaderActive ? overviewShaderEffect : null
        }

        Component {
            id: overviewShaderEffect

            ShaderEffect {
                property real progress: root.overviewProgress
                property real forOpening: root._lastEnter ? 1 : 0
                property real widgetWidth: content.width
                property real widgetHeight: content.height
                property real seedX: root.shaderSeedX
                property real seedY: root.shaderSeedY
                fragmentShader: root.overviewEffect.shader ? Qt.resolvedUrl("../../Shaders/qsb/" + root.overviewEffect.shader) : ""
            }
        }

        SurfaceFrameGate {
            id: frameGate
            surfaceVisible: root.contentShowing
            onReadyChanged: {
                if (ready)
                    root.settlePendingFrame();
            }
        }
    }
}
