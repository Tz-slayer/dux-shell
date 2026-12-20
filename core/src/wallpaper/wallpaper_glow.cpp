#include "wallpaper/wallpaper_glow.hpp"

#include "ipc/json_codec.hpp"

#include <QCryptographicHash>
#include <QImage>
#include <QImageReader>
#include <QStandardPaths>
#include <QString>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <queue>
#include <random>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace dms::wallpaper {

namespace {

constexpr int kGlowMaskVersion = 13;
constexpr int kMaxAnalyzeWidth = 1920;
constexpr size_t kMaxCacheEntries = 48;

inline float clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

inline float ramp(float x, float a, float b) {
    return clamp01((x - a) / std::max(1e-6f, b - a));
}

inline float smoothstep01(float t) {
    t = clamp01(t);
    return t * t * (3.0f - 2.0f * t);
}

void rgbToHsv(float r, float g, float b, float& hDeg, float& s, float& v) {
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    const float d = mx - mn;
    v = mx;
    s = mx > 1e-6f ? d / mx : 0.0f;
    if (d <= 1e-6f) {
        hDeg = 0.0f;
        return;
    }
    float h = 0.0f;
    if (mx == r) {
        h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    } else if (mx == g) {
        h = (b - r) / d + 2.0f;
    } else {
        h = (r - g) / d + 4.0f;
    }
    hDeg = h * 60.0f;
}

void hsvToRgb(float hDeg, float s, float v, float& r, float& g, float& b) {
    const float h = std::fmod(std::fmod(hDeg, 360.0f) + 360.0f, 360.0f) / 60.0f;
    const int sector = static_cast<int>(std::floor(h)) % 6;
    const float f = h - std::floor(h);
    const float p = v * (1.0f - s);
    const float q = v * (1.0f - f * s);
    const float t = v * (1.0f - (1.0f - f) * s);
    switch (sector) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
}

std::string formatHexColor(float r, float g, float b) {
    auto byte = [](float v) {
        return std::max(0, std::min(255, static_cast<int>(std::lround(clamp01(v) * 255.0f))));
    };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", byte(r), byte(g), byte(b));
    return std::string(buf);
}

std::vector<float> downsampleBox(const float* src, int srcW, int srcH, int dstW, int dstH) {
    std::vector<float> dst(static_cast<size_t>(dstW) * dstH, 0.0f);
    const float scaleX = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float scaleY = static_cast<float>(srcH) / static_cast<float>(dstH);
    for (int y = 0; y < dstH; ++y) {
        const int y0 = std::max(0, static_cast<int>(std::floor(y * scaleY)));
        const int y1 = std::min(srcH, std::max(y0 + 1, static_cast<int>(std::ceil((y + 1) * scaleY))));
        for (int x = 0; x < dstW; ++x) {
            const int x0 = std::max(0, static_cast<int>(std::floor(x * scaleX)));
            const int x1 = std::min(srcW, std::max(x0 + 1, static_cast<int>(std::ceil((x + 1) * scaleX))));
            float sum = 0.0f;
            int cnt = 0;
            for (int sy = y0; sy < y1; ++sy) {
                const float* row = src + static_cast<size_t>(sy) * srcW;
                for (int sx = x0; sx < x1; ++sx) {
                    sum += row[sx];
                    ++cnt;
                }
            }
            dst[static_cast<size_t>(y) * dstW + x] = cnt > 0 ? sum / static_cast<float>(cnt) : 0.0f;
        }
    }
    return dst;
}

std::vector<float> upsampleBilinear(const float* src, int srcW, int srcH, int dstW, int dstH) {
    std::vector<float> dst(static_cast<size_t>(dstW) * dstH, 0.0f);
    const float rx = dstW > 1 ? static_cast<float>(srcW - 1) / static_cast<float>(dstW - 1) : 0.0f;
    const float ry = dstH > 1 ? static_cast<float>(srcH - 1) / static_cast<float>(dstH - 1) : 0.0f;
    for (int y = 0; y < dstH; ++y) {
        const float fy = y * ry;
        const int y0 = std::min(srcH - 1, static_cast<int>(fy));
        const int y1 = std::min(srcH - 1, y0 + 1);
        const float wy = fy - static_cast<float>(y0);
        const float* row0 = src + static_cast<size_t>(y0) * srcW;
        const float* row1 = src + static_cast<size_t>(y1) * srcW;
        float* outRow = dst.data() + static_cast<size_t>(y) * dstW;
        for (int x = 0; x < dstW; ++x) {
            const float fx = x * rx;
            const int x0 = std::min(srcW - 1, static_cast<int>(fx));
            const int x1 = std::min(srcW - 1, x0 + 1);
            const float wx = fx - static_cast<float>(x0);
            const float a = row0[x0] + (row0[x1] - row0[x0]) * wx;
            const float b = row1[x0] + (row1[x1] - row1[x0]) * wx;
            outRow[x] = a + (b - a) * wy;
        }
    }
    return dst;
}

std::vector<float> gaussianBlur(const float* src, int w, int h, float sigma) {
    if (sigma <= 0.1f || w <= 0 || h <= 0) {
        return std::vector<float>(src, src + static_cast<size_t>(w) * h);
    }
    const int r = std::max(1, static_cast<int>(std::floor(sigma * 3.0f)));
    std::vector<float> k(static_cast<size_t>(2 * r + 1));
    float ksum = 0.0f;
    const float inv2s2 = 1.0f / (2.0f * sigma * sigma);
    for (int i = -r; i <= r; ++i) {
        const float wgt = std::exp(-static_cast<float>(i * i) * inv2s2);
        k[static_cast<size_t>(i + r)] = wgt;
        ksum += wgt;
    }
    for (float& wgt : k) {
        wgt /= ksum;
    }

    std::vector<float> tmp(static_cast<size_t>(w) * h, 0.0f);
    for (int y = 0; y < h; ++y) {
        const float* inRow = src + static_cast<size_t>(y) * w;
        float* outRow = tmp.data() + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            float acc = 0.0f;
            const int dMin = std::max(-r, -x);
            const int dMax = std::min(r, w - 1 - x);
            for (int d = dMin; d <= dMax; ++d) {
                acc += inRow[x + d] * k[static_cast<size_t>(d + r)];
            }
            outRow[x] = acc;
        }
    }

