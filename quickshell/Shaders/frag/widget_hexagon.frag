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

// Returns vec4(localU, localV, hexIdX, hexIdY) for pointy-top hexagons.
vec4 hexCoords(vec2 uv) {
    vec2 r = vec2(1.0, 1.7320508);
    vec2 h = r * 0.5;
    vec2 a = mod(uv, r) - h;
    vec2 b = mod(uv - h, r) - h;
    vec2 gv = dot(a, a) < dot(b, b) ? a : b;
    vec2 id = uv - gv;
    return vec4(gv.x, gv.y, id.x, id.y);
}

float hexDist(vec2 p) {
    p = abs(p);
    return max(dot(p, normalize(vec2(1.0, 1.7320508))), p.x);
}

vec4 sampleWidget(vec2 uv) {
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
        return vec4(0.0);
    return texture(source, uv);
}

// Sci-fi hexagonal grid dissolve with glowing wireframe borders.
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
    float hexSize = clamp(min(size.x, size.y) * 0.13, 14.0, 30.0);
    vec2 gridUV = (qt_TexCoord0 * size) / hexSize;
    vec4 hc = hexCoords(gridUV);

    float rnd = hash21(hc.zw + vec2(ubuf.seedX * 19.0, ubuf.seedY * 29.0));
    float sweep = mix(qt_TexCoord0.y, rnd, 0.65);
    float tileP = clamp((p * 1.45 - sweep * 0.45), 0.0, 1.0);

    float edge = 0.5 - hexDist(hc.xy); // 0 on hex boundary, ~0.5 at center
    float tileScale = max(1.0 - tileP * 0.35, 0.01);
    vec2 cellCenterPx = hc.zw * hexSize;
    vec2 localSamplePx = cellCenterPx + hc.xy * hexSize / tileScale;
    vec4 tex = sampleWidget(localSamplePx / size);

    // Glow along hex border peaks while each tile dissolves, masked to widget content
    float contentAlpha = max(tex.a, texture(source, qt_TexCoord0).a);
    float wireMask = smoothstep(0.08, 0.0, edge);
    float glowPulse = sin(tileP * 3.14159265) * smoothstep(0.0, 0.15, p);
    float glowAlpha = clamp(wireMask * glowPulse * 0.9 * smoothstep(0.0, 0.12, contentAlpha), 0.0, 1.0);
    vec3 glowCol = mix(vec3(0.15, 0.82, 1.0), vec3(0.65, 0.35, 1.0), rnd);

    float tileFade = 1.0 - smoothstep(0.15, 0.92, tileP);
    vec4 basePart = tex * tileFade;
    vec4 wirePart = vec4(glowCol * glowAlpha, glowAlpha);

    fragColor = (basePart * (1.0 - glowAlpha * 0.4) + wirePart) * ubuf.qt_Opacity;
}
