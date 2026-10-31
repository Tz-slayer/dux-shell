#version 450

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D source1;  // Current wallpaper
layout(binding = 2) uniform sampler2D source2;  // Next wallpaper

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float progress;

    float fillMode;
    float imageWidth1;
    float imageHeight1;
    float imageWidth2;
    float imageHeight2;
    float screenWidth;
    float screenHeight;
    vec4 fillColor;
} ubuf;

vec2 calculateUV(vec2 uv, float imgWidth, float imgHeight) {
    vec2 transformedUV = uv;

    if (ubuf.fillMode < 0.5) {
        transformedUV = uv;
    }
    else if (ubuf.fillMode < 1.5) {
        float scale = min(ubuf.screenWidth / imgWidth, ubuf.screenHeight / imgHeight);
        vec2 scaledImageSize = vec2(imgWidth, imgHeight) * scale;
        vec2 offset = (vec2(ubuf.screenWidth, ubuf.screenHeight) - scaledImageSize) * 0.5;
        vec2 screenPixel = uv * vec2(ubuf.screenWidth, ubuf.screenHeight);
        vec2 imagePixel = (screenPixel - offset) / scale;
        transformedUV = imagePixel / vec2(imgWidth, imgHeight);
    }
    else if (ubuf.fillMode < 2.5) {
        float scale = max(ubuf.screenWidth / imgWidth, ubuf.screenHeight / imgHeight);
        vec2 scaledImageSize = vec2(imgWidth, imgHeight) * scale;
        vec2 offset = (scaledImageSize - vec2(ubuf.screenWidth, ubuf.screenHeight)) / scaledImageSize;
        transformedUV = uv * (vec2(1.0) - offset) + offset * 0.5;
    }
    else if (ubuf.fillMode < 3.5) {
        transformedUV = fract(uv * vec2(ubuf.screenWidth, ubuf.screenHeight) / vec2(imgWidth, imgHeight));
    }
    else if (ubuf.fillMode < 4.5) {
        vec2 tileUV = uv * vec2(ubuf.screenWidth, ubuf.screenHeight) / vec2(imgWidth, imgHeight);
        transformedUV = vec2(uv.x, fract(tileUV.y));
    }
    else if (ubuf.fillMode < 5.5) {
        vec2 tileUV = uv * vec2(ubuf.screenWidth, ubuf.screenHeight) / vec2(imgWidth, imgHeight);
        transformedUV = vec2(fract(tileUV.x), uv.y);
    }
    else {
        vec2 screenPixel = uv * vec2(ubuf.screenWidth, ubuf.screenHeight);
        vec2 imageOffset = (vec2(ubuf.screenWidth, ubuf.screenHeight) - vec2(imgWidth, imgHeight)) * 0.5;
        vec2 imagePixel = screenPixel - imageOffset;
        transformedUV = imagePixel / vec2(imgWidth, imgHeight);
    }

    return transformedUV;
}

vec4 sampleWithFillMode(sampler2D tex, vec2 uv, float imgWidth, float imgHeight) {
    vec2 transformedUV = calculateUV(uv, imgWidth, imgHeight);

    if (ubuf.fillMode >= 2.5 && ubuf.fillMode <= 5.5) {
        return texture(tex, transformedUV);
    }

    if (transformedUV.x < 0.0 || transformedUV.x > 1.0 ||
        transformedUV.y < 0.0 || transformedUV.y > 1.0) {
        return ubuf.fillColor;
    }

    return texture(tex, transformedUV);
}
// Ported from skwd-paper ZOOM_BLUR_PULL_FRAG (MIT).
const float zbp_PI = 3.14159265358979;
const float zbp_strength = 0.4;

float zbp_linear(float begin, float change, float duration, float time) {
    return change * time / duration + begin;
}

float zbp_expInOut(float begin, float change, float duration, float time) {
    if (time == 0.0)
        return begin;
    if (time == duration)
        return begin + change;
    time = time / (duration / 2.0);
    if (time < 1.0)
        return change / 2.0 * pow(2.0, 10.0 * (time - 1.0)) + begin;
    return change / 2.0 * (-pow(2.0, -10.0 * (time - 1.0)) + 2.0) + begin;
}

float zbp_sinInOut(float begin, float change, float duration, float time) {
    return -change / 2.0 * (cos(zbp_PI * time / duration) - 1.0) + begin;
}

float zbp_rand(vec2 co) {
    return fract(sin(dot(co.xy, vec2(12.9898, 78.233))) * 43758.5453);
}

vec4 zbp_crossFade(vec2 uv, float dissolve) {
    return mix(sampleWithFillMode(source1, uv, ubuf.imageWidth1, ubuf.imageHeight1),
               sampleWithFillMode(source2, uv, ubuf.imageWidth2, ubuf.imageHeight2), dissolve);
}

void main() {
    vec2 uv = qt_TexCoord0;
    float p = ubuf.progress;
    vec2 center = vec2(zbp_linear(0.25, 0.5, 1.0, p), 0.5);
    float dissolve = zbp_expInOut(0.0, 1.0, 1.0, p);
    float strength = zbp_sinInOut(0.0, zbp_strength, 0.5, p);

    if (strength < 0.005) {
        fragColor = zbp_crossFade(uv, dissolve) * ubuf.qt_Opacity;
        return;
    }

    vec4 color = vec4(0.0);
    float total = 0.0;
    vec2 toCenter = center - uv;
    float offset = zbp_rand(uv);
    for (int i = 0; i <= 12; i++) {
        float percent = (float(i) + offset) / 12.0;
        float weight = 4.0 * (percent - percent * percent);
        color += zbp_crossFade(uv + toCenter * percent * strength, dissolve) * weight;
        total += weight;
    }
    fragColor = (color / total) * ubuf.qt_Opacity;
}
