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

// Relativistic space-time wormhole with glowing event-horizon ring and chromatic lensing.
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

    float aspect = ubuf.widgetHeight > 0.0 ? ubuf.widgetWidth / ubuf.widgetHeight : 1.0;
    vec2 aspectScale = aspect >= 1.0 ? vec2(aspect, 1.0) : vec2(1.0, 1.0 / aspect);
    vec2 pos = (qt_TexCoord0 - 0.5) * aspectScale;
    float maxR = length(0.5 * aspectScale);
    float dist = length(pos);
    float rNorm = clamp(dist / max(maxR, 0.0001), 0.0, 1.5);

    float angle = (1.0 - clamp(rNorm, 0.0, 1.0)) * 5.2 * p;
    float s = sin(angle);
    float c = cos(angle);
    vec2 dir = dist > 0.0001 ? pos / dist : vec2(1.0, 0.0);
    vec2 rotDir = vec2(dot(dir, vec2(c, -s)), dot(dir, vec2(s, c)));

    // Funnel lensing pulls pixels radially into an expanding/collapsing wormhole throat
    float pull = rNorm / max(1.0 - p * 0.85, 0.15) + pow(p, 1.35) * 0.9;
    float chroma = 0.025 * p;

    vec2 uvR = (rotDir * (pull + chroma) * maxR) / aspectScale + 0.5;
    vec2 uvG = (rotDir * pull * maxR) / aspectScale + 0.5;
    vec2 uvB = (rotDir * max(pull - chroma, 0.0) * maxR) / aspectScale + 0.5;

    vec4 colR = sampleWidget(uvR);
    vec4 colG = sampleWidget(uvG);
    vec4 colB = sampleWidget(uvB);

    float alpha = max(colG.a, max(colR.a, colB.a) * 0.7);
    vec4 tex = vec4(colR.r, colG.g, colB.b, alpha);

    // Subtle glowing event horizon ring peaking mid-transition
    float ringRadius = mix(0.45, 0.04, p);
    float ringGlow = exp(-pow((rNorm - ringRadius) * 14.0, 2.0)) * sin(p * 3.14159265);
    float basePresence = smoothstep(0.0, 0.15, max(alpha, texture(source, qt_TexCoord0).a));
    float glowA = clamp(ringGlow * 0.75 * basePresence, 0.0, 1.0);
    vec3 ringCol = mix(vec3(0.48, 0.25, 1.0), vec3(0.18, 0.85, 1.0), 0.5 + 0.5 * sin(atan(pos.y, pos.x) * 3.0 + p * 8.0));

    float fade = 1.0 - smoothstep(0.65, 1.0, p);
    vec4 basePart = tex * fade;
    vec4 glowPart = vec4(ringCol * glowA, glowA);

    fragColor = (basePart * (1.0 - glowA * 0.35) + glowPart) * ubuf.qt_Opacity;
}
