#include "screenshot/screenshot_image.hpp"

#include <jpeglib.h>
#include <png.h>
#include <wayland-client-protocol.h>

#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace dms::screenshot {

namespace {

inline uint8_t tenBitToEight(uint32_t v) {
    return static_cast<uint8_t>(((v & 0x3FFU) * 255U + 511U) / 1023U);
}

int32_t inverseWlTransform(int32_t t) {
    switch (t) {
        case WL_OUTPUT_TRANSFORM_90: return WL_OUTPUT_TRANSFORM_270;
        case WL_OUTPUT_TRANSFORM_270: return WL_OUTPUT_TRANSFORM_90;
        default: return t;
    }
}

bool encodePngBytes(const ImageBuffer& img, std::vector<uint8_t>& out, std::string& errOut) {
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (png == nullptr) {
        errOut = "png_create_write_struct failed";
        return false;
    }
    png_infop info = png_create_info_struct(png);
    if (info == nullptr) {
        png_destroy_write_struct(&png, nullptr);
        errOut = "png_create_info_struct failed";
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        errOut = "libpng write failed";
        return false;
    }

    struct MemSink {
        std::vector<uint8_t>* buf;
    } sink{&out};

    png_set_write_fn(
        png,
        &sink,
        [](png_structp p, png_bytep data, png_size_t len) {
            auto* s = static_cast<MemSink*>(png_get_io_ptr(p));
            s->buf->insert(s->buf->end(), data, data + len);
        },
        [](png_structp) {});

    png_set_IHDR(
        png,
        info,
        static_cast<png_uint_32>(img.width),
        static_cast<png_uint_32>(img.height),
        8,
        PNG_COLOR_TYPE_RGBA,
        PNG_INTERLACE_NONE,
        PNG_COMPRESSION_TYPE_DEFAULT,
        PNG_FILTER_TYPE_DEFAULT);
    // Single SUB filter + level 2 slashes PNG encode time without meaningful size penalty.
    png_set_filter(png, 0, PNG_FILTER_SUB);
    png_set_compression_level(png, 2);
    png_write_info(png, info);

    std::vector<const uint8_t*> rows(static_cast<size_t>(img.height));
    const size_t rowStride = static_cast<size_t>(img.width) * 4U;
    for (int y = 0; y < img.height; ++y) {
        rows[static_cast<size_t>(y)] = img.rgba.data() + static_cast<size_t>(y) * rowStride;
    }
    png_write_image(png, const_cast<png_bytepp>(rows.data()));
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    return true;
}

struct JpegErrMgr {
    jpeg_error_mgr pub{};
    jmp_buf env{};
};

void onJpegErrorExit(j_common_ptr cinfo) {
    auto* mgr = reinterpret_cast<JpegErrMgr*>(cinfo->err);
    longjmp(mgr->env, 1);
}

bool encodeJpegBytes(const ImageBuffer& img, int quality, std::vector<uint8_t>& out, std::string& errOut) {
    jpeg_compress_struct cinfo{};
    JpegErrMgr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = onJpegErrorExit;

    unsigned char* memBuf = nullptr;
    unsigned long memSize = 0;
    if (setjmp(jerr.env)) {
        jpeg_destroy_compress(&cinfo);
        if (memBuf != nullptr) {
            std::free(memBuf);
        }
        errOut = "libjpeg encode failed";
        return false;
    }

    jpeg_create_compress(&cinfo);
    jpeg_mem_dest(&cinfo, &memBuf, &memSize);

    cinfo.image_width = static_cast<JDIMENSION>(img.width);
    cinfo.image_height = static_cast<JDIMENSION>(img.height);
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, std::clamp(quality, 1, 100), TRUE);
    jpeg_start_compress(&cinfo, TRUE);

    std::vector<uint8_t> rgbRow(static_cast<size_t>(img.width) * 3U);
    while (cinfo.next_scanline < cinfo.image_height) {
        const uint8_t* srcRow =
            img.rgba.data() + static_cast<size_t>(cinfo.next_scanline) * static_cast<size_t>(img.width) * 4U;
        for (int x = 0; x < img.width; ++x) {
            rgbRow[static_cast<size_t>(x) * 3U + 0U] = srcRow[static_cast<size_t>(x) * 4U + 0U];
            rgbRow[static_cast<size_t>(x) * 3U + 1U] = srcRow[static_cast<size_t>(x) * 4U + 1U];
            rgbRow[static_cast<size_t>(x) * 3U + 2U] = srcRow[static_cast<size_t>(x) * 4U + 2U];
        }
        JSAMPROW rowPtr[1] = {rgbRow.data()};
        jpeg_write_scanlines(&cinfo, rowPtr, 1);
    }

