import QtQuick
import Depthscape.SandTransition 1.0

Item {
    id: root
    property var transitionRoot: null
    property var source1: transitionRoot ? transitionRoot._sourceA : null
    property var source2: transitionRoot ? transitionRoot._sourceB : null
    property real progress: transitionRoot ? transitionRoot.progress : 0
    property int style: transitionRoot ? transitionRoot.sandStyleFor(transitionRoot.effectiveType) : 0
    property real fillMode: transitionRoot ? transitionRoot.fillMode : 0
    property vector4d fillColor: transitionRoot ? transitionRoot.fillColor : Qt.vector4d(0, 0, 0, 1)
    property real imageWidth1: transitionRoot ? transitionRoot.imageWidth : width
    property real imageHeight1: transitionRoot ? transitionRoot.imageHeight : height
    property real imageWidth2: transitionRoot ? transitionRoot.imageWidth : width
    property real imageHeight2: transitionRoot ? transitionRoot.imageHeight : height
    property real screenWidth: transitionRoot ? transitionRoot.screenWidth : width
    property real screenHeight: transitionRoot ? transitionRoot.screenHeight : height

    // One grain cell per four screen pixels keeps the 2-role mesh affordable
    // while still looking dense at 4K.
    property real gridWidth: Math.max(64, Math.min(960, Math.round(screenWidth / 4)))
    property real gridHeight: Math.max(36, Math.round(gridWidth * screenHeight / Math.max(1, screenWidth)))

    ShaderEffect {
        id: base

        anchors.fill: parent
        property variant source1: root.source1
        property variant source2: root.source2
        property real progress: root.progress
        property real gridWidth: root.gridWidth
        property real gridHeight: root.gridHeight
        property real fillMode: root.fillMode
        property real imageWidth1: root.imageWidth1
        property real imageHeight1: root.imageHeight1
        property real imageWidth2: root.imageWidth2
        property real imageHeight2: root.imageHeight2
        property real screenWidth: root.screenWidth
        property real screenHeight: root.screenHeight
        property vector4d fillColor: root.fillColor
        property int style: root.style

        fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_sand-base.frag.qsb")
    }

    ShaderEffect {
        id: grain

        anchors.fill: parent
        property variant source1: root.source1
        property variant source2: root.source2
        property real progress: root.progress
        property real gridWidth: root.gridWidth
        property real gridHeight: root.gridHeight
        property real fillMode: root.fillMode
        property real imageWidth1: root.imageWidth1
        property real imageHeight1: root.imageHeight1
        property real imageWidth2: root.imageWidth2
        property real imageHeight2: root.imageHeight2
        property real screenWidth: root.screenWidth
        property real screenHeight: root.screenHeight
        property vector4d fillColor: root.fillColor
        property int style: root.style

        mesh: SandMesh {
            grid: Qt.size(Math.round(root.gridWidth), Math.round(root.gridHeight))
        }
        vertexShader: Qt.resolvedUrl("../Shaders/qsb/wp_sand.vert.qsb")
        fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wp_sand.frag.qsb")
        blending: true
    }
}
