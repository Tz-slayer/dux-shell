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
// Ported from skwd-paper MOSAIC_TUMBLE_FRAG (MIT); thumbnail tiles are not
// available to a wallpaper shader, so this uses its old/new fallback branch.
const float mt_PI = 3.14159265358979323;
const int mt_endx = 2;
const int mt_endy = -1;

float mt_rand(vec2 v) {
    return fract(sin(dot(v.xy, vec2(12.9898, 78.233))) * 43758.5453);
}

float mt_cosInterp(float x) {
    return -cos(x * mt_PI) / 2.0 + 0.5;
}

void main() {
    vec2 p = qt_TexCoord0 - 0.5;
    float rpr = ubuf.progress * 2.0 - 1.0;
    float z = -(rpr * rpr * 2.0) + 3.0;
    vec2 rp = p * abs(z);
    float ci = mt_cosInterp(ubuf.progress);
    rp += mix(vec2(0.5, 0.5), vec2(float(mt_endx) + 0.5, float(mt_endy) + 0.5), ci * ci);

    vec2 mrp = mod(rp, 1.0);
    int cx = int(floor(rp.x));
    int cy = int(floor(rp.y));
    vec4 col;
    if (cx == mt_endx && cy == mt_endy) {
        col = sampleWithFillMode(source2, mrp, ubuf.imageWidth2, ubuf.imageHeight2);
    } else if (cx == 0 && cy == 0) {
        col = sampleWithFillMode(source1, mrp, ubuf.imageWidth1, ubuf.imageHeight1);
    } else {
        float r = mt_rand(floor(rp));
        float ang = float(int(r * 4.0)) * 0.5 * mt_PI;
        vec2 rotated = vec2(0.5) + mat2(cos(ang), -sin(ang), sin(ang), cos(ang)) * (mrp - vec2(0.5));
        col = r > 0.5
            ? sampleWithFillMode(source2, rotated, ubuf.imageWidth2, ubuf.imageHeight2)
            : sampleWithFillMode(source1, rotated, ubuf.imageWidth1, ubuf.imageHeight1);
    }
    fragColor = vec4(col.rgb, 1.0) * ubuf.qt_Opacity;
}