    jpeg_finish_compress(&cinfo);
    out.assign(memBuf, memBuf + memSize);
    jpeg_destroy_compress(&cinfo);
    if (memBuf != nullptr) {
        std::free(memBuf);
    }
    return true;
}

bool encodePpmBytes(const ImageBuffer& img, std::vector<uint8_t>& out) {
    const std::string header = "P6\n" + std::to_string(img.width) + " " + std::to_string(img.height) + "\n255\n";
    out.reserve(header.size() + static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 3U);
    out.insert(out.end(), header.begin(), header.end());
    for (int y = 0; y < img.height; ++y) {
        const uint8_t* row = img.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(img.width) * 4U;
        for (int x = 0; x < img.width; ++x) {
            out.push_back(row[static_cast<size_t>(x) * 4U + 0U]);
            out.push_back(row[static_cast<size_t>(x) * 4U + 1U]);
            out.push_back(row[static_cast<size_t>(x) * 4U + 2U]);
        }
    }
    return true;
}

}  // namespace

ImageBuffer normalizeShmPixels(
    const uint8_t* src, int width, int height, int stride, uint32_t wlShmFormat, bool yInverted) {
    ImageBuffer out;
    if (src == nullptr || width <= 0 || height <= 0 || stride <= 0) {
        return out;
    }
    out.width = width;
    out.height = height;
    out.rgba.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4U);

    for (int y = 0; y < height; ++y) {
        const int srcY = yInverted ? (height - 1 - y) : y;
        const uint8_t* sRow = src + static_cast<size_t>(srcY) * static_cast<size_t>(stride);
        uint8_t* dRow = out.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 4U;

        for (int x = 0; x < width; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            switch (wlShmFormat) {
                case WL_SHM_FORMAT_ARGB8888: {
                    const uint8_t* p = sRow + static_cast<size_t>(x) * 4U;
                    b = p[0]; g = p[1]; r = p[2]; a = p[3];
                    break;
                }
                case WL_SHM_FORMAT_XRGB8888: {
                    const uint8_t* p = sRow + static_cast<size_t>(x) * 4U;
                    b = p[0]; g = p[1]; r = p[2]; a = 255;
                    break;
                }
                case WL_SHM_FORMAT_ABGR8888: {
                    const uint8_t* p = sRow + static_cast<size_t>(x) * 4U;
                    r = p[0]; g = p[1]; b = p[2]; a = p[3];
                    break;
                }
                case WL_SHM_FORMAT_XBGR8888: {
                    const uint8_t* p = sRow + static_cast<size_t>(x) * 4U;
                    r = p[0]; g = p[1]; b = p[2]; a = 255;
                    break;
                }
                case WL_SHM_FORMAT_RGB888: {
                    const uint8_t* p = sRow + static_cast<size_t>(x) * 3U;
                    b = p[0]; g = p[1]; r = p[2]; a = 255;
                    break;
                }
                case WL_SHM_FORMAT_BGR888: {
                    const uint8_t* p = sRow + static_cast<size_t>(x) * 3U;
                    r = p[0]; g = p[1]; b = p[2]; a = 255;
                    break;
                }
                case WL_SHM_FORMAT_ARGB2101010:
                case WL_SHM_FORMAT_XRGB2101010: {
                    uint32_t v = 0;
                    std::memcpy(&v, sRow + static_cast<size_t>(x) * 4U, sizeof(v));
                    b = tenBitToEight(v);
                    g = tenBitToEight(v >> 10U);
                    r = tenBitToEight(v >> 20U);
                    a = (wlShmFormat == WL_SHM_FORMAT_ARGB2101010)
                            ? static_cast<uint8_t>(((v >> 30U) & 0x3U) * 85U)
                            : 255;
                    break;
                }
                case WL_SHM_FORMAT_ABGR2101010:
                case WL_SHM_FORMAT_XBGR2101010: {
                    uint32_t v = 0;
                    std::memcpy(&v, sRow + static_cast<size_t>(x) * 4U, sizeof(v));
                    r = tenBitToEight(v);
                    g = tenBitToEight(v >> 10U);
                    b = tenBitToEight(v >> 20U);
                    a = (wlShmFormat == WL_SHM_FORMAT_ABGR2101010)
                            ? static_cast<uint8_t>(((v >> 30U) & 0x3U) * 85U)
                            : 255;
                    break;
                }
                default: {
                    const uint8_t* p = sRow + static_cast<size_t>(x) * 4U;
                    b = p[0]; g = p[1]; r = p[2]; a = 255;
                    break;
                }
            }
            uint8_t* dp = dRow + static_cast<size_t>(x) * 4U;
            dp[0] = r;
            dp[1] = g;
            dp[2] = b;
            dp[3] = a;
        }
    }
    return out;
}

