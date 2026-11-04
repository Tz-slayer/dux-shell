#version 450

// Stardust: hash-grid pseudo-particles drifting up along the physical screen
// edge, twinkling; a notification burst brightens the field beside the
// island. Stateless — every fragment evaluates its own cell's particle, no
// simulation state anywhere.

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float widthPx;
    float heightPx;
    float edgeLeft;
    float originY;
    float sigmaAlongPx;
    float breath;
    float intensity;
    float time;
    vec4 tint;
} ubuf;

vec2 hash2(vec2 c) {
    return fract(sin(vec2(dot(c, vec2(127.1, 311.7)), dot(c, vec2(269.5, 183.3)))) * 43758.5453);
}

void main() {
    vec2 px = qt_TexCoord0 * vec2(ubuf.widthPx, ubuf.heightPx);
    float dAlong = px.y - ubuf.originY;

    // One particle per grid cell; the particle drifts upward inside a tall
    // wrap-around lane and jitters horizontally within its cell.
    vec2 cell = vec2(16.0, 24.0);
    vec2 idx = floor(px / cell);
    vec2 rnd = hash2(idx);

    float lane = ubuf.heightPx + 2.0 * cell.y;
    float speed = 26.0 + 34.0 * rnd.y;
    float y = mod(px.y + ubuf.time * speed + rnd.x * lane, lane) - cell.y;
    vec2 centre = vec2(idx.x * cell.x + rnd.x * cell.x, y);

    // Twinkle phase per particle.
    float twinkle = 0.45 + 0.55 * sin(ubuf.time * (1.5 + 2.5 * rnd.y) + rnd.x * 40.0);

    // Round soft point.
    float d = length(px - centre);
    float point = exp(-pow(d / (2.2 + 1.8 * rnd.y), 2.0));

    // The burst brightens the field beside the island; ambient elsewhere.
    float islandBoost = 0.35 + 0.65 * exp(-pow(dAlong / max(ubuf.sigmaAlongPx * 1.3, 1e-4), 2.0));

    vec3 col = mix(ubuf.tint.rgb, vec3(1.0), 0.3 * rnd.x);
    float a = ubuf.intensity * ubuf.qt_Opacity * ubuf.breath * point * twinkle * islandBoost;
    a = max(a, 0.0);
    fragColor = vec4(col * a, a);
}
