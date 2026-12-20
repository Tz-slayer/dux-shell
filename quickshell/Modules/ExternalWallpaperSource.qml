pragma ComponentBehavior: Bound

import QtQuick

// Concrete WallpaperSourceBase placeholder when an external wallpaper daemon manages the screen.
WallpaperSourceBase {
    id: root

    contentReady: true
    allowsDepthEffects: false
    wantsBlurOverlay: false
    pausesOnFullscreen: false
    blurCaptureTarget: null

    function updateOverviewState(inOverview, blurActive) {}
}
