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
// Ported from skwd-paper PUZZLE_RIGHT_FRAG (MIT).
const ivec2 pr_size = ivec2(4, 4);
const float pr_pause = 0.1;
const float pr_dividerWidth = 0.005;

float pr_rand(vec2 co) {
    return fract(sin(dot(co, vec2(12.9898, 78.233))) * 43758.5453);
}

float pr_getDelta(vec2 p) {
    vec2 rectangleSize = 1.0 / vec2(pr_size);
    vec2 rectanglePos = floor(vec2(pr_size) * p);
    float top = rectangleSize.y * (rectanglePos.y + 1.0);
    float bottom = rectangleSize.y * rectanglePos.y;
    float left = rectangleSize.x * rectanglePos.x;
    float right = rectangleSize.x * (rectanglePos.x + 1.0);
    float minX = min(abs(p.x - left), abs(p.x - right));
    float minY = min(abs(p.y - top), abs(p.y - bottom));
    return min(minX, minY);
}

void main() {
    vec2 uv = qt_TexCoord0;
    float p = ubuf.progress;
    vec4 col;

    if (p < pr_pause) {
        float currentProg = p / pr_pause;
        float a = pr_getDelta(uv) < pr_dividerWidth ? 1.0 - currentProg : 1.0;
        col = mix(vec4(0.0, 0.0, 0.0, 1.0), sampleWithFillMode(source1, uv, ubuf.imageWidth1, ubuf.imageHeight1), a);
    } else if (p < 1.0 - pr_pause) {
        if (pr_getDelta(uv) < pr_dividerWidth) {
            col = vec4(0.0, 0.0, 0.0, 1.0);
        } else {
            float currentProg = (p - pr_pause) / (1.0 - pr_pause * 2.0);
            vec2 rectanglePos = floor(vec2(pr_size) * uv);
            float r = pr_rand(rectanglePos) - 0.1;
            float cp = smoothstep(0.0, 1.0 - r, currentProg);
            float rectangleSize = 1.0 / float(pr_size.x);
            float delta = rectanglePos.x * rectangleSize;
            float offset = rectangleSize / 2.0 + delta;
            vec2 q = uv;
            q.x = (q.x - offset) / abs(cp - 0.5) * 0.5 + offset;
            vec4 a = sampleWithFillMode(source1, q, ubuf.imageWidth1, ubuf.imageHeight1);
            vec4 b = sampleWithFillMode(source2, q, ubuf.imageWidth2, ubuf.imageHeight2);
            float s = step(abs(float(pr_size.x) * (uv.x - delta) - 0.5), abs(cp - 0.5));
            col = vec4(mix(b, a, step(cp, 0.5)).rgb * s, 1.0);
        }
    } else {
        float currentProg = (p - 1.0 + pr_pause) / pr_pause;
        float a = pr_getDelta(uv) < pr_dividerWidth ? currentProg : 1.0;
        col = mix(vec4(0.0, 0.0, 0.0, 1.0), sampleWithFillMode(source2, uv, ubuf.imageWidth2, ubuf.imageHeight2), a);
    }
    fragColor = col * ubuf.qt_Opacity;
}
