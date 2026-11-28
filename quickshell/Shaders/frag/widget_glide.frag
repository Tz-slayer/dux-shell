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

vec4 sampleWidget(vec2 uv) {
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
        return vec4(0.0);
    vec2 edge = min(uv, 1.0 - uv);
    float aa = smoothstep(0.0, 0.005, min(edge.x, edge.y));
    return texture(source, uv) * aa;
}

// Smooth 3D perspective glide & fade.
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

    float scale = max(1.0 - p * 0.16, 0.01);
    float yShift = (ubuf.forOpening > 0.5 ? -0.07 : 0.07) * p;
    vec2 centered = qt_TexCoord0 - vec2(0.5, 0.5 + yShift);

    // Subtle 3D perspective tilt around horizontal axis
    float perspective = 1.0 + centered.y * p * 0.36;
    vec2 uv = vec2(centered.x * perspective, centered.y * (1.0 + p * 0.1)) / scale + 0.5;

    float fade = 1.0 - smoothstep(0.1, 1.0, p);
    fragColor = sampleWidget(uv) * (fade * ubuf.qt_Opacity);
}
