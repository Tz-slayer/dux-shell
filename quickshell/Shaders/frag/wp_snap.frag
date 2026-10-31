// ===== wp_snap.frag =====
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

// Ported from liixini/shaders snap (MIT), itself from skwd-wall.
float sn_hash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

void main() {
    vec2 uv = qt_TexCoord0;
    vec4 color1 = sampleWithFillMode(source1, uv, ubuf.imageWidth1, ubuf.imageHeight1);

    float p = ubuf.progress;
    float rp = 1.0 - p;
    float pixelLayer = floor(sn_hash(floor(uv * vec2(ubuf.screenWidth, ubuf.screenHeight))) * 10.0);

    vec4 result = vec4(0.0);
    vec2 target = vec2(1.0, 0.0);
    for (int i = 0; i < 10; i++) {
        float layer = float(i);
        float layerDelay = layer * 0.06;
        float layerP = clamp((rp - layerDelay) / (1.0 - layerDelay * 0.5), 0.0, 1.0);
        float t = layerP * layerP;
        float layerAlpha = 1.0 - smoothstep(0.3, 0.85, layerP);
        float lh = sn_hash(vec2(layer + 0.5, 0.0));
        vec2 layerTarget = target + vec2(-0.08 + lh * 0.16, -0.04 + lh * 0.08);
        float converge = t * 0.92;
        vec2 sampleUv = (uv - layerTarget * converge) / (1.0 - converge);
        vec4 color = sampleWithFillMode(source2, sampleUv, ubuf.imageWidth2, ubuf.imageHeight2);
        float belongs = step(abs(pixelLayer - layer), 0.5);
        result += color * belongs * layerAlpha;
    }

    vec4 baseColor = sampleWithFillMode(source2, uv, ubuf.imageWidth2, ubuf.imageHeight2);
    float baseAlpha = 1.0 - smoothstep(0.0, 0.1, rp);
    vec4 composition = baseColor * baseAlpha + result * (1.0 - baseAlpha);

    fragColor = mix(color1, vec4(composition.rgb, 1.0), composition.a) * ubuf.qt_Opacity;
}
