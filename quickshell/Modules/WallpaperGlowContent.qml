pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Services

// Renders the additive wallpaper glow shader restricted to the active spots' bounding box.
Item {
    id: root

    required property var mask
    required property var coreTex
    required property var infoTex
    required property var distTex
    required property var colorTex
    required property int fillMode
    required property bool shown

    readonly property vector4d screenCrop: {
        const m = root.mask;
        if (!m || root.width <= 0 || root.height <= 0)
            return Qt.vector4d(0, 0, 0, 0);
        const u0 = m.minX ?? 0;
        const v0 = m.minY ?? 0;
        const u1 = m.maxX ?? 1;
        const v1 = m.maxY ?? 1;
        if (u1 <= u0 || v1 <= v0)
            return Qt.vector4d(0, 0, 0, 0);

        const scrW = root.width;
        const scrH = root.height;
        const imgW = Math.max(1, m.width ?? 1);
        const imgH = Math.max(1, m.height ?? 1);

        let sx0, sy0, sx1, sy1;
        if (root.fillMode === 0) {
            sx0 = u0; sy0 = v0; sx1 = u1; sy1 = v1;
        } else if (root.fillMode === 1) {
            const s = Math.min(scrW / imgW, scrH / imgH);
            const offX = (scrW - imgW * s) * 0.5;
            const offY = (scrH - imgH * s) * 0.5;
            sx0 = (u0 * imgW * s + offX) / scrW;
            sy0 = (v0 * imgH * s + offY) / scrH;
            sx1 = (u1 * imgW * s + offX) / scrW;
            sy1 = (v1 * imgH * s + offY) / scrH;
        } else {
            const s = Math.max(scrW / imgW, scrH / imgH);
            const offX = (imgW * s - scrW) / (imgW * s);
            const offY = (imgH * s - scrH) / (imgH * s);
            const scaleX = Math.max(1e-4, 1 - offX);
            const scaleY = Math.max(1e-4, 1 - offY);
            sx0 = (u0 - offX * 0.5) / scaleX;
            sy0 = (v0 - offY * 0.5) / scaleY;
            sx1 = (u1 - offX * 0.5) / scaleX;
            sy1 = (v1 - offY * 0.5) / scaleY;
        }

        const cx0 = Math.max(0, Math.min(1, sx0));
        const cy0 = Math.max(0, Math.min(1, sy0));
        const cx1 = Math.max(0, Math.min(1, sx1));
        const cy1 = Math.max(0, Math.min(1, sy1));
        if (cx1 <= cx0 || cy1 <= cy0)
            return Qt.vector4d(0, 0, 0, 0);
        return Qt.vector4d(cx0, cy0, cx1 - cx0, cy1 - cy0);
    }

    function b(i) {
        return WallpaperGlowService.bands[i] || 0;
    }

    ShaderEffect {
        id: effect
        x: root.screenCrop.x * root.width
        y: root.screenCrop.y * root.height
        width: root.screenCrop.z * root.width
        height: root.screenCrop.w * root.height
        opacity: root.shown && root.screenCrop.z > 0 && root.screenCrop.w > 0 ? 1 : 0
        visible: opacity > 0 && width >= 1 && height >= 1
        blending: true

        Behavior on opacity {
            enabled: !Theme.reduceMotion
            NumberAnimation {
                duration: Theme.expressiveDurations.expressiveEffects
                easing.type: Easing.InOutQuad
            }
        }

        property var coreTex: root.coreTex
        property var infoTex: root.infoTex
        property var distTex: root.distTex
        property var colorTex: root.colorTex
        property vector4d cropRect: root.screenCrop
        property real spotColors: WallpaperGlowService.colorChoice === "accent" || !root.mask?.colors ? 0 : 1

        property real fillMode: root.fillMode
        property real imgW: root.mask ? root.mask.width : 1
        property real imgH: root.mask ? root.mask.height : 1
        property real scrW: root.width
        property real scrH: root.height

        property real mode: ({
                "sync": 0,
                "bands": 1,
                "flow": 2,
                "sparkle": 3,
                "spectrum": 4
            })[WallpaperGlowService.mode] ?? 1
        property real time: WallpaperGlowService.shaderTime
        property real level: WallpaperGlowService.level
        property real idle: WallpaperGlowService.idleValue
        property real strength: WallpaperGlowService.strength
        property real bloom: WallpaperGlowService.bloom
        property real speed: WallpaperGlowService.speed
        property color color: WallpaperGlowService.colorChoice === "accent" || !root.mask ? Theme.primary : root.mask.color

        property vector4d b0: Qt.vector4d(root.b(0), root.b(1), root.b(2), root.b(3))
        property vector4d b1: Qt.vector4d(root.b(4), root.b(5), root.b(6), root.b(7))
        property vector4d b2: Qt.vector4d(root.b(8), root.b(9), root.b(10), root.b(11))
        property vector4d b3: Qt.vector4d(root.b(12), root.b(13), root.b(14), root.b(15))
        property vector4d beatTime: WallpaperGlowService.beatTime
        property vector4d beatStrength: WallpaperGlowService.beatStrength

        fragmentShader: Qt.resolvedUrl("../Shaders/qsb/wallpaper_glow.frag.qsb")
    }
}
