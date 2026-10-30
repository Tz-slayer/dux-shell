import QtQuick
import qs.Common

// Shader fallback for the spatial wallpaper: a depth-weighted orbital warp over
// the background and subject plates. Used when the Quick3D mesh module cannot
// be loaded.
Item {
    id: root

    property string sourcePath: ""
    property string backgroundPath: ""
    property string foregroundPath: ""
    property string mattePath: ""
    property string influencePath: ""
    property string depthPath: ""
    property real travel: 0.03
    property bool active: false
    property string sceneLayer: "background"

    readonly property bool assetsReady: sourcePath !== "" && backgroundPath !== "" && foregroundPath !== ""
        && mattePath !== "" && influencePath !== "" && depthPath !== ""
    readonly property bool ready: active && assetsReady && sourceTexture.status === Image.Ready
        && backgroundTexture.status === Image.Ready && foregroundTexture.status === Image.Ready
        && matteTexture.status === Image.Ready && influenceTexture.status === Image.Ready
        && depthTexture.status === Image.Ready
    readonly property real outputAspect: width / Math.max(1, height)
    readonly property real sourceAspect: backgroundTexture.sourceSize.height > 0
        ? backgroundTexture.sourceSize.width / backgroundTexture.sourceSize.height : outputAspect
    readonly property real cropX: sourceAspect > outputAspect ? outputAspect / sourceAspect : 1
    readonly property real cropY: sourceAspect > outputAspect ? 1 : sourceAspect / outputAspect
    readonly property real motion: Math.max(0, travel) / 0.1

    property real pointerX: 0
    property real pointerY: 0

    function pointerCurve(value) {
        const v = Math.max(-1, Math.min(1, Number(value) || 0));
        return 3 * v / (1 + 2 * Math.abs(v));
    }

    visible: ready
    onActiveChanged: {
        if (!active) {
            pointerX = 0;
            pointerY = 0;
        }
    }

    Behavior on pointerX { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
    Behavior on pointerY { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }

    Image {
        id: sourceTexture
        visible: false
        asynchronous: true
        source: root.active && root.sourcePath ? Paths.toFileUrl(root.sourcePath) : ""
    }

    Image {
        id: backgroundTexture
        visible: false
        asynchronous: true
        source: root.active && root.backgroundPath ? Paths.toFileUrl(root.backgroundPath) : ""
    }

    Image {
        id: foregroundTexture
        visible: false
        asynchronous: true
        source: root.active && root.foregroundPath ? Paths.toFileUrl(root.foregroundPath) : ""
    }

    Image {
        id: matteTexture
        visible: false
        asynchronous: true
        source: root.active && root.mattePath ? Paths.toFileUrl(root.mattePath) : ""
    }

    Image {
        id: influenceTexture
        visible: false
        asynchronous: true
        source: root.active && root.influencePath ? Paths.toFileUrl(root.influencePath) : ""
    }

    Image {
        id: depthTexture
        visible: false
        asynchronous: true
        source: root.active && root.depthPath ? Paths.toFileUrl(root.depthPath) : ""
    }

    ShaderEffect {
        anchors.fill: parent
        property var source: sourceTexture
        property var background: backgroundTexture
        property var matte: matteTexture
        property var influence: influenceTexture
        property var depthMap: depthTexture
        property vector2d pointer: Qt.vector2d(root.pointerCurve(root.pointerX) * root.motion, root.pointerCurve(root.pointerY) * root.motion)
        property vector2d cropScale: Qt.vector2d(root.cropX, root.cropY)
        property vector2d backgroundTexel: Qt.vector2d(1 / Math.max(1, backgroundTexture.sourceSize.width), 1 / Math.max(1, backgroundTexture.sourceSize.height))
        property real foregroundOnly: 0
        visible: root.ready && root.sceneLayer !== "foreground"
        fragmentShader: Qt.resolvedUrl("../Shaders/qsb/spatial_wallpaper.frag.qsb")
    }

    ShaderEffect {
        anchors.fill: parent
        property var source: sourceTexture
        property var background: backgroundTexture
        property var matte: matteTexture
        property var influence: influenceTexture
        property var depthMap: depthTexture
        property vector2d pointer: Qt.vector2d(root.pointerCurve(root.pointerX) * root.motion, root.pointerCurve(root.pointerY) * root.motion)
        property vector2d cropScale: Qt.vector2d(root.cropX, root.cropY)
        property vector2d backgroundTexel: Qt.vector2d(1 / Math.max(1, backgroundTexture.sourceSize.width), 1 / Math.max(1, backgroundTexture.sourceSize.height))
        property real foregroundOnly: 1
        visible: root.ready && root.sceneLayer !== "background"
        fragmentShader: Qt.resolvedUrl("../Shaders/qsb/spatial_wallpaper.frag.qsb")
    }
}