    std::vector<float> dst(static_cast<size_t>(w) * h, 0.0f);
    for (int y = 0; y < h; ++y) {
        const int dMin = std::max(-r, -y);
        const int dMax = std::min(r, h - 1 - y);
        float* outRow = dst.data() + static_cast<size_t>(y) * w;
        for (int d = dMin; d <= dMax; ++d) {
            const float wgt = k[static_cast<size_t>(d + r)];
            const float* inRow = tmp.data() + static_cast<size_t>(y + d) * w;
            for (int x = 0; x < w; ++x) {
                outRow[x] += inRow[x] * wgt;
            }
        }
    }
    return dst;
}

std::vector<uint8_t> dilateSquare(const std::vector<uint8_t>& mask, int w, int h, int rounds) {
    std::vector<uint8_t> cur = mask;
    std::vector<uint8_t> next(cur.size(), 0);
    for (int r = 0; r < rounds; ++r) {
        std::fill(next.begin(), next.end(), 0);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (cur[static_cast<size_t>(y) * w + x] != 0) {
                    const int y0 = std::max(0, y - 1);
                    const int y1 = std::min(h - 1, y + 1);
                    const int x0 = std::max(0, x - 1);
                    const int x1 = std::min(w - 1, x + 1);
                    for (int ny = y0; ny <= y1; ++ny) {
                        for (int nx = x0; nx <= x1; ++nx) {
                            next[static_cast<size_t>(ny) * w + nx] = 1;
                        }
                    }
                }
            }
        }
        cur.swap(next);
    }
    return cur;
}

int labelConnected(const std::vector<uint8_t>& mask, int w, int h, std::vector<int>& outLabels) {
    const int nPix = w * h;
    outLabels.assign(static_cast<size_t>(nPix), -1);
    std::vector<int> parent(static_cast<size_t>(nPix), -1);
    auto findRoot = [&parent](int a) {
        while (parent[static_cast<size_t>(a)] != a) {
            parent[static_cast<size_t>(a)] = parent[static_cast<size_t>(parent[static_cast<size_t>(a)])];
            a = parent[static_cast<size_t>(a)];
        }
        return a;
    };
    auto unite = [&parent, &findRoot](int a, int b) {
        a = findRoot(a);
        b = findRoot(b);
        if (a != b) {
            if (a < b) {
                parent[static_cast<size_t>(b)] = a;
            } else {
                parent[static_cast<size_t>(a)] = b;
            }
        }
    };

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int idx = y * w + x;
            if (mask[static_cast<size_t>(idx)] == 0) {
                continue;
            }
            parent[static_cast<size_t>(idx)] = idx;
            if (x > 0 && mask[static_cast<size_t>(idx - 1)] != 0) {
                unite(idx, idx - 1);
            }
            if (y > 0 && mask[static_cast<size_t>(idx - w)] != 0) {
                unite(idx, idx - w);
            }
        }
    }

    std::vector<int> remap(static_cast<size_t>(nPix), -1);
    int nextId = 0;
    for (int i = 0; i < nPix; ++i) {
        if (mask[static_cast<size_t>(i)] == 0) {
            continue;
        }
        const int root = findRoot(i);
        if (remap[static_cast<size_t>(root)] < 0) {
            remap[static_cast<size_t>(root)] = nextId++;
        }
        outLabels[static_cast<size_t>(i)] = remap[static_cast<size_t>(root)];
    }
    return nextId;
}

