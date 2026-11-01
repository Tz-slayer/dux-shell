// ===== widget_mask.frag =====
#version 450

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D source;  // The widget layer, premultiplied
layout(binding = 2) uniform sampler2D mask;    // Depth occlusion mask, coverage in alpha

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
} ubuf;

// MultiEffect's mask collapses to a hard step, which erases the feather band
// the depth engine drew. Sampling the mask alpha directly keeps it.
void main() {
    vec4 src = texture(source, qt_TexCoord0);
    float cover = texture(mask, qt_TexCoord0).a;
    float keep = 1.0 - cover;

    fragColor = vec4(src.rgb * keep, src.a * keep) * ubuf.qt_Opacity;
}
