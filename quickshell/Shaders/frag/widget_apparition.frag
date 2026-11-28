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
        p *= 2.05;
        a *= 0.5;
    }
    return v;
}

vec2 whirl(vec2 coords, float warping, float rotation) {
    float r = clamp(length(coords), 0.0, 1.0);
    float angle = pow(1.0 - r, 2.0) * warping + rotation;
    float s = sin(angle);
    float c = cos(angle);
    return vec2(dot(coords, vec2(c, -s)), dot(coords, vec2(s, c)));
}

vec4 sampleWidget(vec2 uv) {
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
        return vec4(0.0);
    vec2 edge = min(uv, 1.0 - uv);
    float aa = smoothstep(0.0, 0.005, min(edge.x, edge.y));
    return texture(source, uv) * aa;
}

// Burn-My-Windows Apparition: tremble, radial suction, swirl, and wispy void dissolution.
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

    vec2 center = vec2(0.5) + (vec2(ubuf.seedX, ubuf.seedY) - 0.5) * 0.08;
    float aspect = ubuf.widgetHeight > 0.0 ? ubuf.widgetWidth / ubuf.widgetHeight : 1.0;
    vec2 aspectScale = aspect >= 1.0 ? vec2(aspect, 1.0) : vec2(1.0, 1.0 / aspect);

    vec2 coords = (qt_TexCoord0 - center) * aspectScale;
    float maxRadius = length(0.5 * aspectScale);

    float tremble = p * (1.0 - p * 0.4) * 0.04;
    coords.x += tremble * sin((p + ubuf.seedX) * (1.0 + ubuf.seedX) * 20.0);
    coords.y += tremble * cos((p + ubuf.seedY) * (1.0 + ubuf.seedY) * 20.0);

    float dist = length(coords);
    if (dist > 0.0001)
        coords += p * (coords / dist) * maxRadius * 1.15;
    else
        coords += vec2(p * maxRadius * 1.15);

    coords = whirl(coords / max(maxRadius, 0.0001), 8.0 * p, p * 0.8) * maxRadius;
    vec2 uv = coords / aspectScale + center;

    vec4 tex = sampleWidget(uv);
    float n = fbm(uv * 5.0 + vec2(ubuf.seedX * 11.0, ubuf.seedY * 11.0));
    float wisp = smoothstep(p * 1.15 - 0.25, p * 1.15 + 0.05, n + 0.15);
    float fade = 1.0 - smoothstep(0.45, 1.0, p);

    fragColor = tex * (wisp * fade * ubuf.qt_Opacity);
}
