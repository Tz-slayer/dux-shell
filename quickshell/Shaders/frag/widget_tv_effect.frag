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
    float aa = smoothstep(0.0, 0.006, min(edge.x, edge.y));
    return texture(source, uv) * aa;
}

// Classic CRT television turn-off / turn-on collapse into horizontal beam then central dot.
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

    float phase1 = smoothstep(0.0, 0.55, p);
    float phase2 = smoothstep(0.5, 1.0, p);

    float scaleY = max(1.0 - phase1 * 0.985, 0.015);
    float scaleX = max(1.0 - phase2 * 0.985, 0.015);

    vec2 uv = vec2(
        (qt_TexCoord0.x - 0.5) / scaleX + 0.5,
        (qt_TexCoord0.y - 0.5) / scaleY + 0.5
    );

    vec4 tex = sampleWidget(uv);

    // Brighten beam as CRT scanlines compress into a tight phosphor line & dot
    float beamHeat = phase1 * 0.65;
    vec3 heated = mix(tex.rgb, vec3(0.85, 0.93, 1.0) * tex.a, beamHeat);
    vec4 beamCol = vec4(heated, tex.a);

    float fade = 1.0 - smoothstep(0.82, 1.0, p);
    fragColor = beamCol * (fade * ubuf.qt_Opacity);
}
