.pragma library

function _vec3(v, def) {
    if (!Array.isArray(v) || v.length < 3)
        return def;
    return [Number(v[0]) || 0, Number(v[1]) || 0, Number(v[2]) || 0];
}

function _combineTransform(parent, node, settleKvMove) {
    const pos = (settleKvMove && node.name === "kv_move") ? [0, 0, 0] : _vec3(node.position, [0, 0, 0]);
    const rot = _vec3(node.rotation, [0, 0, 0]);
    const scl = _vec3(node.scale, [1, 1, 1]);
    return {
        position: [
            parent.position[0] + pos[0] * parent.scale[0],
            parent.position[1] + pos[1] * parent.scale[1],
            parent.position[2] + pos[2] * parent.scale[2]
        ],
        rotation: [
            parent.rotation[0] + rot[0],
            parent.rotation[1] + rot[1],
            parent.rotation[2] + rot[2]
        ],
        scale: [
            parent.scale[0] * scl[0],
            parent.scale[1] * scl[1],
            parent.scale[2] * scl[2]
        ]
    };
}

function _resolveTexturePath(packDir, texKey) {
    if (!texKey)
        return "";
    if (texKey === "kv_bg")
        return packDir + "/backgrounds/" + texKey + ".jpg";
    return packDir + "/backgrounds/" + texKey + ".png";
}

function _extractUniform(material, key) {
    const uniforms = material && Array.isArray(material.uniforms) ? material.uniforms : [];
    for (let i = 0; i < uniforms.length; i++) {
        if (uniforms[i].key === key)
            return uniforms[i].value;
    }
    return undefined;
}

function classifyLayerBand(layer) {
    if (!layer || !layer.id)
        return "back";
    const id = String(layer.id);
    if (id === "kv_mask" || id === "kv_qipang_3d" || id.startsWith("kv_fange_") || id.startsWith("kv_qizi_"))
        return "foreground";
    if (id.startsWith("kv_da_") || id.startsWith("kv_xiao") || id.startsWith("kv_zhong"))
        return "characters";
    const z = Array.isArray(layer.position) ? Number(layer.position[2]) || 0 : 0;
    const ro = Number(layer.renderOrder) || 0;
    if (ro >= 20 || z >= -355)
        return "foreground";
    if (z >= -800)
        return "characters";
    return "back";
}

function buildSceneConfig(sceneJsonText, packDir, options) {
    const opts = options || {};
    const stage = opts.stage || "full";
    const includeMask = opts.includeMask !== false;
    const data = JSON.parse(sceneJsonText);
    const sceneMain = (data.sceneList || []).find(s => s.id === "scene_main") || (data.sceneList || [])[0];
    if (!sceneMain)
        throw new Error("scene_main not found in wallpaper-scene.json");

    const geometries = data.geometries || {};
    const camDef = (sceneMain.camera && sceneMain.camera[0]) || {};
    const camPos = _vec3(camDef.position, [0, 0, 1920]);
    const fov = camDef.camera && camDef.camera.fov ? Number(camDef.camera.fov) : 31.417;
    const cfg = sceneMain.sceneConfig || {};
    const designWidth = Number(cfg.uiWidth) || 2500;
    const designHeight = Number(cfg.uiHeight) || 1080;

    const skipBranches = new Set(["UI", "slg", "jp", "pagecut", "cut"]);
    const layers = [];

    function wantNode(node) {
        if (stage === "kv_da")
            return node.name === "kv_da_a" || node.name === "kv_da_b";
        if (stage === "chars_board") {
            return node.name === "kv_da_a" || node.name === "kv_da_b"
                || node.name === "kv_zhong" || node.name === "kv_zhong_qian"
                || node.name === "kv_xiao" || node.name === "kv_xiao_qian"
                || node.name === "kv_qipang_3d"
                || node.name.startsWith("kv_qizi_");
        }
        if (!includeMask && node.name === "kv_mask")
            return false;
        return true;
    }

    function walk(node, parentXf) {
        if (!node || skipBranches.has(node.name))
            return;
        const xf = _combineTransform(parentXf, node, true);
        const mat = Array.isArray(node.material) ? node.material[0] : node.material;

        if (node.spine && wantNode(node)) {
            const spineId = node.spine.id;
            const skins = [];
            if (node.spine.skin)
                skins.push(node.spine.skin);
            const anim = node.spine.defaultAnimation || (spineId === "kv_qizi" ? "animation" : "idle");
            layers.push({
                id: node.name,
                kind: "spine",
                json: packDir + "/spine/" + spineId + ".json",
                atlas: packDir + "/spine/" + spineId + ".atlas",
                skins: skins,
                animation: anim,
                loop: true,
                twoColor: !!node.spine.twoColor,
                position: xf.position,
                rotation: xf.rotation,
                scale: xf.scale,
                renderOrder: Number(node.renderOrder) || 0,
                opacity: 1.0,
                visible: true
            });
        } else if (node.geometry && node.geometry.id && mat && wantNode(node)) {
            const geom = geometries[node.geometry.id];
            const posAttr = geom && geom.attributes && geom.attributes.position;
            const uvAttr = geom && geom.attributes && geom.attributes.uv;
            const texKey = _extractUniform(mat, "diffuse");
            const texPath = _resolveTexturePath(packDir, texKey);
            if (posAttr && uvAttr && geom.index && texPath) {
                layers.push({
                    id: node.name,
                    kind: "quad",
                    texture: texPath,
                    positions: posAttr.array,
                    uvs: uvAttr.array,
                    indices: geom.index,
                    flipV: true,
                    position: xf.position,
                    rotation: xf.rotation,
                    scale: xf.scale,
                    renderOrder: Number(node.renderOrder) || 0,
                    opacity: 1.0,
                    visible: true
                });
            }
        }

        const children = node.children || [];
        for (let i = 0; i < children.length; i++)
            walk(children[i], xf);
    }

    const identity = { position: [0, 0, 0], rotation: [0, 0, 0], scale: [1, 1, 1] };
    const top = sceneMain.children || [];
    for (let i = 0; i < top.length; i++)
        walk(top[i], identity);

    const bandLayerIds = { back: [], characters: [], foreground: [] };
    for (let i = 0; i < layers.length; i++) {
        const band = classifyLayerBand(layers[i]);
        bandLayerIds[band].push(layers[i].id);
    }

    return {
        designWidth: designWidth,
        designHeight: designHeight,
        fov: fov,
        cameraPosition: camPos,
        layers: layers,
        bandLayerIds: bandLayerIds
    };
}
