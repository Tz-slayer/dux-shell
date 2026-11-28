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
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

vec4 sampleWidget(vec2 uv) {
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
        return vec4(0.0);
    return texture(source, uv);
}

// Retro analog VHS/CRT sync wave glitch with scanline snow.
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

    float pxY = qt_TexCoord0.y * max(ubuf.widgetHeight, 1.0);
    float tick = floor(p * 24.0);

    // Analog horizontal sync tear + wave roll
    float wave = sin(qt_TexCoord0.y * 18.0 + p * 26.0 + ubuf.seedX * 6.2831) * 0.035 * p;
    float rollBand = exp(-pow(fract(qt_TexCoord0.y + p * 1.8 + ubuf.seedY) - 0.5, 2.0) * 40.0);
    float tearRnd = hash21(vec2(floor(qt_TexCoord0.y * 28.0), tick + ubuf.seedX * 19.0));
    float xShift = wave + rollBand * (tearRnd - 0.5) * 0.18 * p;

    float bleed = 0.01 + 0.032 * p;
    vec2 uvG = vec2(qt_TexCoord0.x + xShift, qt_TexCoord0.y);
    vec4 r = sampleWidget(uvG + vec2(bleed, 0.0));
    vec4 g = sampleWidget(uvG);
    vec4 b = sampleWidget(uvG - vec2(bleed, 0.0));

    float alpha = max(g.a, max(r.a, b.a) * 0.75);
    vec3 rgb = vec3(r.r, g.g, b.b);

    // CRT scanline modulation + rolling static snow masked to content
    float scan = mix(1.0, 0.65 + 0.35 * sin(pxY * 1.6), p);
    float snow = (hash21(vec2(floor(qt_TexCoord0.x * 160.0), floor(pxY * 0.5) + tick)) - 0.5) * 0.55 * rollBand * p;
    rgb = rgb * scan + vec3(snow) * alpha;

    float fade = 1.0 - smoothstep(0.55, 1.0, p);
    vec4 col = vec4(clamp(rgb, 0.0, alpha), alpha);
    fragColor = col * (fade * ubuf.qt_Opacity);
}
