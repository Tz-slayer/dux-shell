// Wallpaper Glow fragment shader: additive light layer driven by C++ glow masks
// and shared AudioAnalysisService bands/beats.
// Alpha = 0 with premultiplied rgb > 0 blends purely additively onto the wallpaper.

#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;

    float fillMode;     // 0 stretch, 1 fit, 2 crop
    float imgW;
    float imgH;
    float scrW;
    float scrH;
    vec4 cropRect;      // (x, y, w, h) normalized screen sub-rect covered by ShaderEffect

    float mode;         // 0 sync, 1 bands, 2 flow, 3 sparkle, 4 spectrum
    float time;
    float level;
    float idle;
    float strength;
    float bloom;
    float speed;
    vec4 color;
    float spotColors;

    vec4 b0;
    vec4 b1;
    vec4 b2;
    vec4 b3;
    vec4 beatTime;
    vec4 beatStrength;
} ubuf;

layout(binding = 1) uniform sampler2D coreTex;
layout(binding = 2) uniform sampler2D infoTex;
layout(binding = 3) uniform sampler2D distTex;
layout(binding = 4) uniform sampler2D colorTex;

vec2 imageUV(vec2 uv) {
    vec2 scr = vec2(ubuf.scrW, ubuf.scrH);
    vec2 img = vec2(ubuf.imgW, ubuf.imgH);
    if (ubuf.fillMode < 0.5)
        return uv;
    if (ubuf.fillMode < 1.5) {
        float s = min(scr.x / img.x, scr.y / img.y);
        vec2 off = (scr - img * s) * 0.5;
        return ((uv * scr) - off) / (img * s);
    }
    float s = max(scr.x / img.x, scr.y / img.y);
    vec2 off = (img * s - scr) / (img * s);
    return uv * (vec2(1.0) - off) + off * 0.5;
}

float bandAt(int idx) {
    int grp = idx >> 2;
    int ch = idx & 3;
    vec4 v = grp == 0 ? ubuf.b0 : (grp == 1 ? ubuf.b1 : (grp == 2 ? ubuf.b2 : ubuf.b3));
    return ch == 0 ? v.x : (ch == 1 ? v.y : (ch == 2 ? v.z : v.w));
}

float band(float p) {
    float x = clamp(p, 0.0, 1.0) * 15.0;
    int i = int(floor(x));
    int j = min(i + 1, 15);
    return mix(bandAt(i), bandAt(j), fract(x));
}

float hash(float n) {
    return fract(sin(n * 12.9898) * 43758.5453);
}

void main() {
    vec2 screenUV = vec2(
        ubuf.cropRect.x + qt_TexCoord0.x * ubuf.cropRect.z,
        ubuf.cropRect.y + qt_TexCoord0.y * ubuf.cropRect.w
    );
    vec2 uv = imageUV(screenUV);
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) {
        fragColor = vec4(0.0);
        return;
    }

    vec4 info = texture(infoTex, uv);
    float halo = info.r;
    if (halo < 0.004) {
        fragColor = vec4(0.0);
        return;
    }
    float core = texture(coreTex, uv).r;
    float pos = info.g;
    float phase = info.b;
    float dist = ubuf.mode > 1.5 && ubuf.mode < 2.5 ? texture(distTex, uv).r : 0.0;

    float drive = 0.0;
    if (ubuf.mode < 0.5) {
        drive = ubuf.level;
    } else if (ubuf.mode < 1.5) {
        drive = band(pos) * 1.25;
    } else if (ubuf.mode < 2.5) {
        float width = 0.035;
        for (int k = 0; k < 4; k++) {
            float t = ubuf.time - ubuf.beatTime[k];
            if (t < 0.0 || t > 6.0)
                continue;
            float front = t * ubuf.speed;
            float d = (dist - front) / width;
            float trail = d < 0.0 ? exp(d * 0.35) : exp(-d * d);
            drive += ubuf.beatStrength[k] * trail * exp(-t * 0.9);
        }
        drive += ubuf.level * 0.25;
    } else if (ubuf.mode < 3.5) {
        float rate = 5.0 + phase * 9.0;
        float z = ubuf.time * rate + phase * 97.0;
        float a = hash(floor(z) + phase * 311.0);
        float b = hash(floor(z) + 1.0 + phase * 311.0);
        float flicker = mix(a, b, smoothstep(0.0, 1.0, fract(z)));
        float push = band(0.35 + pos * 0.6) * 1.3 + ubuf.level * 0.35;
        drive = push * (0.25 + 0.95 * flicker * flicker);
    } else {
        drive = band(screenUV.x) * 1.3;
    }

    drive = max(drive, 0.0) + ubuf.idle;
    float light = core * ubuf.strength * drive + halo * ubuf.bloom * drive * 0.55;
    light = light / (1.0 + 0.35 * light);
    vec3 tone = ubuf.spotColors > 0.5 ? texture(colorTex, uv).rgb : ubuf.color.rgb;
    vec3 rgb = tone * light;
    rgb += vec3(1.0, 0.92, 0.8) * max(0.0, core * drive * ubuf.strength - 0.9) * 0.35;
    fragColor = vec4(rgb, 0.0) * ubuf.qt_Opacity;
}
