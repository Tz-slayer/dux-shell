#version 450

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D source;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float progress;
    float forOpening;
    float widgetWidth;
    float widgetHeight;
    float seedX;
    float seedY;
} ubuf;

float hash11(float p) {
    p = fract(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return fract(p);
}

// Classic Doom vertical column melt.
void main() {
    float p = clamp(ubuf.progress, 0.0, 1.0);
    if (p <= 0.0001) {
        fragColor = texture(source, qt_TexCoord0) * ubuf.qt_Opacity;
        return;
    }
    if (p >= 0.9999) {
        fragColor = vec4(0.0);
        return;
    }

    float cols = max(floor(ubuf.widgetWidth / 5.0), 8.0);
    float colIdx = floor(qt_TexCoord0.x * cols);
    float colNorm = colIdx / cols;

    float rnd = hash11(colIdx + floor(ubuf.seedX * 100.0));
    float neighbor = hash11(colIdx + 1.0 + floor(ubuf.seedX * 100.0));
    float delay = (mix(rnd, neighbor, 0.35) * 0.42 + 0.1 * sin(colNorm * 22.0 + ubuf.seedY * 6.2831)) * 0.85;

    float colP = clamp((p - delay * 0.5) / max(1.0 - delay * 0.5, 0.001), 0.0, 1.0);
    float drop = pow(colP, 1.55) * 1.08;

    float ySample = ubuf.forOpening > 0.5 ? (qt_TexCoord0.y + drop) : (qt_TexCoord0.y - drop);
    if (ySample <= 0.0 || ySample >= 1.0) {
        fragColor = vec4(0.0);
        return;
    }

    float fade = 1.0 - smoothstep(0.75, 1.0, colP);
    fragColor = texture(source, vec2(qt_TexCoord0.x, ySample)) * (fade * ubuf.qt_Opacity);
}