std::vector<float> computeGeodesic(const std::vector<uint8_t>& mask, const std::vector<int>& lab, int nLabels, int w, int h) {
    const size_t nPix = static_cast<size_t>(w) * h;
    std::vector<float> distN(nPix, 0.0f);
    if (nLabels <= 0) {
        return distN;
    }

    std::vector<int> bestStart(static_cast<size_t>(nLabels), -1);
    std::vector<int> bestBorder(static_cast<size_t>(nLabels), w + h + 1);
    for (int y = 0; y < h; ++y) {
        const int by = std::min(y, h - 1 - y);
        for (int x = 0; x < w; ++x) {
            const int idx = y * w + x;
            const int l = lab[static_cast<size_t>(idx)];
            if (l < 0) {
                continue;
            }
            const int b = std::min(by, std::min(x, w - 1 - x));
            if (b < bestBorder[static_cast<size_t>(l)]) {
                bestBorder[static_cast<size_t>(l)] = b;
                bestStart[static_cast<size_t>(l)] = idx;
            }
        }
    }

    std::vector<int> dist(nPix, -1);
    std::queue<int> q;
    for (int start : bestStart) {
        if (start >= 0) {
            dist[static_cast<size_t>(start)] = 0;
            q.push(start);
        }
    }

    static constexpr int kDx[4] = {-1, 1, 0, 0};
    static constexpr int kDy[4] = {0, 0, -1, 1};
    while (!q.empty()) {
        const int idx = q.front();
        q.pop();
        const int x = idx % w;
        const int y = idx / w;
        const int dNext = dist[static_cast<size_t>(idx)] + 1;
        for (int dir = 0; dir < 4; ++dir) {
            const int nx = x + kDx[dir];
            const int ny = y + kDy[dir];
            if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                continue;
            }
            const int nIdx = ny * w + nx;
            if (mask[static_cast<size_t>(nIdx)] != 0 && dist[static_cast<size_t>(nIdx)] < 0) {
                dist[static_cast<size_t>(nIdx)] = dNext;
                q.push(nIdx);
            }
        }
    }

    const float halfDiag = 0.5f * std::hypot(static_cast<float>(w), static_cast<float>(h));
    const float invHalfDiag = halfDiag > 1e-6f ? 1.0f / halfDiag : 1.0f;
    for (size_t i = 0; i < nPix; ++i) {
        if (dist[i] >= 0) {
            distN[i] = clamp01(static_cast<float>(dist[i]) * invHalfDiag);
        }
    }
    return distN;
}

std::vector<int> nearestFill(const std::vector<int>& initialSource, int w, int h, int maxReach) {
    const size_t nPix = static_cast<size_t>(w) * h;
    std::vector<int> out = initialSource;
    std::vector<int> steps(nPix, maxReach + 1);
    std::queue<int> q;
    for (size_t i = 0; i < nPix; ++i) {
        if (out[i] >= 0) {
            steps[i] = 0;
            q.push(static_cast<int>(i));
        }
    }
    static constexpr int kDx[4] = {-1, 1, 0, 0};
    static constexpr int kDy[4] = {0, 0, -1, 1};
    while (!q.empty()) {
        const int idx = q.front();
        q.pop();
        const int nextStep = steps[static_cast<size_t>(idx)] + 1;
        if (nextStep > maxReach) {
            continue;
        }
        const int x = idx % w;
        const int y = idx / w;
        for (int dir = 0; dir < 4; ++dir) {
            const int nx = x + kDx[dir];
            const int ny = y + kDy[dir];
            if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                continue;
            }
            const int nIdx = ny * w + nx;
            if (out[static_cast<size_t>(nIdx)] < 0) {
                out[static_cast<size_t>(nIdx)] = out[static_cast<size_t>(idx)];
                steps[static_cast<size_t>(nIdx)] = nextStep;
                q.push(nIdx);
            }
        }
    }
    return out;
}

bool saveImageAtomic(const QImage& img, const fs::path& target) {
    fs::path tmp = target;
    tmp += ".tmp.png";
    if (!img.save(QString::fromStdString(tmp.string()), "PNG", 1)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return false;
    }
    std::error_code ec;
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

void pruneOldCache(const fs::path& cacheRoot) {
    std::error_code ec;
    if (!fs::is_directory(cacheRoot, ec)) {
        return;
    }
    struct Entry {
        fs::path dir;
        fs::file_time_type mtime;
    };
    std::vector<Entry> entries;
    for (const auto& de : fs::directory_iterator(cacheRoot, ec)) {
        if (!de.is_directory(ec)) {
            continue;
        }
        const fs::path meta = de.path() / "meta.json";
        const auto ts = fs::exists(meta, ec) ? fs::last_write_time(meta, ec) : fs::last_write_time(de.path(), ec);
        if (!ec) {
            entries.push_back({de.path(), ts});
        }
    }
    if (entries.size() <= kMaxCacheEntries) {
        return;
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.mtime > b.mtime;
    });
    for (size_t i = kMaxCacheEntries; i < entries.size(); ++i) {
        fs::remove_all(entries[i].dir, ec);
    }
}

bool tryLoadCached(const fs::path& metaPath, GlowMaskResult* out) {
    std::error_code ec;
    if (!fs::is_regular_file(metaPath, ec)) {
        return false;
    }
    std::ifstream in(metaPath);
    if (!in) {
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string raw = ss.str();
    ipc::JsonDoc doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return false;
    }
    yyjson_val* root = doc.root();
    auto core = ipc::json::getStr(root, "core");
    auto info = ipc::json::getStr(root, "info");
    auto dist = ipc::json::getStr(root, "dist");
    auto colors = ipc::json::getStr(root, "colors");
    auto color = ipc::json::getStr(root, "color");
    auto width = ipc::json::getInt(root, "width");
    auto height = ipc::json::getInt(root, "height");
    if (!core || !info || !dist || !colors || !color || !width || !height) {
        return false;
    }
    if (!fs::is_regular_file(fs::path(*core), ec)
        || !fs::is_regular_file(fs::path(*info), ec)
        || !fs::is_regular_file(fs::path(*dist), ec)
        || !fs::is_regular_file(fs::path(*colors), ec)) {
        return false;
    }
    out->corePath = std::string(*core);
    out->infoPath = std::string(*info);
    out->distPath = std::string(*dist);
    out->colorsPath = std::string(*colors);
    out->color = std::string(*color);
    out->width = static_cast<int>(*width);
    out->height = static_cast<int>(*height);
    out->share = ipc::json::getDouble(root, "share").value_or(0.0);
    out->spots = static_cast<int>(ipc::json::getInt(root, "spots").value_or(0));
    out->minX = ipc::json::getDouble(root, "minX").value_or(0.0);
    out->minY = ipc::json::getDouble(root, "minY").value_or(0.0);
    out->maxX = ipc::json::getDouble(root, "maxX").value_or(1.0);
    out->maxY = ipc::json::getDouble(root, "maxY").value_or(1.0);
    out->cached = true;

    fs::last_write_time(metaPath, fs::file_time_type::clock::now(), ec);
    return true;
}

}  // namespace

