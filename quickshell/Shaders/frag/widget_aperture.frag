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

const float PI = 3.14159265359;

vec4 sampleWidget(vec2 uv) {
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
        return vec4(0.0);
    vec2 edge = min(uv, 1.0 - uv);
    float aa = smoothstep(0.0, 0.004, min(edge.x, edge.y));
    return texture(source, uv) * aa;
}

// Portal-inspired 8-blade mechanical iris aperture closing/opening over the widget.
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

    float angle = atan(pos.y, pos.x) + p * 0.75 + ubuf.seedX * 0.4;
    float sectors = 8.0;
    float sectorSize = 2.0 * PI / sectors;
    float sectorIdx = floor((angle + PI) / sectorSize);
    float localAngle = mod(angle + PI, sectorSize) - 0.5 * sectorSize;

    // Polygonal iris chord distance across 8 mechanical blades
    float bladeDist = length(pos) * cos(localAngle);
    float openRadius = maxR * 1.12 * (1.0 - smoothstep(0.0, 0.92, p));

    // Slight radial pull as panels close
    vec2 pullUV = (qt_TexCoord0 - 0.5) / mix(1.0, 0.82, p) + 0.5;
    vec4 tex = sampleWidget(pullUV);

    float aaWidth = max(0.006, 2.0 / max(min(ubuf.widgetWidth, ubuf.widgetHeight), 1.0));
    float insideOpen = 1.0 - smoothstep(openRadius - aaWidth, openRadius + aaWidth, bladeDist);

    // Portal orange & cyan rim glow right on the blade cutting seam
    float rimDist = abs(bladeDist - openRadius);
    float rimGlow = exp(-rimDist * 65.0) * smoothstep(0.0, 0.12, p) * (1.0 - smoothstep(0.85, 1.0, p));
    float seamGlow = exp(-abs(localAngle) * 28.0) * smoothstep(openRadius * 0.85, openRadius + 0.02, bladeDist) * 0.35;

    float isCyan = mod(sectorIdx, 2.0);
    vec3 portalCol = mix(vec3(1.0, 0.45, 0.08), vec3(0.15, 0.78, 1.0), isCyan);

    // Mask panel highlights to widget alpha footprint so transparent widgets never show a box
    float contentPresence = smoothstep(0.0, 0.15, max(tex.a, texture(source, qt_TexCoord0).a));
    vec4 widgetPart = tex * insideOpen;
    float glowAlpha = clamp((rimGlow * 0.85 + seamGlow * 0.5) * contentPresence, 0.0, 1.0);
    vec4 glowPart = vec4(portalCol * glowAlpha, glowAlpha);

    fragColor = (widgetPart * (1.0 - glowAlpha * 0.5) + glowPart) * ubuf.qt_Opacity;
}
