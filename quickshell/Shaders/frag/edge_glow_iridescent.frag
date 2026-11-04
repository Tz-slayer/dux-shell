#version 450

// Iridescent: the breathing edge glow with its colour flowing — the tint's
// hue rotates over time and drifts along the edge, so the light itself
// shimmers through the palette instead of staying fixed.

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float widthPx;
    float heightPx;
    float edgeLeft;
    float originY;
    float sigmaAlongPx;
    float breath;
    float intensity;
    float time;
    vec4 tint;
} ubuf;

// Hue rotation about the luminance axis (YIQ), angle in radians.
vec3 hueShift(vec3 c, float angle) {
    float cosA = cos(angle);
    float sinA = sin(angle);
    mat3 m = mat3(
        0.299, 0.587, 0.114,
        0.299, 0.587, 0.114,
        0.299, 0.587, 0.114) * 0.0
      + mat3(
        0.809, 0.587, 0.114,
       -0.272, 0.523, 0.114,
       -0.537, 0.110, 0.888) * cosA
      + mat3(
       -0.101, 0.299, 0.299,
        0.525, -0.028, 0.299,
       -0.424, -0.271, 0.413) * sinA;
    return clamp(c * m, 0.0, 1.0);
}

void main() {
    vec2 px = qt_TexCoord0 * vec2(ubuf.widthPx, ubuf.heightPx);
    float dIn = ubuf.edgeLeft > 0.5 ? px.x : ubuf.widthPx - px.x;
    float dAlong = px.y - ubuf.originY;

    float sigmaIn = max(ubuf.widthPx * mix(0.22, 0.30, ubuf.breath), 1e-4);
    float inward = exp(-pow(dIn / sigmaIn, 2.0));

    float reachAlong = ubuf.sigmaAlongPx * mix(0.9, 1.15, ubuf.breath);
    float broad = inward * exp(-pow(dAlong / max(reachAlong, 1e-4), 2.0));

    float core = exp(-pow(dIn / max(ubuf.widthPx * 0.10, 1e-4), 2.0))
               * exp(-pow(dAlong / max(reachAlong * 0.5, 1e-4), 2.0));
    float base = 0.62 * broad + 0.38 * core;

    // The hue drifts along the edge and cycles through the burst.
    float angle = ubuf.time * 1.6 + dAlong / 300.0 * 0.9;
    vec3 flowing = hueShift(ubuf.tint.rgb, angle);

    float a = ubuf.intensity * ubuf.qt_Opacity * base * ubuf.breath;
    a = max(a, 0.0);
    fragColor = vec4(flowing * a, a);
}
