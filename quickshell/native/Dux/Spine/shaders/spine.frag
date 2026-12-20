#version 440

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) in vec4 vDarkColor;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    mat4 mvp;
    float qt_Opacity;
    float layerOpacity;
    float twoColor;
    float premulTexture;
    float effectMode;
    float uvAspect;
    float pad1;
    float pad2;
    vec4 effectA;
    vec4 effectB;
    vec4 effectC;
    vec4 effectD;
    vec4 effectE;
    vec4 effectF;
};

layout(binding = 1) uniform sampler2D diffuse;

void main()
{
    vec4 tex = texture(diffuse, vUv);
    vec3 straightRgb = tex.rgb;
    if (premulTexture > 0.5 && tex.a > 1e-5) {
        straightRgb /= tex.a;
    }

    float finalAlpha = clamp(tex.a * vColor.a * qt_Opacity * layerOpacity, 0.0, 1.0);
    vec3 premulRgb;
    if (twoColor > 0.5) {
        vec3 tc = ((tex.a - 1.0) * vDarkColor.a + 1.0 - straightRgb) * vDarkColor.rgb + straightRgb * vColor.rgb;
        premulRgb = tc * finalAlpha;
    } else if (premulTexture > 0.5) {
        premulRgb = tex.rgb * vColor.rgb * (vColor.a * qt_Opacity * layerOpacity);
    } else {
        premulRgb = tex.rgb * vColor.rgb * finalAlpha;
    }

    if (twoColor <= 0.5 && (vDarkColor.r + vDarkColor.g + vDarkColor.b) > 0.0001) {
        float lum = dot(straightRgb, vec3(0.299, 0.587, 0.114));
        float glowDrive = max(vDarkColor.r, max(vDarkColor.g, vDarkColor.b));
        vec3 glowTone = vDarkColor.rgb / max(1e-5, glowDrive);
        float customTint = (effectMode > 3.5 && effectA.z > 0.5) ? 1.0 : 0.0;
        if (customTint > 0.5) {
            premulRgb = glowTone * (clamp(lum, 0.0, 1.0) * 0.86) * vColor.rgb * finalAlpha;
        }
        float coreMask = smoothstep(0.55, 0.92, lum) * smoothstep(0.22, 0.80, tex.a);
        float haloMask = pow(clamp(tex.a, 0.0, 1.0), 0.58) * smoothstep(0.24, 0.72, lum);
        float shimmer = (effectMode > 3.5)
            ? (0.90 + 0.10 * sin((vUv.x + vUv.y) * 46.0 - effectA.x * 7.5))
            : 1.0;
        float bloomAmt = (effectMode > 3.5) ? max(0.0, effectA.y) : 1.0;
        float coreAmt = coreMask * glowDrive * shimmer * (customTint > 0.5 ? 0.32 : 1.0);
        float haloAmt = haloMask * glowDrive * bloomAmt * 0.60;
        float light = coreAmt + haloAmt;
        light = light / (1.0 + 0.45 * light);
        vec3 glowRgb = glowTone * light;
        vec3 hotTint = mix(vec3(0.92, 0.98, 1.0), mix(glowTone, vec3(1.0), 0.35), customTint);
        glowRgb += hotTint * max(0.0, coreAmt - 0.75) * 0.28;
        premulRgb += glowRgb * qt_Opacity * layerOpacity;
        if (customTint > 0.5) {
            // Soft-shoulder compression preserves saturation hierarchy instead of clipping lighter tiers to white.
            float peak = max(premulRgb.r, max(premulRgb.g, premulRgb.b));
            if (peak > 1.0) {
                premulRgb /= (0.72 + 0.28 * peak);
            }
        }
    }

    if (effectMode > 0.5 && effectMode < 1.5) {
        float aspect = uvAspect > 0.0 ? uvAspect : 1.0;
        vec2 delta = vec2((vUv.x - effectA.x) * aspect, vUv.y - effectA.y);
        float dist = length(delta);
        float width = max(0.005, effectB.w);
        float ring = smoothstep(width, 0.0, abs(dist - effectA.z));
        float tail = smoothstep(max(width, effectA.z), 0.0, dist) * 0.18;
        float wave = (ring + tail) * effectA.w;
        premulRgb += effectB.rgb * wave * finalAlpha;
    }

    fragColor = vec4(premulRgb, finalAlpha);
}
