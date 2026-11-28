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

float hash21(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.12);
    return fract(p.x * p.y);
}

// Radial pixelated block wipe from widget center.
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

    vec2 size = vec2(max(ubuf.widgetWidth, 1.0), max(ubuf.widgetHeight, 1.0));
    float cellSize = clamp(min(size.x, size.y) * 0.055, 8.0, 14.0);
    vec2 gridDims = max(floor(size / cellSize), vec2(4.0));
    vec2 cell = floor(qt_TexCoord0 * gridDims);
    vec2 cellCenterUV = (cell + 0.5) / gridDims;

    // Sample crisp pixelated cell as wipe passes over it
    vec2 sampleUV = mix(qt_TexCoord0, cellCenterUV, smoothstep(0.0, 0.35, p));
    vec4 tex = texture(source, clamp(sampleUV, 0.0, 1.0));

    float distFromCenter = length(cellCenterUV - 0.5) / 0.7071;
    float rnd = hash21(cell + vec2(ubuf.seedX * 37.0, ubuf.seedY * 53.0));
    float order = ubuf.forOpening > 0.5
        ? mix(1.0 - distFromCenter, rnd, 0.45)
        : mix(distFromCenter, rnd, 0.45);

    float visible = step(p * 1.12, order + 0.12);
    float fade = 1.0 - smoothstep(0.78, 1.0, p);

    fragColor = tex * (visible * fade * ubuf.qt_Opacity);
}
