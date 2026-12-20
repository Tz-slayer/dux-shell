pragma ComponentBehavior: Bound

import QtQuick
import qs.Services

// Abstract base class for wallpaper source implementations (static image, video, plugin, external).
// Subclasses assign capability properties without redeclaring them and override updateOverviewState().
Item {
    id: root

    // Host-injected inputs
    property var modelData: null
    property var hostWindow: null
    property var seenScreens: ({})
    property string rawSource: ""
    property string fillMode: "Fill"
    property var depthController: null
    property bool spatialInputActive: false
    property bool inOverview: false
    property bool overviewBlurActive: false
    property bool fullscreenOnScreen: false
    property bool pausedOnBattery: false
    property bool hostVisible: hostWindow?.visible ?? false
    property bool shellLocked: IdleService.isShellLocked
    property bool monitorsOff: IdleService.monitorsOff
    property real screenScale: 1
    property int textureWidth: 0
    property int textureHeight: 0

    // Derived host context
    readonly property string screenName: modelData?.name ?? ""
    readonly property var backingWindow: Window.window
    readonly property bool playbackAllowed: hostVisible && !shellLocked && !monitorsOff && !inOverview && !fullscreenOnScreen && !pausedOnBattery
    readonly property point spatialPointer: WallpaperDepth.spatialPointerFor(screenName)

    // Subclass capabilities & published state (assign without redeclaring 'property')
    property bool contentReady: false
    property bool surfaceBounce: false
    property bool interactive: false
    property bool allowsDepthEffects: false
    property bool wantsBlurOverlay: true
    property bool pausesOnFullscreen: false
    property bool holdsProfileSwitch: false
    property string resolvedPath: ""
    property string overviewBackdropPath: ""
    // Static image path (or #hex seed) used for automatic system theme/matugen color extraction.
    property string paletteSourcePath: ""
    // Explicit #hex seed fallback when no representative image is available yet.
    property string paletteSeedColor: ""
    // True while a representative palette image is still being extracted asynchronously.
    property bool paletteSourcePending: false
    property bool isColorSource: resolvedPath.startsWith("#")
    property bool effectActive: false
    property bool changePending: false
    property bool transitioning: false
    property bool effectiveScrolling: false
    property var blurCaptureTarget: root

    // Logical foreground layers declared by this source (ordered front-to-back, topmost first):
    // [{ id: string, title: string, defaultRole?: "front"|"back" }]
    property var stackLayers: []
    // Host-populated list of declared layer IDs currently split into overlay slice windows.
    property var splitStackLayerIds: []
    // Optional factory rendering a coalesced foreground slice: receives layerIds, screenData, hostWindow, active.
    property Component foregroundSliceComponent: null

    onSpatialPointerChanged: invalidate()
    onInOverviewChanged: root.updateOverviewState(root.inOverview, root.overviewBlurActive)
    onOverviewBlurActiveChanged: root.updateOverviewState(root.inOverview, root.overviewBlurActive)
    onHoldsProfileSwitchChanged: {
        if (screenName)
            ConfigProfileService.holdSwitch(screenName, holdsProfileSwitch);
    }

    Component.onDestruction: {
        if (screenName)
            ConfigProfileService.holdSwitch(screenName, false);
    }

    // Override in subclasses to freeze frames, reset parallax, fade 3D, or re-sync on Overview transitions.
    function updateOverviewState(inOverview, blurActive) {}

    // Override when interactive is true to receive normalized [0, 1] background pointer coordinates.
    function handlePointerMove(nx, ny) {}
    function handlePointerClick(nx, ny) {}

    // Optional hook invoked by the host when compositor output scale/geometry rebinds.
    function onOutputRebind() {
        invalidate();
    }

    function encodeFileUrl(path) {
        if (!path)
            return "";
        return "file://" + path.split('/').map(s => encodeURIComponent(s)).join('/');
    }

    function invalidate() {
        backingWindow?.update();
    }
}