ImageBuffer applyInverseTransform(const ImageBuffer& src, int32_t wlTransform) {
    if (!src.valid()) {
        return {};
    }
    const int32_t inv = inverseWlTransform(wlTransform);
    if (inv == WL_OUTPUT_TRANSFORM_NORMAL) {
        return src;
    }

    const bool swapsDims =
        (inv == WL_OUTPUT_TRANSFORM_90 || inv == WL_OUTPUT_TRANSFORM_270 ||
         inv == WL_OUTPUT_TRANSFORM_FLIPPED_90 || inv == WL_OUTPUT_TRANSFORM_FLIPPED_270);
    ImageBuffer out;
    out.width = swapsDims ? src.height : src.width;
    out.height = swapsDims ? src.width : src.height;
    out.rgba.resize(src.rgba.size());

    for (int sy = 0; sy < src.height; ++sy) {
        for (int sx = 0; sx < src.width; ++sx) {
            int dx = sx, dy = sy;
            switch (inv) {
                case WL_OUTPUT_TRANSFORM_90:
                    dx = sy;
                    dy = src.width - 1 - sx;
                    break;
                case WL_OUTPUT_TRANSFORM_180:
                    dx = src.width - 1 - sx;
                    dy = src.height - 1 - sy;
                    break;
                case WL_OUTPUT_TRANSFORM_270:
                    dx = src.height - 1 - sy;
                    dy = sx;
                    break;
                case WL_OUTPUT_TRANSFORM_FLIPPED:
                    dx = src.width - 1 - sx;
                    dy = sy;
                    break;
                case WL_OUTPUT_TRANSFORM_FLIPPED_90:
                    dx = sy;
                    dy = sx;
                    break;
                case WL_OUTPUT_TRANSFORM_FLIPPED_180:
                    dx = sx;
                    dy = src.height - 1 - sy;
                    break;
                case WL_OUTPUT_TRANSFORM_FLIPPED_270:
                    dx = src.height - 1 - sy;
                    dy = src.width - 1 - sx;
                    break;
                default:
                    break;
            }
            const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(src.width) + static_cast<size_t>(sx)) * 4U;
            const size_t di = (static_cast<size_t>(dy) * static_cast<size_t>(out.width) + static_cast<size_t>(dx)) * 4U;
            std::memcpy(out.rgba.data() + di, src.rgba.data() + si, 4U);
        }
    }
    return out;
}

ImageBuffer cropImage(const ImageBuffer& src, int x, int y, int width, int height) {
    if (!src.valid() || width <= 0 || height <= 0) {
        return {};
    }
    const int x0 = std::clamp(x, 0, src.width);
    const int y0 = std::clamp(y, 0, src.height);
    const int x1 = std::clamp(x + width, 0, src.width);
    const int y1 = std::clamp(y + height, 0, src.height);
    const int cw = x1 - x0;
    const int ch = y1 - y0;
    if (cw <= 0 || ch <= 0) {
        return {};
    }

    ImageBuffer out;
    out.width = cw;
    out.height = ch;
    out.rgba.resize(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4U);
    const size_t copyBytes = static_cast<size_t>(cw) * 4U;
    for (int row = 0; row < ch; ++row) {
        const size_t sOff =
            (static_cast<size_t>(y0 + row) * static_cast<size_t>(src.width) + static_cast<size_t>(x0)) * 4U;
        const size_t dOff = static_cast<size_t>(row) * copyBytes;
        std::memcpy(out.rgba.data() + dOff, src.rgba.data() + sOff, copyBytes);
    }
    return out;
}

void blitScaledImage(ImageBuffer& dst, const ImageBuffer& src, int dstX, int dstY, int dstW, int dstH) {
    if (!dst.valid() || !src.valid() || dstW <= 0 || dstH <= 0) {
        return;
    }
    for (int dy = 0; dy < dstH; ++dy) {
        const int cy = dstY + dy;
        if (cy < 0 || cy >= dst.height) {
            continue;
        }
        const int sy = std::min(src.height - 1, dy * src.height / dstH);
        for (int dx = 0; dx < dstW; ++dx) {
            const int cx = dstX + dx;
            if (cx < 0 || cx >= dst.width) {
                continue;
            }
            const int sx = std::min(src.width - 1, dx * src.width / dstW);
            const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(src.width) + static_cast<size_t>(sx)) * 4U;
            const size_t di = (static_cast<size_t>(cy) * static_cast<size_t>(dst.width) + static_cast<size_t>(cx)) * 4U;
            std::memcpy(dst.rgba.data() + di, src.rgba.data() + si, 4U);
        }
    }
}