std::string defaultGlowCacheDir() {
    const QString cacheHome = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (!cacheHome.isEmpty()) {
        return (fs::path(cacheHome.toStdString()) / "dms" / "wallpaper-glow").string();
    }
    const char* home = std::getenv("HOME");
    const fs::path base = home ? fs::path(home) / ".cache" : fs::temp_directory_path();
    return (base / "dms" / "wallpaper-glow").string();
}

bool computeGlowMask(const GlowMaskRequest& req, GlowMaskResult* out, std::string* errOut) {
    auto fail = [errOut](const std::string& msg) {
        if (errOut != nullptr) {
            *errOut = msg;
        }
        return false;
    };

    if (out == nullptr) {
        return fail("output pointer is null");
    }
    if (req.imagePath.empty()) {
        return fail("image path is empty");
    }
    const std::string colorsMode = (req.colors == "all" || req.colors == "light") ? req.colors : "hue";
    const int threshold = std::max(0, std::min(100, req.threshold));
    const fs::path cacheRoot = req.cacheDir.empty() ? fs::path(defaultGlowCacheDir()) : fs::path(req.cacheDir);

    std::error_code ec;
    const fs::path imgPath(req.imagePath);
    if (!fs::is_regular_file(imgPath, ec)) {
        return fail("image is not a regular file");
    }
    const auto canonical = fs::weakly_canonical(imgPath, ec);
    const auto fileSize = fs::file_size(imgPath, ec);
    if (ec) {
        return fail("failed to stat image");
    }
    const auto mtime = fs::last_write_time(imgPath, ec);
    const int64_t mtimeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count();

    std::ostringstream keyInput;
    keyInput << kGlowMaskVersion << '|' << (canonical.empty() ? imgPath.string() : canonical.string())
             << '|' << fileSize << '|' << mtimeNs << '|' << threshold << '|' << colorsMode;
    const QByteArray hashHex = QCryptographicHash::hash(QByteArray::fromStdString(keyInput.str()), QCryptographicHash::Sha1).toHex();
    const std::string key = hashHex.left(16).toStdString();

    const fs::path outDir = cacheRoot / key;
    const fs::path metaPath = outDir / "meta.json";
    if (!req.force && tryLoadCached(metaPath, out)) {
        return true;
    }

    QImageReader reader(QString::fromStdString(imgPath.string()));
    reader.setAutoTransform(true);
    QImage img = reader.read();
    if (img.isNull()) {
        return fail("failed to decode wallpaper image");
    }
    if (img.width() > kMaxAnalyzeWidth) {
        const int scaledH = std::max(1, static_cast<int>(std::lround(static_cast<double>(img.height()) * kMaxAnalyzeWidth / img.width())));
        img = img.scaled(kMaxAnalyzeWidth, scaledH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    img = img.convertToFormat(QImage::Format_RGB888);

    const int W = img.width();
    const int H = img.height();
    const size_t nPix = static_cast<size_t>(W) * H;
    if (W < 8 || H < 8) {
        return fail("image is too small");
    }

    std::vector<float> rgb(nPix * 3);
    std::vector<float> hue(nPix);
    std::vector<float> sat(nPix);
    std::vector<float> val(nPix);

    constexpr float inv255 = 1.0f / 255.0f;
    for (int y = 0; y < H; ++y) {
        const uint8_t* line = img.constScanLine(y);
        for (int x = 0; x < W; ++x) {
            const size_t idx = static_cast<size_t>(y) * W + x;
            const float r = line[x * 3 + 0] * inv255;
            const float g = line[x * 3 + 1] * inv255;
            const float b = line[x * 3 + 2] * inv255;
            rgb[idx * 3 + 0] = r;
            rgb[idx * 3 + 1] = g;
            rgb[idx * 3 + 2] = b;
            rgbToHsv(r, g, b, hue[idx], sat[idx], val[idx]);
        }
    }

    const int w8 = std::max(8, W / 8);
    const int h8 = std::max(8, H / 8);
    auto valSmall = downsampleBox(val.data(), W, H, w8, h8);
    valSmall = gaussianBlur(valSmall.data(), w8, h8, std::max(2.0f, static_cast<float>(w8) * 0.025f));
    const auto surround = upsampleBilinear(valSmall.data(), w8, h8, W, H);

    std::vector<float> contrast(nPix);
    for (size_t i = 0; i < nPix; ++i) {
        contrast[i] = val[i] - surround[i];
    }

    float t = static_cast<float>(threshold) / 100.0f;
    float s0 = 0.25f;
    float v0 = 0.20f;
    float k0 = 0.04f;
    float glowHue = -1.0f;
    std::vector<uint8_t> candidate(nPix, 0);

    for (int iter = 0; iter < 8; ++iter) {
        s0 = 0.25f + 0.45f * t;
        v0 = 0.20f + 0.40f * t;
        k0 = 0.04f + 0.10f * t;
        size_t candCount = 0;
        for (size_t i = 0; i < nPix; ++i) {
            const bool c = sat[i] > s0 && val[i] > v0
                           && (contrast[i] > k0 || (val[i] > 0.93f && sat[i] > 0.5f && contrast[i] > k0 * 0.3f));
            candidate[i] = c ? 1 : 0;
            if (c) {
                ++candCount;
            }
        }
        glowHue = -1.0f;
        if (colorsMode == "hue" && candCount > 50) {
            std::array<double, 36> hist{};
            for (size_t i = 0; i < nPix; ++i) {
                if (candidate[i] == 0) {
                    continue;
                }
                const int bin = std::max(0, std::min(35, static_cast<int>(hue[i] / 10.0f)));
                hist[static_cast<size_t>(bin)] += static_cast<double>(sat[i] * val[i]);
            }
            std::array<double, 36> smoothHist{};
            for (int b = 0; b < 36; ++b) {
                const int prev = (b + 35) % 36;
                const int next = (b + 1) % 36;
                smoothHist[static_cast<size_t>(b)] = hist[static_cast<size_t>(b)] + 0.5 * (hist[static_cast<size_t>(prev)] + hist[static_cast<size_t>(next)]);
            }
            const int bestBin = static_cast<int>(std::max_element(smoothHist.begin(), smoothHist.end()) - smoothHist.begin());
            glowHue = (static_cast<float>(bestBin) + 0.5f) * 10.0f;
            candCount = 0;
            for (size_t i = 0; i < nPix; ++i) {
                if (candidate[i] != 0) {
                    const float d = std::abs(std::fmod(hue[i] - glowHue + 540.0f, 360.0f) - 180.0f);
                    if (d >= 28.0f) {
                        candidate[i] = 0;
                    } else {
                        ++candCount;
                    }
                }
            }
        }
        if (static_cast<double>(candCount) / static_cast<double>(nPix) <= 0.06 || t >= 1.0f) {
            break;
        }
        t = std::min(1.0f, t + 0.12f);
    }

    std::vector<float> core(nPix, 0.0f);
    std::vector<float> candFloat(nPix);
    for (size_t i = 0; i < nPix; ++i) {
        candFloat[i] = candidate[i] != 0 ? 1.0f : 0.0f;
    }
    auto densSmall = downsampleBox(candFloat.data(), W, H, w8, h8);
    densSmall = gaussianBlur(densSmall.data(), w8, h8, std::max(2.0f, static_cast<float>(w8) * 0.03f));
    const auto density = upsampleBilinear(densSmall.data(), w8, h8, W, H);

    size_t coloredCoreCount = 0;
    for (size_t i = 0; i < nPix; ++i) {
        const float wSat = ramp(sat[i], s0 - 0.08f, s0 + 0.22f);
        const float wVal = ramp(val[i], v0 - 0.08f, v0 + 0.28f);
        const float wCon = std::max(
            ramp(contrast[i], k0 * 0.4f, k0 * 1.6f),
            ramp(val[i], 0.9f, 0.97f) * ramp(sat[i], 0.45f, 0.6f) * ramp(contrast[i], k0 * 0.15f, k0 * 0.5f));
        float wHue = 1.0f;
        if (glowHue >= 0.0f) {
            const float d = std::abs(std::fmod(hue[i] - glowHue + 540.0f, 360.0f) - 180.0f);
            wHue = 1.0f - ramp(d, 18.0f, 36.0f);
        }
        float c = wSat * wVal * wCon * wHue;
        c = smoothstep01(c);
        c *= ramp(0.5f - density[i], 0.0f, 0.3f);
        core[i] = c;
        if (c > 0.15f) {
            ++coloredCoreCount;
        }
    }

    if (colorsMode == "light" && static_cast<double>(coloredCoreCount) / static_cast<double>(nPix) < 0.003) {
        const float lv0 = 0.80f + 0.12f * t;
        const float lk0 = 0.06f + 0.08f * t;
        std::vector<float> lightCand(nPix, 0.0f);
        for (size_t i = 0; i < nPix; ++i) {
            lightCand[i] = (val[i] > lv0 && contrast[i] > lk0) ? 1.0f : 0.0f;
        }
        auto lSmall = downsampleBox(lightCand.data(), W, H, w8, h8);
        lSmall = gaussianBlur(lSmall.data(), w8, h8, std::max(2.0f, static_cast<float>(w8) * 0.03f));
        const auto lDensity = upsampleBilinear(lSmall.data(), w8, h8, W, H);
        for (size_t i = 0; i < nPix; ++i) {
            float lc = ramp(val[i], lv0 - 0.06f, lv0 + 0.08f) * ramp(contrast[i], lk0 * 0.5f, lk0 * 1.5f);
            lc *= ramp(0.85f - lDensity[i], 0.0f, 0.3f);
            lc = smoothstep01(lc);
            core[i] = std::max(core[i], lc);
        }
    }

    size_t shareCount = 0;
    double sumR = 0.0, sumG = 0.0, sumB = 0.0;
    size_t strongCount = 0;
    for (size_t i = 0; i < nPix; ++i) {
        if (core[i] > 0.15f) {
            ++shareCount;
        }
        if (core[i] > 0.6f) {
            sumR += rgb[i * 3 + 0];
            sumG += rgb[i * 3 + 1];
            sumB += rgb[i * 3 + 2];
            ++strongCount;
        }
    }
    const double share = static_cast<double>(shareCount) / static_cast<double>(nPix);

    float meanR = 1.0f, meanG = 0.55f, meanB = 0.15f;
    if (strongCount > 20) {
        meanR = static_cast<float>(sumR / static_cast<double>(strongCount));
        meanG = static_cast<float>(sumG / static_cast<double>(strongCount));
        meanB = static_cast<float>(sumB / static_cast<double>(strongCount));
    } else if (glowHue >= 0.0f) {
        hsvToRgb(glowHue, 0.85f, 1.0f, meanR, meanG, meanB);
    }
    float hh = 0.0f, ss = 0.0f, vv = 0.0f;
    rgbToHsv(meanR, meanG, meanB, hh, ss, vv);
    float glowR = 0.0f, glowG = 0.0f, glowB = 0.0f;
    hsvToRgb(hh, std::min(1.0f, ss * 1.05f), 1.0f, glowR, glowG, glowB);

    // Quarter resolution feature maps
    const int w4 = std::max(8, W / 4);
    const int h4 = std::max(8, H / 4);
    const size_t n4 = static_cast<size_t>(w4) * h4;
    std::vector<float> core4(n4, 0.0f);
    std::vector<uint8_t> mask4(n4, 0);
    for (int y = 0; y < h4; ++y) {
        for (int x = 0; x < w4; ++x) {
            float mx = 0.0f;
            for (int dy = 0; dy < 4; ++dy) {
                const int sy = std::min(H - 1, y * 4 + dy);
                for (int dx = 0; dx < 4; ++dx) {
                    const int sx = std::min(W - 1, x * 4 + dx);
                    mx = std::max(mx, core[static_cast<size_t>(sy) * W + sx]);
                }
            }
            const size_t idx4 = static_cast<size_t>(y) * w4 + x;
            core4[idx4] = mx;
            if (mx > 0.04f) {
                mask4[idx4] = 1;
            }
        }
    }

    const auto joined = dilateSquare(mask4, w4, h4, 3);
    std::vector<int> lab;
    const int nSpots = labelConnected(joined, w4, h4, lab);

    std::vector<double> sizes(static_cast<size_t>(std::max(0, nSpots)), 0.0);
    for (size_t i = 0; i < n4; ++i) {
        if (lab[i] >= 0) {
            sizes[static_cast<size_t>(lab[i])] += static_cast<double>(core4[i]);
        }
    }

    const uint32_t seed = static_cast<uint32_t>(std::stoul(key.substr(0, 8), nullptr, 16));
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> uni01(0.0f, 1.0f);

    std::vector<float> spectrum(static_cast<size_t>(std::max(0, nSpots)), 0.5f);
    std::vector<float> phase(static_cast<size_t>(std::max(0, nSpots)), 0.0f);
    if (nSpots > 0) {
        for (int i = 0; i < nSpots; ++i) {
            phase[static_cast<size_t>(i)] = uni01(rng);
        }
        std::vector<int> order(static_cast<size_t>(nSpots));
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&sizes](int a, int b) {
            return sizes[static_cast<size_t>(a)] > sizes[static_cast<size_t>(b)];
        });
        const double totalSize = std::max(1e-6, std::accumulate(sizes.begin(), sizes.end(), 0.0));
        double accum = 0.0;
        for (int idx : order) {
            const double shareBefore = accum / totalSize;
            accum += sizes[static_cast<size_t>(idx)];
            float lo = 0.55f, hi = 1.0f;
            if (shareBefore < 0.5) {
                lo = 0.0f; hi = 0.18f;
            } else if (shareBefore < 0.8) {
                lo = 0.25f; hi = 0.55f;
            }
            spectrum[static_cast<size_t>(idx)] = lo + (hi - lo) * uni01(rng);
        }
    }

    const auto distN = computeGeodesic(joined, lab, nSpots, w4, h4);

    const float radius = std::max(2.0f, static_cast<float>(w4) * 0.012f);
    const auto bNarrow = gaussianBlur(core4.data(), w4, h4, radius);
    const auto bWide = gaussianBlur(core4.data(), w4, h4, radius * 3.5f);
    std::vector<float> bloom(n4, 0.0f);
    std::vector<float> bloomAbove;
    float maxBloom = 0.0f;
    for (size_t i = 0; i < n4; ++i) {
        const float b = 0.8f * bNarrow[i] + 0.2f * bWide[i];
        bloom[i] = b;
        maxBloom = std::max(maxBloom, b);
        if (b > 0.01f) {
            bloomAbove.push_back(b);
        }
    }
    if (maxBloom > 0.0f) {
        float top = maxBloom;
        if (!bloomAbove.empty()) {
            const size_t pIdx = std::min(bloomAbove.size() - 1, static_cast<size_t>(std::floor(0.995 * static_cast<double>(bloomAbove.size() - 1))));
            std::nth_element(bloomAbove.begin(), bloomAbove.begin() + static_cast<ptrdiff_t>(pIdx), bloomAbove.end());
            top = bloomAbove[pIdx];
        }
        const float denom = std::max(top, 1e-4f);
        for (size_t i = 0; i < n4; ++i) {
            const float bn = clamp01(bloom[i] / denom);
            bloom[i] = std::pow(bn, 0.6f) * clamp01(bn / 0.02f);
        }
    }

    const int reach = static_cast<int>(radius * 4.0f) + 2;
    std::vector<int> initialSrc(n4, -1);
    for (size_t i = 0; i < n4; ++i) {
        if (lab[i] >= 0) {
            initialSrc[i] = static_cast<int>(i);
        }
    }
    const auto filledSrc = nearestFill(initialSrc, w4, h4, reach);

    std::vector<float> gGrid(n4, 0.5f);
    std::vector<float> bGrid(n4, 0.0f);
    std::vector<float> distGrid(n4, 0.0f);
    std::vector<float> weight(n4, 0.0f);

    for (size_t i = 0; i < n4; ++i) {
        const int srcIdx = filledSrc[i];
        if (srcIdx >= 0) {
            const int l = lab[static_cast<size_t>(srcIdx)];
            distGrid[i] = distN[static_cast<size_t>(srcIdx)];
            if (l >= 0 && l < nSpots) {
                gGrid[i] = spectrum[static_cast<size_t>(l)];
                bGrid[i] = phase[static_cast<size_t>(l)];
            }
            weight[i] = std::max(bloom[i], l >= 0 ? 0.02f : 0.0f);
        } else {
            weight[i] = bloom[i];
        }
    }

    const float sigma = std::max(4.0f, radius * 3.0f);
    const auto norm = gaussianBlur(weight.data(), w4, h4, sigma);
    auto smoothField = [&](const std::vector<float>& vals, float emptyVal) {
        std::vector<float> weighted(n4);
        for (size_t i = 0; i < n4; ++i) {
            weighted[i] = vals[i] * weight[i];
        }
        const auto z = gaussianBlur(weighted.data(), w4, h4, sigma);
        std::vector<float> outField(n4, emptyVal);
        for (size_t i = 0; i < n4; ++i) {
            outField[i] = norm[i] > 1e-4f ? z[i] / norm[i] : emptyVal;
        }
        return outField;
    };

    gGrid = smoothField(gGrid, 0.5f);
    bGrid = smoothField(bGrid, 0.0f);
    distGrid = smoothField(distGrid, 0.0f);

    // Block colors in quarter grid
    std::vector<float> cGridR(n4, glowR);
    std::vector<float> cGridG(n4, glowG);
    std::vector<float> cGridB(n4, glowB);
    std::vector<float> blockR(n4, glowR);
    std::vector<float> blockG(n4, glowG);
    std::vector<float> blockB(n4, glowB);
    for (int y = 0; y < h4; ++y) {
        for (int x = 0; x < w4; ++x) {
            float csum = 0.0f, ar = 0.0f, ag = 0.0f, ab = 0.0f;
            for (int dy = 0; dy < 4; ++dy) {
                const int sy = std::min(H - 1, y * 4 + dy);
                for (int dx = 0; dx < 4; ++dx) {
                    const int sx = std::min(W - 1, x * 4 + dx);
                    const size_t idx = static_cast<size_t>(sy) * W + sx;
                    const float cw = core[idx];
                    if (cw <= 0.0f) {
                        continue;
                    }
                    const float pr = rgb[idx * 3 + 0];
                    const float pg = rgb[idx * 3 + 1];
                    const float pb = rgb[idx * 3 + 2];
                    const float m = std::max({pr, pg, pb, 0.05f});
                    ar += (pr / m) * cw;
                    ag += (pg / m) * cw;
                    ab += (pb / m) * cw;
                    csum += cw;
                }
            }
            const size_t idx4 = static_cast<size_t>(y) * w4 + x;
            if (csum > 1e-3f) {
                blockR[idx4] = clamp01(ar / csum);
                blockG[idx4] = clamp01(ag / csum);
                blockB[idx4] = clamp01(ab / csum);
            }
        }
    }
    for (size_t i = 0; i < n4; ++i) {
        const int srcIdx = filledSrc[i];
        if (srcIdx >= 0) {
            cGridR[i] = blockR[static_cast<size_t>(srcIdx)];
            cGridG[i] = blockG[static_cast<size_t>(srcIdx)];
            cGridB[i] = blockB[static_cast<size_t>(srcIdx)];
        }
    }
    cGridR = smoothField(cGridR, glowR);
    cGridG = smoothField(cGridG, glowG);
    cGridB = smoothField(cGridB, glowB);

    // Tight normalized UV bounding box over glowing halo + core
    int bx0 = w4, by0 = h4, bx1 = -1, by1 = -1;
    for (int y = 0; y < h4; ++y) {
        for (int x = 0; x < w4; ++x) {
            const size_t idx4 = static_cast<size_t>(y) * w4 + x;
            if (bloom[idx4] >= 0.004f || core4[idx4] > 0.01f) {
                bx0 = std::min(bx0, x);
                by0 = std::min(by0, y);
                bx1 = std::max(bx1, x);
                by1 = std::max(by1, y);
            }
        }
    }
    double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
    if (bx1 >= bx0 && by1 >= by0) {
        minX = std::max(0.0, static_cast<double>(std::max(0, bx0 - 2)) / static_cast<double>(w4));
        minY = std::max(0.0, static_cast<double>(std::max(0, by0 - 2)) / static_cast<double>(h4));
        maxX = std::min(1.0, static_cast<double>(std::min(w4, bx1 + 3)) / static_cast<double>(w4));
        maxY = std::min(1.0, static_cast<double>(std::min(h4, by1 + 3)) / static_cast<double>(h4));
    }

    // Soften core contours slightly
    const auto softCore = gaussianBlur(core.data(), W, H, std::max(1.5f, static_cast<float>(W) / 900.0f));
    QImage coreImg(W, H, QImage::Format_Grayscale8);
    for (int y = 0; y < H; ++y) {
        uint8_t* dst = coreImg.scanLine(y);
        for (int x = 0; x < W; ++x) {
            const float c = clamp01(softCore[static_cast<size_t>(y) * W + x]);
            dst[x] = static_cast<uint8_t>(std::lround(c * 255.0f));
        }
    }

    QImage infoImg(w4, h4, QImage::Format_RGB888);
    QImage distImg(w4, h4, QImage::Format_Grayscale8);
    QImage colorImg(w4, h4, QImage::Format_RGB888);
    for (int y = 0; y < h4; ++y) {
        uint8_t* infoLine = infoImg.scanLine(y);
        uint8_t* distLine = distImg.scanLine(y);
        uint8_t* colLine = colorImg.scanLine(y);
        for (int x = 0; x < w4; ++x) {
            const size_t idx4 = static_cast<size_t>(y) * w4 + x;
            infoLine[x * 3 + 0] = static_cast<uint8_t>(std::lround(clamp01(bloom[idx4]) * 255.0f));
            infoLine[x * 3 + 1] = static_cast<uint8_t>(std::lround(clamp01(gGrid[idx4]) * 255.0f));
            infoLine[x * 3 + 2] = static_cast<uint8_t>(std::lround(clamp01(bGrid[idx4]) * 255.0f));
            distLine[x] = static_cast<uint8_t>(std::lround(clamp01(distGrid[idx4]) * 255.0f));
            colLine[x * 3 + 0] = static_cast<uint8_t>(std::lround(clamp01(cGridR[idx4]) * 255.0f));
            colLine[x * 3 + 1] = static_cast<uint8_t>(std::lround(clamp01(cGridG[idx4]) * 255.0f));
            colLine[x * 3 + 2] = static_cast<uint8_t>(std::lround(clamp01(cGridB[idx4]) * 255.0f));
        }
    }

    fs::create_directories(outDir, ec);
    if (ec) {
        return fail("failed to create glow cache directory");
    }

    const fs::path corePath = outDir / "core.png";
    const fs::path infoPath = outDir / "info.png";
    const fs::path distPath = outDir / "dist.png";
    const fs::path colorsPath = outDir / "colors.png";
    if (!saveImageAtomic(coreImg, corePath)
        || !saveImageAtomic(infoImg, infoPath)
        || !saveImageAtomic(distImg, distPath)
        || !saveImageAtomic(colorImg, colorsPath)) {
        return fail("failed to save glow mask textures");
    }

    out->corePath = corePath.string();
    out->infoPath = infoPath.string();
    out->distPath = distPath.string();
    out->colorsPath = colorsPath.string();
    out->width = W;
    out->height = H;
    out->color = formatHexColor(glowR, glowG, glowB);
    out->share = std::round(share * 10000.0) / 10000.0;
    out->spots = nSpots;
    out->minX = minX;
    out->minY = minY;
    out->maxX = maxX;
    out->maxY = maxY;
    out->cached = false;

    ipc::JsonMutDoc doc;
    yyjson_mut_val* rootObj = doc.setRootObj();
    doc.addStr(rootObj, "core", out->corePath);
    doc.addStr(rootObj, "info", out->infoPath);
    doc.addStr(rootObj, "dist", out->distPath);
    doc.addStr(rootObj, "colors", out->colorsPath);
    doc.addInt(rootObj, "width", out->width);
    doc.addInt(rootObj, "height", out->height);
    doc.addStr(rootObj, "color", out->color);
    doc.addDouble(rootObj, "share", out->share);
    doc.addInt(rootObj, "spots", out->spots);
    doc.addDouble(rootObj, "minX", out->minX);
    doc.addDouble(rootObj, "minY", out->minY);
    doc.addDouble(rootObj, "maxX", out->maxX);
    doc.addDouble(rootObj, "maxY", out->maxY);

    const std::string jsonStr = doc.toNdjson();
    fs::path tmpMeta = metaPath;
    tmpMeta += ".tmp.json";
    {
        std::ofstream mf(tmpMeta);
        mf << jsonStr;
    }
    fs::rename(tmpMeta, metaPath, ec);
    pruneOldCache(cacheRoot);
    return true;
}

}  // namespace dms::wallpaper
