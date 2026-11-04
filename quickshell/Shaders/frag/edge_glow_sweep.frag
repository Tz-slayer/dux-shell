#version 450

// Sweep: a comet of light races down the physical screen edge past the
// notification island — a bright rounded head with an exponential tail, gone
// as soon as it arrives. Motion first, not a static wash.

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

float hash(float n) {
    return fract(sin(n) * 43758.5453);
}

void main() {
    vec2 px = qt_TexCoord0 * vec2(ubuf.widthPx, ubuf.heightPx);
    float dIn = ubuf.edgeLeft > 0.5 ? px.x : ubuf.widthPx - px.x;
    float dAlong = px.y - ubuf.originY;

    // The comet sweeps from just above the top edge to just past the bottom.
    float sweepSecs = 0.9;
    float p = clamp(ubuf.time / sweepSecs, 0.0, 1.0);
    float eased = p * p * (3.0 - 2.0 * p);
    float headY = mix(-60.0, ubuf.heightPx + 60.0, eased);

    // Bright rounded head, exponential tail trailing above it.
    float behind = headY - px.y;
    float head = exp(-pow(behind / 26.0, 2.0));
    float tail = behind > 0.0 ? exp(-behind / 85.0) : 0.0;
    float comet = 1.5 * head + 0.5 * tail;

    // The comet fades once it has arrived, so it never lingers parked.
    float gone = exp(-max(ubuf.time - sweepSecs, 0.0) * 3.5);

    // Inward cross-section of the beam.
    float sigmaIn = max(ubuf.widthPx * mix(0.20, 0.30, ubuf.breath), 1e-4);
    float inward = exp(-pow(dIn / sigmaIn, 2.0));

    // Brightest beside the island, but the comet stays visible along the
    // whole edge as it passes.
    float islandBoost = 0.55 + 0.45 * exp(-pow(dAlong / max(ubuf.sigmaAlongPx * 1.3, 1e-4), 2.0));

    float a = ubuf.intensity * ubuf.qt_Opacity * ubuf.breath * comet * gone * inward * islandBoost;
    a = max(a, 0.0);
    fragColor = vec4(ubuf.tint.rgb * a, a);
}
