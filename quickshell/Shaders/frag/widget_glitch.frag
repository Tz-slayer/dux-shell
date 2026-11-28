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

vec4 sampleWidget(vec2 uv) {
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
        return vec4(0.0);
    return texture(source, uv);
}

// Digital block & scanline glitch with RGB channel split.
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

    float stepT = floor(p * 18.0);
    vec2 seed = vec2(ubuf.seedX * 17.0, ubuf.seedY * 31.0);

    float bigRow = floor(qt_TexCoord0.y * 12.0);
    float fineRow = floor(qt_TexCoord0.y * 44.0);
    float blockCol = floor(qt_TexCoord0.x * 8.0);

    float bigRnd = hash21(vec2(bigRow, stepT) + seed);
    float fineRnd = hash21(vec2(fineRow, stepT * 1.7) + seed);
    float blockRnd = hash21(vec2(blockCol + bigRow * 7.0, stepT * 2.3) + seed);

    float tear = 0.0;
    if (bigRnd > 0.58)
        tear += (bigRnd - 0.58) * 0.45 * (bigRnd > 0.78 ? 1.0 : -1.0);
    if (fineRnd > 0.68)
        tear += (fineRnd - 0.68) * 0.28 * sin(fineRow + stepT);

    float strength = smoothstep(0.0, 0.35, p);
    float offsetX = tear * strength;
    float rgbSplit = (0.008 + 0.04 * p) * (0.4 + 0.6 * bigRnd);

    vec2 uvG = vec2(qt_TexCoord0.x + offsetX, qt_TexCoord0.y);
    vec2 uvR = vec2(uvG.x + rgbSplit, uvG.y);
    vec2 uvB = vec2(uvG.x - rgbSplit, uvG.y);

    vec4 r = sampleWidget(uvR);
    vec4 g = sampleWidget(uvG);
    vec4 b = sampleWidget(uvB);

    float dropMask = step(p * 0.92, blockRnd * 0.7 + fineRnd * 0.3);
    float fade = 1.0 - smoothstep(0.68, 1.0, p);

    vec4 col = vec4(r.r, g.g, b.b, max(g.a, max(r.a, b.a) * 0.7));
    fragColor = col * (dropMask * fade * ubuf.qt_Opacity);
}
