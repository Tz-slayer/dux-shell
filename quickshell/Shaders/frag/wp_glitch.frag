// ===== wp_glitch.frag =====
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

// Ported from liixini/shaders crosshatch (MIT), itself from skwd-wall.
float ch_rand(vec2 co) {
    return fract(sin(dot(co.xy, vec2(12.9898, 78.233))) * 43758.5453);
}

// Ported from liixini/shaders glitch (MIT), itself from skwd-wall.
float gh(float n) {
    return fract(sin(n) * 43758.5453);
}

void main() {
    vec2 uv = qt_TexCoord0;
    vec4 color1 = sampleWithFillMode(source1, uv, ubuf.imageWidth1, ubuf.imageHeight1);

    float p = ubuf.progress;
    float intensity = (1.0 - p) * (1.0 - p);
    float tick = floor(p * 60.0);

    vec2 offR = vec2(gh(tick * 1.13) - 0.5, gh(tick * 2.37) - 0.5) * intensity * 0.12;
    vec2 offG = vec2(gh(tick * 3.71) - 0.5, gh(tick * 4.19) - 0.5) * intensity * 0.12;
    vec2 offB = vec2(gh(tick * 5.53) - 0.5, gh(tick * 6.91) - 0.5) * intensity * 0.12;

    float slice = floor(uv.y * 20.0);
    float sliceOffset = (gh(slice + tick) - 0.5) * intensity * 0.08;

    vec4 r = sampleWithFillMode(source2, uv + offR + vec2(sliceOffset * 0.7, 0.0), ubuf.imageWidth2, ubuf.imageHeight2);
    vec4 g = sampleWithFillMode(source2, uv + offG + vec2(sliceOffset * -0.5, 0.0), ubuf.imageWidth2, ubuf.imageHeight2);
    vec4 b = sampleWithFillMode(source2, uv + offB + vec2(sliceOffset * 0.3, 0.0), ubuf.imageWidth2, ubuf.imageHeight2);
    vec4 glitched = vec4(r.r, g.g, b.b, max(max(r.a, g.a), b.a));

    float bigGlitch = step(0.85, gh(tick * 0.77));
    vec2 shift = vec2((gh(tick * 1.5) - 0.5) * 0.06 * bigGlitch * intensity, 0.0);
    vec4 shifted = sampleWithFillMode(source2, uv + shift, ubuf.imageWidth2, ubuf.imageHeight2);
    glitched = mix(glitched, shifted, bigGlitch * intensity * 0.4);

    float scanline = 1.0 - sin(uv.y * ubuf.screenHeight * 3.14159) * 0.06 * intensity;
    glitched.rgb *= scanline;

    float alpha = smoothstep(0.0, 0.15, p);
    fragColor = mix(color1, glitched, alpha) * ubuf.qt_Opacity;
}
