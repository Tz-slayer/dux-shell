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

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 3; i++) {
        v += a * valueNoise(p);
        p *= 2.02;
        a *= 0.5;
    }
    return v;
}

vec4 sampleWidget(vec2 uv) {
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
        return vec4(0.0);
    vec2 edge = min(uv, 1.0 - uv);
    float aa = smoothstep(0.0, 0.005, min(edge.x, edge.y));
    return texture(source, uv) * aa;
}

// Organic fluid morph and noisy edge erosion.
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

    vec2 seed = vec2(ubuf.seedX, ubuf.seedY) * 13.0;
    float n1 = fbm(qt_TexCoord0 * 4.5 + seed + vec2(0.0, p * 1.5));
    float n2 = fbm(qt_TexCoord0 * 4.5 + seed.yx + vec2(p * 1.5, 0.0));
    vec2 flow = (vec2(n1, n2) - 0.5) * 0.22 * p;

    float zoom = 1.0 - p * 0.14;
    vec2 uv = (qt_TexCoord0 - 0.5) / max(zoom, 0.05) + 0.5 + flow;
    vec4 tex = sampleWidget(uv);

    float erode = smoothstep(p * 1.15 - 0.18, p * 1.15 + 0.06, n1 + 0.12);
    float fade = 1.0 - smoothstep(0.65, 1.0, p);

    fragColor = tex * (erode * fade * ubuf.qt_Opacity);
}