bool decodePngFile(const std::string& path, ImageBuffer& out, std::string& errOut) {
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp == nullptr) {
        errOut = "failed to open PNG: " + path;
        return false;
    }

    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (png == nullptr) {
        std::fclose(fp);
        errOut = "png_create_read_struct failed";
        return false;
    }
    png_infop info = png_create_info_struct(png);
    if (info == nullptr) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        std::fclose(fp);
        errOut = "png_create_info_struct failed";
        return false;
    }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        errOut = "libpng decode failed";
        return false;
    }

    png_init_io(png, fp);
    png_read_info(png, info);

    const png_uint_32 w = png_get_image_width(png, info);
    const png_uint_32 h = png_get_image_height(png, info);
    const png_byte colorType = png_get_color_type(png, info);
    const png_byte bitDepth = png_get_bit_depth(png, info);

    if (bitDepth == 16) {
        png_set_strip_16(png);
    }
    if (colorType == PNG_COLOR_TYPE_PALETTE) {
        png_set_palette_to_rgb(png);
    }
    if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8) {
        png_set_expand_gray_1_2_4_to_8(png);
    }
    if (png_get_valid(png, info, PNG_INFO_tRNS)) {
        png_set_tRNS_to_alpha(png);
    }
    if (colorType == PNG_COLOR_TYPE_RGB || colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    }
    if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png);
    }

    png_read_update_info(png, info);

    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4U);

    std::vector<png_bytep> rows(h);
    for (png_uint_32 y = 0; y < h; ++y) {
        rows[y] = out.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4U;
    }
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    std::fclose(fp);
    return out.valid();
}

bool decodePpmFile(const std::string& path, ImageBuffer& out, std::string& errOut) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp == nullptr) {
        errOut = "failed to open PPM file: " + path;
        return false;
    }
    auto readToken = [&](std::string& tok) -> bool {
        tok.clear();
        int ch = 0;
        while ((ch = std::fgetc(fp)) != EOF) {
            if (ch == '#') {
                while ((ch = std::fgetc(fp)) != EOF && ch != '\n') {}
                continue;
            }
            if (!std::isspace(static_cast<unsigned char>(ch))) {
                tok.push_back(static_cast<char>(ch));
                break;
            }
        }
        if (tok.empty()) {
            return false;
        }
        while ((ch = std::fgetc(fp)) != EOF && !std::isspace(static_cast<unsigned char>(ch))) {
            tok.push_back(static_cast<char>(ch));
            if (tok.size() > 64) {
                return false;
            }
        }
        return ch != EOF;
    };

    std::string magic, wStr, hStr, maxStr;
    if (!readToken(magic) || !readToken(wStr) || !readToken(hStr) || !readToken(maxStr) || magic != "P6") {
        std::fclose(fp);
        errOut = "not an 8-bit binary PPM: " + path;
        return false;
    }
    const int w = std::atoi(wStr.c_str());
    const int h = std::atoi(hStr.c_str());
    const int maxVal = std::atoi(maxStr.c_str());
    if (maxVal != 255 || w <= 0 || h <= 0 || w > 32768 || h > 32768) {
        std::fclose(fp);
        errOut = "invalid PPM dimensions or maxval: " + path;
        return false;
    }

    const size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint8_t> rgb(pixelCount * 3U);
    if (std::fread(rgb.data(), 1, rgb.size(), fp) != rgb.size()) {
        std::fclose(fp);
        errOut = "truncated PPM pixel data: " + path;
        return false;
    }
    std::fclose(fp);

    out.width = w;
    out.height = h;
    out.rgba.resize(pixelCount * 4U);
    for (size_t i = 0; i < pixelCount; ++i) {
        out.rgba[i * 4U + 0U] = rgb[i * 3U + 0U];
        out.rgba[i * 4U + 1U] = rgb[i * 3U + 1U];
        out.rgba[i * 4U + 2U] = rgb[i * 3U + 2U];
        out.rgba[i * 4U + 3U] = 0xFF;
    }
    return out.valid();
}

bool encodeImageBytes(
    const ImageBuffer& img, Format fmt, int quality, std::vector<uint8_t>& outBytes, std::string& errOut) {
    outBytes.clear();
    if (!img.valid()) {
        errOut = "invalid image buffer";
        return false;
    }
    switch (fmt) {
        case Format::Png: return encodePngBytes(img, outBytes, errOut);
        case Format::Jpeg: return encodeJpegBytes(img, quality, outBytes, errOut);
        case Format::Ppm: return encodePpmBytes(img, outBytes);
    }
    errOut = "unsupported output format";
    return false;
}

bool writeImageToFile(
    const ImageBuffer& img, const std::string& filePath, Format fmt, int quality, std::string& errOut) {
    std::vector<uint8_t> bytes;
    if (!encodeImageBytes(img, fmt, quality, bytes, errOut)) {
        return false;
    }
    std::error_code ec;
    const fs::path p(filePath);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        errOut = "failed to open output file: " + filePath;
        return false;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out.good()) {
        errOut = "failed writing output file: " + filePath;
        return false;
    }
    return true;
}

}  // namespace dms::screenshot
