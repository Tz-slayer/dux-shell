import QtQuick
import qs.Common
import qs.Modules
import qs.Services

// Loops the selected wallpaper transition over two bundled samples. It only
// animates while the settings page shows it, so no shader runs in the
// background of a 24/7 shell.
Item {
    id: root

    implicitWidth: 480
    implicitHeight: 270

    property string activeType: "fade"
    property real progress: 0

    readonly property bool assetsReady: imageA.status === Image.Ready && imageB.status === Image.Ready

    function pickType() {
        if (SessionData.wallpaperTransition !== "random") {
            activeType = SessionData.wallpaperTransition === "none" ? "fade" : SessionData.wallpaperTransition;
            return;
        }
        const options = SessionData.includedTransitions.filter(t => t !== "none");
        activeType = options.length > 0 ? options[Math.floor(Math.random() * options.length)] : "fade";
    }

    Component.onCompleted: pickType()
    onVisibleChanged: if (visible) pickType()

    Image {
        id: imageA
        visible: false
        asynchronous: true
        sourceSize: Qt.size(640, 360)
        source: Qt.resolvedUrl("../../../assets/transition-preview/cool.jpg")
    }

    Image {
        id: imageB
        visible: false
        asynchronous: true
        sourceSize: Qt.size(640, 360)
        source: Qt.resolvedUrl("../../../assets/transition-preview/warm.jpg")
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.cornerRadius
        color: Theme.surfaceContainerLow
        clip: true

        WallpaperTransitionEffect {
            anchors.fill: parent
            transitionType: root.activeType
            sourceA: imageA
            sourceB: imageB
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
