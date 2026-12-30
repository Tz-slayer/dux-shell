// Perspective 3x3 inverse homography spatial transform with depth shading and optional floor reflection.
// Expects premultiplied alpha source texture from Qt Quick ShaderEffectSource.

#version 450

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float depthFade;
    float reflection;
    vec4 invRow0;
    vec4 invRow1;
    vec4 invRow2;
} ubuf;

layout(binding = 1) uniform sampler2D source;

vec4 sampleWithDepth(vec2 uv, float wInv) {
    vec4 tex = texture(source, clamp(uv, vec2(0.0), vec2(1.0)));
    float depthRatio = clamp((1.0 / max(0.08, wInv)) - 1.0, -0.8, 1.5);
    float shade = 1.0 - ubuf.depthFade * 0.45 * max(0.0, depthRatio) + ubuf.depthFade * 0.12 * max(0.0, -depthRatio);
    return tex * max(0.15, shade);
}

void main() {
    vec3 p = vec3(qt_TexCoord0, 1.0);
    float sw = dot(ubuf.invRow2.xyz, p);
    if (sw <= 1e-4) {
        fragColor = vec4(0.0);
        return;
    }

    vec2 srcUv = vec2(dot(ubuf.invRow0.xyz, p), dot(ubuf.invRow1.xyz, p)) / sw;
    vec2 fw = max(fwidth(srcUv), vec2(0.0005));

    vec2 inLo = smoothstep(vec2(0.0) - fw, vec2(0.0) + fw, srcUv);
    vec2 inHi = smoothstep(vec2(1.0) + fw, vec2(1.0) - fw, srcUv);
    float mainMask = inLo.x * inLo.y * inHi.x * inHi.y;

    vec4 col = vec4(0.0);
    if (mainMask > 0.001) {
        col = sampleWithDepth(srcUv, sw) * mainMask;
    }

    if (ubuf.reflection > 0.01 && srcUv.y > 1.0 - fw.y && srcUv.y < 1.55) {
        float reflDist = max(0.0, srcUv.y - 1.0);
        vec2 reflUv = vec2(srcUv.x, 2.0 - srcUv.y);
        float horizMask = inLo.x * inHi.x;
        float seamMask = smoothstep(1.0 - fw.y, 1.0 + fw.y, srcUv.y) * smoothstep(1.55, 1.40, srcUv.y);
        float falloff = exp(-reflDist * 5.0) * ubuf.reflection * 0.52;
        float reflMask = horizMask * seamMask * falloff;
        if (reflMask > 0.001 && reflUv.y >= 0.0 && reflUv.y <= 1.0) {
            col += sampleWithDepth(reflUv, sw) * reflMask;
        }
    }

    fragColor = col * ubuf.qt_Opacity;
}
