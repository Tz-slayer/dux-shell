import QtQuick
import QtQuick3D
import qs.Common
import Depthscape.Spatial3D 1.0 as Spatial3D

// Quick3D mesh renderer: the depth field is rebuilt into a displaced mesh and a
// real camera orbits around the focus plane.
Item {
    id: root

    property string sourcePath: ""
    property string backgroundPath: ""
    property string mattePath: ""
    property string depthPath: ""
    property real pointerX: 0
    property real pointerY: 0
    property real travel: 0.03
    property bool active: false
    property string sceneLayer: "background"

    readonly property bool showBackground: sceneLayer !== "foreground"
    readonly property bool showSubject: sceneLayer !== "background"
    readonly property bool ready: active && sourceImage.status === Image.Ready
        && (showBackground ? backgroundGeometry.valid : true)
        && (showSubject ? subjectGeometry.valid : true)
    readonly property real outputAspect: width / Math.max(1, height)
    readonly property real sourceAspect: sourceImage.sourceSize.height > 0
        ? sourceImage.sourceSize.width / Math.max(1, sourceImage.sourceSize.height) : outputAspect
    readonly property real motionScale: Math.max(0, travel) / 0.1
    readonly property real yawRadians: pointerX * 4 * motionScale * Math.PI / 180
    readonly property real pitchRadians: -pointerY * 3 * motionScale * Math.PI / 180
    readonly property real focusDistance: showSubject && !showBackground
        ? subjectGeometry.focusDistance : backgroundGeometry.focusDistance
    readonly property real focusHalfHeight: focusDistance * Math.tan(Math.PI * 42 / 360)

    Behavior on pointerX { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
    Behavior on pointerY { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }

    onYawRadiansChanged: Window.window?.update()
    onPitchRadiansChanged: Window.window?.update()

    visible: ready

    Image {
        id: sourceImage
        visible: false
        asynchronous: true
        source: root.active && root.sourcePath ? Paths.toFileUrl(root.sourcePath) : ""
    }

    View3D {
        anchors.fill: parent
        renderMode: View3D.Offscreen
        environment: SceneEnvironment {
            backgroundMode: SceneEnvironment.Transparent
            antialiasingMode: SceneEnvironment.MSAA
            antialiasingQuality: SceneEnvironment.Medium
        }
        camera: sceneCamera
        Node {
            id: sceneRoot
            Node { id: focusTarget; position: Qt.vector3d(0, 0, -root.focusDistance) }
            PerspectiveCamera {
                id: sceneCamera
                clipNear: 0.01
                clipFar: 100
                fieldOfView: 42
                lookAtNode: focusTarget
                position: Qt.vector3d(
                    root.focusDistance * Math.sin(root.yawRadians) * Math.cos(root.pitchRadians),
                    root.focusDistance * Math.sin(root.pitchRadians),
                    -root.focusDistance + root.focusDistance * Math.cos(root.yawRadians) * Math.cos(root.pitchRadians))
            }

            Model {
                visible: root.showBackground && backgroundGeometry.valid
                position: Qt.vector3d(0, 0, -backgroundGeometry.backgroundDistance)
                source: "#Rectangle"
                scale: Qt.vector3d(
                    1.16 * 2 * backgroundGeometry.backgroundDistance * Math.tan(Math.PI * 42 / 360) * root.outputAspect / 100,
                    1.16 * 2 * backgroundGeometry.backgroundDistance * Math.tan(Math.PI * 42 / 360) / 100, 1)
                materials: [backgroundMaterial]
            }

            Model {
                visible: root.showBackground && backgroundGeometry.valid
                geometry: Spatial3D.DepthMeshGeometry {
                    id: backgroundGeometry
                    depthPath: root.active && root.showBackground && root.depthPath ? Paths.toFileUrl(root.depthPath) : ""
                    mattePath: root.active && root.showBackground && root.mattePath ? Paths.toFileUrl(root.mattePath) : ""
                    outputAspect: root.outputAspect
                    sourceAspect: root.sourceAspect
                    imageZoom: 1.16
                    foreground: false
                }
                materials: [backgroundMaterial]
            }

            Model {
                visible: root.showSubject && subjectGeometry.valid
                position: Qt.vector3d(
                    -root.pointerX * root.motionScale * root.focusHalfHeight * root.outputAspect * 0.01,
                    root.pointerY * root.motionScale * root.focusHalfHeight * 0.01, 0)
                geometry: Spatial3D.DepthMeshGeometry {
                    id: subjectGeometry
                    depthPath: root.active && root.showSubject && root.depthPath ? Paths.toFileUrl(root.depthPath) : ""
                    mattePath: root.active && root.showSubject && root.mattePath ? Paths.toFileUrl(root.mattePath) : ""
                    outputAspect: root.outputAspect
                    sourceAspect: root.sourceAspect
                    imageZoom: 1.16
                    foreground: true
                }
                materials: [subjectMaterial]
            }
        }
    }

    CustomMaterial {
        id: backgroundMaterial
        shadingMode: CustomMaterial.Unshaded
        cullMode: Material.NoCulling
        vertexShader: Qt.resolvedUrl("../Shaders/spatial/mesh_background.vert")
        fragmentShader: Qt.resolvedUrl("../Shaders/spatial/mesh_background.frag")
        property TextureInput backgroundTexture: TextureInput {
            texture: Texture {
                source: root.active && root.backgroundPath ? Paths.toFileUrl(root.backgroundPath) : ""
                minFilter: Texture.Linear
                magFilter: Texture.Linear
                tilingModeHorizontal: Texture.ClampToEdge
                tilingModeVertical: Texture.ClampToEdge
            }
        }
    }

    CustomMaterial {
        id: subjectMaterial
        shadingMode: CustomMaterial.Unshaded
        cullMode: Material.NoCulling
        depthDrawMode: Material.NeverDepthDraw
        sourceBlend: CustomMaterial.One
        destinationBlend: CustomMaterial.OneMinusSrcAlpha
        vertexShader: Qt.resolvedUrl("../Shaders/spatial/mesh_subject.vert")
        fragmentShader: Qt.resolvedUrl("../Shaders/spatial/mesh_subject.frag")
        property TextureInput sourceTexture: TextureInput {
            texture: Texture {
                source: root.active && root.sourcePath ? Paths.toFileUrl(root.sourcePath) : ""
                minFilter: Texture.Linear
                magFilter: Texture.Linear
                tilingModeHorizontal: Texture.ClampToEdge
                tilingModeVertical: Texture.ClampToEdge
            }
        }
        property TextureInput matteTexture: TextureInput {
            texture: Texture {
                source: root.active && root.mattePath ? Paths.toFileUrl(root.mattePath) : ""
                minFilter: Texture.Linear
                magFilter: Texture.Linear
                tilingModeHorizontal: Texture.ClampToEdge
                tilingModeVertical: Texture.ClampToEdge
            }
        }
        property TextureInput backgroundTexture: TextureInput {
            texture: Texture {
                source: root.active && root.backgroundPath ? Paths.toFileUrl(root.backgroundPath) : ""
                minFilter: Texture.Linear
                magFilter: Texture.Linear
                tilingModeHorizontal: Texture.ClampToEdge
                tilingModeVertical: Texture.ClampToEdge
            }
        }
    }
}
