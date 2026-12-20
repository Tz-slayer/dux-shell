import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.Common
import qs.Services

Variants {
    id: variants
    property var _seenScreens: ({})
    readonly property bool desktopMenuEnabled: CompositorService.desktopContextMenuEnabled
    // niri skips place-within-backdrop surfaces when hit-testing, so the wallpaper never sees clicks there.
    readonly property bool desktopMenuOnWallpaper: desktopMenuEnabled && !CompositorService.isNiri
    readonly property int desktopEdgeInset: Theme.spacingXS

    function desktopInputInset(screen, edge) {
        const layout = ShellLayout.forScreen(screen);
        const band = layout?.edges[edge];
        const barReservation = (layout?.frameStyled && !layout.manualPlacement ? band?.frameReservation : band?.reservation) ?? 0;
        const dockReservation = SettingsData.dockReservationForEdge(screen, edge);
        return barReservation + dockReservation + desktopEdgeInset;
    }
    model: SettingsData.getFilteredScreens("wallpaper")

    Scope {
        id: screenScope
        required property var modelData
        readonly property string screenName: modelData?.name ?? ""
        readonly property string surfaceKey: screenName ? ("wallpaper:" + screenName) : ""
        readonly property var surfaceContent: windowLoader.item?.surfaceContent ?? null
        readonly property string resolvedWallpaperPath: (surfaceContent && !surfaceContent.isColorSource) ? (surfaceContent.source ?? "") : ""
        readonly property bool depthTransitioning: !!(surfaceContent && (surfaceContent.effectActive || surfaceContent.changePending || surfaceContent.transitioning))
        readonly property bool effectiveScrolling: !!(surfaceContent?.effectiveScrolling)
        readonly property bool inOverview: !!(surfaceContent?.inOverview)
        readonly property bool overviewBlurActive: !!(surfaceContent?.overviewBlurActive)
        readonly property real screenScale: surfaceContent?.screenScale ?? 1
        readonly property bool allowsDepthEffects: !!(surfaceContent?.allowsDepthEffects)
        readonly property bool wallpaperPluginActive: !!(surfaceContent?.wallpaperPluginActive)
        readonly property bool wallpaperPluginInteractive: !!(surfaceContent?.wallpaperPluginActive && surfaceContent?.interactive) && !inOverview
        readonly property bool spatialInputActive: !inOverview && allowsDepthEffects && depthController.hasSpatial
            && !depthTransitioning && !effectiveScrolling
        readonly property var surfaceSnapshot: {
            const win = windowLoader.item;
            if (!screenName || !win)
                return null;
            return {
                screenName: screenName,
                layer: "background",
                hostKind: BackgroundLayerHost.supported ? "subsurface" : "panel",
                kind: "wallpaper",
                instanceId: "",
                title: I18n.tr("Wallpaper"),
                namespace: BackgroundLayerHost.supported ? "dms:background" : "quickshell",
                z: BackgroundLayerHost.supported ? -1000 : 0,
                x: 0,
                y: 0,
                width: win.width || (modelData?.width ?? 0),
                height: win.height || (modelData?.height ?? 0),
                visible: !!win.visible,
                backingVisible: !!win.backingWindowVisible
            };
        }

        onSurfaceSnapshotChanged: {
            if (surfaceKey && surfaceSnapshot)
                BackgroundLayerHost.registerSurface(surfaceKey, surfaceSnapshot);
        }

        Component.onDestruction: {
            if (surfaceKey)
                BackgroundLayerHost.unregisterSurface(surfaceKey);
        }

        WallpaperDepthController {
            id: depthController
            screen: screenScope.modelData
            wallpaperPath: screenScope.resolvedWallpaperPath
            fillMode: SessionData.getMonitorWallpaperFillMode(screenScope.screenName)
            enabled: screenScope.allowsDepthEffects
        }

        Loader {
            id: windowLoader
            asynchronous: false

            Component.onCompleted: {
                const url = BackgroundLayerHost.supported
                    ? Qt.resolvedUrl("WallpaperSubsurfaceWindow.qml")
                    : Qt.resolvedUrl("WallpaperPanelWindow.qml");
                setSource(url, {
                    "screenData": screenScope.modelData,
                    "seenScreens": variants._seenScreens,
                    "desktopMenuOnWallpaper": Qt.binding(() => variants.desktopMenuOnWallpaper),
                    "depthController": depthController,
                    "spatialInputActive": Qt.binding(() => screenScope.spatialInputActive)
                });
            }
        }

        Binding {
            when: windowLoader.item !== null
            target: windowLoader.item
            property: "screenData"
            value: screenScope.modelData
        }

        WallpaperDepthForeground {
            screenData: screenScope.modelData
            depthController: depthController
            wallpaperPath: screenScope.resolvedWallpaperPath
            screenScale: screenScope.screenScale
            transitioning: screenScope.depthTransitioning
            scrolling: screenScope.effectiveScrolling
            overviewBlurActive: screenScope.inOverview
        }

        WallpaperPluginForeground {
            id: pluginForeground
            screenData: screenScope.modelData
            wallpaperWindow: screenScope.surfaceContent?.backingWindow ?? null
            wallpaperWindowVisible: !!(windowLoader.item?.visible)
            pluginId: screenScope.surfaceContent?.wallpaperPluginId ?? ""
            stackLayers: screenScope.surfaceContent?.stackLayers ?? []
            foregroundSliceComponent: screenScope.surfaceContent?.foregroundSliceComponent ?? null
            inOverview: screenScope.inOverview
        }

        Binding {
            when: screenScope.surfaceContent !== null
            target: screenScope.surfaceContent
            property: "splitStackLayerIds"
            value: pluginForeground.splitStackLayerIds
        }

        Loader {
            active: WallpaperGlowService.glowEnabled && screenScope.allowsDepthEffects
            sourceComponent: WallpaperGlowLayer {
                screenData: screenScope.modelData
                wallpaperPath: screenScope.resolvedWallpaperPath
            }
        }

        Loader {
            active: screenScope.spatialInputActive || screenScope.wallpaperPluginInteractive
            sourceComponent: WallpaperSpatialInput {
                targetScreen: screenScope.modelData
                active: screenScope.spatialInputActive || screenScope.wallpaperPluginInteractive
                spatialEnabled: screenScope.spatialInputActive
                wallpaperPluginItem: screenScope.wallpaperPluginInteractive ? (screenScope.surfaceContent?.wallpaperPluginItem ?? null) : null
            }
        }

        Loader {
            active: variants.desktopMenuEnabled && CompositorService.isNiri && !screenScope.spatialInputActive && !screenScope.wallpaperPluginInteractive

            sourceComponent: PanelWindow {
                screen: screenScope.modelData
                color: "transparent"

                WlrLayershell.namespace: "dms:desktop-input"
                WlrLayershell.layer: WlrLayer.Background
                WlrLayershell.exclusionMode: ExclusionMode.Ignore

                anchors.top: true
                anchors.bottom: true
                anchors.left: true
                anchors.right: true

                mask: Region {
                    item: niriDesktopMenuArea
                }

                // Upstream quickshell has no inputOnly property.
                Component.onCompleted: {
                    if ("inputOnly" in this)
                        inputOnly = true;
                }

                MouseArea {
                    id: niriDesktopMenuArea
                    readonly property real leftInset: variants.desktopInputInset(screenScope.modelData, "left")
                    readonly property real topInset: variants.desktopInputInset(screenScope.modelData, "top")

                    anchors.fill: parent
                    anchors.leftMargin: leftInset
                    anchors.rightMargin: variants.desktopInputInset(screenScope.modelData, "right")
                    anchors.topMargin: topInset
                    anchors.bottomMargin: variants.desktopInputInset(screenScope.modelData, "bottom")
                    acceptedButtons: Qt.RightButton
                    onClicked: mouse => PopoutService.desktopMenu()?.open(screenScope.modelData, mouse.x + leftInset, mouse.y + topInset, false)
                }
            }
        }
    }
}
