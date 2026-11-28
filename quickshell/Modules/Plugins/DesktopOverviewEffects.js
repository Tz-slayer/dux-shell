.pragma library

const EFFECTS = {
    "minimal": { shader: "", exitMs: 160, enterMs: 220, useBezier: true },
    "aperture-panels": { shader: "widget_aperture.frag.qsb", exitMs: 420, enterMs: 420, useBezier: false },
    "apparition": { shader: "widget_apparition.frag.qsb", exitMs: 400, enterMs: 400, useBezier: false },
    "doom": { shader: "widget_doom.frag.qsb", exitMs: 460, enterMs: 460, useBezier: false },
    "glitch": { shader: "widget_glitch.frag.qsb", exitMs: 380, enterMs: 380, useBezier: false },
    "glide": { shader: "widget_glide.frag.qsb", exitMs: 320, enterMs: 340, useBezier: true },
    "hexagon": { shader: "widget_hexagon.frag.qsb", exitMs: 480, enterMs: 480, useBezier: false },
    "morph": { shader: "widget_morph.frag.qsb", exitMs: 440, enterMs: 440, useBezier: false },
    "tv-glitch": { shader: "widget_tv_glitch.frag.qsb", exitMs: 400, enterMs: 400, useBezier: false },
    "wormhole": { shader: "widget_wormhole.frag.qsb", exitMs: 440, enterMs: 440, useBezier: false },
    "tv-effect": { shader: "widget_tv_effect.frag.qsb", exitMs: 360, enterMs: 360, useBezier: false },
    "pixel-wipe": { shader: "widget_pixel_wipe.frag.qsb", exitMs: 420, enterMs: 420, useBezier: false }
};

function getEffect(id) {
    return EFFECTS[id] ?? EFFECTS["minimal"];
}
