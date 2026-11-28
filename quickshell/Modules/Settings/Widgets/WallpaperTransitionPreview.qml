import QtQuick
import Quickshell.Widgets
import qs.Common
import qs.Modules
import qs.Services
import qs.Widgets
import "../../../DCommon/Common/MaterialWallpaper.js" as Art

// Loops the selected wallpaper transition over two random built-in Material
// wallpapers, so the preview shows dms's own art. It only animates while the
// settings page shows it, so no shader runs in the background of a 24/7 shell.
Item {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    implicitWidth: 400
    implicitHeight: 225

    property string activeType: "fade"
    property real progress: 0
    property string presetA: Art.builtinIds[0]
    property string presetB: Art.builtinIds[1]

    readonly property bool assetsReady: plateA.ready && plateB.ready

    function pickType() {
        if (SessionData.wallpaperTransition !== "random") {
            activeType = SessionData.wallpaperTransition === "none" ? "fade" : SessionData.wallpaperTransition;
            return;
        }
        const options = SessionData.includedTransitions.filter(t => t !== "none");
        activeType = options.length > 0 ? options[Math.floor(Math.random() * options.length)] : "fade";
    }

    // Distinct built-ins, or the transition crosses identical art.
    function pickPlates() {
        const ids = Art.builtinIds;
        presetA = ids[Math.floor(Math.random() * ids.length)];
        presetB = presetA;
        while (presetB === presetA)
            presetB = ids[Math.floor(Math.random() * ids.length)];
    }

    Component.onCompleted: {
        root.pickPlates();
        root.pickType();
    }
    onVisibleChanged: {
        if (!visible)
            return;
        root.pickPlates();
        root.pickType();
    }

    ClippingRectangle {
        id: frame
        anchors.fill: parent
        radius: Theme.cornerRadiusM
        antialiasing: true
        color: _pal.surfaceContainerLow

        // Layered so the shader can sample the canvas; the effect covers them,
        // so they only ever reach the screen through the transition.
        MaterialWallpaper {
            id: plateA
            anchors.fill: parent
            layer.enabled: true
            composition: Art.preset(root.presetA)
        }

        MaterialWallpaper {
            id: plateB
            anchors.fill: parent
            layer.enabled: true
            composition: Art.preset(root.presetB)
        }

        WallpaperTransitionEffect {
            anchors.fill: parent
            transitionType: root.activeType
            sourceA: plateA
            sourceB: plateB
            progress: root.progress
            smoothness: 0.1
            centerX: 0.5
            centerY: 0.5
            stripesCount: 16
            stripesAngle: 20
            fillMode: Theme.getFillMode("Fill")
            imageWidth: width
            imageHeight: height
            screenWidth: width
            screenHeight: height
        }
    }

    SequentialAnimation {
        id: loop
        running: root.visible && root.assetsReady
        loops: Animation.Infinite

        NumberAnimation {
            target: root
            property: "progress"
            from: 0
            to: 1
            duration: Math.max(200, SessionData.wallpaperTransitionDuration)
            easing.type: Easing.InOutCubic
        }
        PauseAnimation {
            duration: 650
        }
        ScriptAction {
            script: root.pickType()
        }
    }
}
