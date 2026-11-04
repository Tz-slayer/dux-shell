#version 450

// Neon: a thin crisp line hugging the physical screen edge, drawing itself
// out from the island in both directions with the inhale, holding, then
// retracting with the exhale. A faint flicker sells the tube.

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

float hash(float n) {
    return fract(sin(n) * 43758.5453);
}

// Distance to a vertical segment spanning [y0, y1] at x = lineX.
float sdSegment(vec2 px, float lineX, float y0, float y1) {
    float x = px.x - lineX;
    float y = clamp(px.y, y0, y1) - px.y;
    return length(vec2(x, y));
}

void main() {
    vec2 px = qt_TexCoord0 * vec2(ubuf.widthPx, ubuf.heightPx);
    float lineX = ubuf.edgeLeft > 0.5 ? 3.0 : ubuf.widthPx - 3.0;

    // The line draws out from the island with the inhale and retracts with
    // the exhale — the breath itself is the drawing progress.
    float halfLen = ubuf.breath * ubuf.heightPx * 0.5;
    float y0 = max(0.0, ubuf.originY - halfLen);
    float y1 = min(ubuf.heightPx, ubuf.originY + halfLen);

    float d = sdSegment(px, lineX, y0, y1);

    // Crisp tube core plus a soft halo.
    float tube = exp(-pow(d / 2.2, 2.0));
    float halo = 0.22 * exp(-pow(d / 11.0, 2.0));

    // Neon flicker: quantised brightness wobble.
    float flicker = 0.92 + 0.16 * hash(floor(ubuf.time * 18.0));

    float a = ubuf.intensity * ubuf.qt_Opacity * (tube + halo) * flicker;
    a = max(a, 0.0);
    fragColor = vec4(ubuf.tint.rgb * a, a);
}
