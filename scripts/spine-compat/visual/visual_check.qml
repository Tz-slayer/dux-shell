import QtQuick
import Dux.Spine 1.0
import "../../../quickshell/PLUGINS/ZzzSpineWallpaper/ScenePack.js" as ScenePack

Item {
    id: root
    width: 1250
    height: 540
    property alias ready: scene.ready
    property alias errorString: scene.errorString

    function loadStage(sceneJsonText, packDir, stageName, seconds) {
        const isRippleHalo = stageName === "ripple_halo";
        const isParallaxShift = stageName === "parallax_shift";
        const cfg = ScenePack.buildSceneConfig(sceneJsonText, packDir, {
            stage: (isRippleHalo || isParallaxShift) ? "full" : stageName
        });
        if (isRippleHalo) {
            cfg.layers.push({
                id: "__orb_halo",
                kind: "quad",
                width: 460,
                height: 460,
                position: [-65, -80, -720],
                renderOrder: 3,
                opacity: 1.0,
                visible: true,
                effectMode: 2.0,
                effectA: Qt.vector4d(0, 0, 2.1, 1.15),
                effectB: Qt.vector4d(0.34, 0.80, 1.0, 1.0)
            });
        }
        scene.designSize = Qt.size(cfg.designWidth, cfg.designHeight);
        scene.fov = cfg.fov;
        scene.cameraPosition = Qt.vector3d(cfg.cameraPosition[0], cfg.cameraPosition[1], cfg.cameraPosition[2]);
        scene.zoom = isParallaxShift ? 1.045 : 1.0;
        scene.cameraOffset = isParallaxShift ? Qt.vector3d(60, -35, 0) : Qt.vector3d(0, 0, 0);
        scene.layers = cfg.layers;
        if (isRippleHalo) {
            const orbWorld = scene.layerSlotWorldPos("kv_da_b", "qiu17 flash");
            const effects = {};
            if (orbWorld && orbWorld.valid) {
                effects["__orb_halo"] = { position: [orbWorld.x, orbWorld.y, orbWorld.z + 4.0] };
            }
            effects["kv_qipang_3d"] = {
                effectMode: 1.0,
                uvAspect: 5.0,
                effectA: Qt.vector4d(0.45, 0.35, 0.65, 1.3),
                effectB: Qt.vector4d(0.32, 0.82, 1.0, 0.14)
            };
            scene.layerEffects = effects;
        } else {
            scene.layerEffects = ({});
        }
        if (seconds > 0) {
            let t = 0;
            while (t < seconds) {
                const dt = Math.min(1.0 / 60.0, seconds - t);
                scene.advanceBy(dt);
                t += dt;
            }
        }
    }

    SpineSceneView {
        id: scene
        anchors.fill: parent
        playing: false
        fillCrop: true
    }
}
