#version 450

// Shimmer: the default edge glow look. A per-pixel gaussian light field on
// each physical screen side edge, vertically centred on the notification
// island, breathing inward with a subtle wave growing toward the screen
// centre. The window unmaps between bursts, so this only renders while a
// breath is in flight.

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float widthPx;       // strip width in px (edgeGlowSpreadRatio of screen)
    float heightPx;      // full screen height
    float edgeLeft;      // 1.0: the physical edge is x=0, 0.0: x=widthPx
    float originY;       // island centre y in px
    float sigmaAlongPx;  // vertical falloff, derived from the island height
    float breath;        // 0..1, the one animated value
    float intensity;     // burst peak from the settings slider
    float time;          // seconds since the burst started
    vec4 tint;           // straight (non-premultiplied) rgba
} ubuf;

void main() {
    vec2 px = qt_TexCoord0 * vec2(ubuf.widthPx, ubuf.heightPx);
    float dIn = ubuf.edgeLeft > 0.5 ? px.x : ubuf.widthPx - px.x;
    float dAlong = px.y - ubuf.originY;

    // Shared inward envelope; reach swells with the breath so brightness and
    // spread move together.
    float sigmaIn = max(ubuf.widthPx * mix(0.22, 0.30, ubuf.breath), 1e-4);
    float inward = exp(-pow(dIn / sigmaIn, 2.0));

    float reachAlong = ubuf.sigmaAlongPx * mix(0.85, 1.10, ubuf.breath);
    float broad = inward * exp(-pow(dAlong / max(reachAlong, 1e-4), 2.0));

    // Tight core gives the light depth without a second draw.
    float core = exp(-pow(dIn / max(ubuf.widthPx * 0.10, 1e-4), 2.0))
               * exp(-pow(dAlong / max(reachAlong * 0.5, 1e-4), 2.0));
    float base = 0.62 * broad + 0.38 * core;

    // A slow wave growing inward from the physical edge toward the centre.
    float shimmer = 1.0 + 0.07 * sin(6.2831853 * dIn / 483.0 - ubuf.time * 2.2);

    float a = ubuf.intensity * ubuf.qt_Opacity * base * ubuf.breath * shimmer;
    a = max(a, 0.0);
    fragColor = vec4(ubuf.tint.rgb * a, a);
}
