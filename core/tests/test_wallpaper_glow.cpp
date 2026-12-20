#include <gtest/gtest.h>

#include "wallpaper/wallpaper_glow.hpp"

#include <QColor>
#include <QImage>
#include <QPainter>

#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    explicit TempDir(const std::string& name) {
        path_ = fs::temp_directory_path() / ("dms_test_" + name);
        fs::remove_all(path_);
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

}  // namespace

TEST(WallpaperGlowTest, ExtractsGlowingSpotTexturesBoundsAndCaches) {
    TempDir tmp("wallpaper_glow");
    const fs::path imgPath = tmp.path() / "neon.png";
    const fs::path cacheDir = tmp.path() / "cache";

    QImage src(640, 360, QImage::Format_RGB888);
    src.fill(QColor(8, 10, 14));
    {
        QPainter p(&src);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 40, 160));
        p.drawEllipse(80, 60, 48, 48);
    }
    ASSERT_TRUE(src.save(QString::fromStdString(imgPath.string()), "PNG"));

    dms::wallpaper::GlowMaskRequest req;
    req.imagePath = imgPath.string();
    req.cacheDir = cacheDir.string();
    req.threshold = 45;
    req.colors = "hue";

    dms::wallpaper::GlowMaskResult first;
    std::string err;
    ASSERT_TRUE(dms::wallpaper::computeGlowMask(req, &first, &err)) << err;
    EXPECT_FALSE(first.cached);
    EXPECT_EQ(first.width, 640);
    EXPECT_EQ(first.height, 360);
    EXPECT_GE(first.spots, 1);
    EXPECT_GT(first.share, 0.0);
    EXPECT_TRUE(fs::is_regular_file(first.corePath));
    EXPECT_TRUE(fs::is_regular_file(first.infoPath));
    EXPECT_TRUE(fs::is_regular_file(first.distPath));
    EXPECT_TRUE(fs::is_regular_file(first.colorsPath));

    // Bounding box should stay localized near the drawn spot on the top-left quadrant.
    EXPECT_LT(first.minX, 0.25);
    EXPECT_LT(first.maxX, 0.45);
    EXPECT_LT(first.minY, 0.35);
    EXPECT_LT(first.maxY, 0.55);

    dms::wallpaper::GlowMaskResult second;
    ASSERT_TRUE(dms::wallpaper::computeGlowMask(req, &second, &err)) << err;
    EXPECT_TRUE(second.cached);
    EXPECT_EQ(second.corePath, first.corePath);
    EXPECT_EQ(second.spots, first.spots);
}

TEST(WallpaperGlowTest, RejectsMissingWallpaperFile) {
    TempDir tmp("wallpaper_glow_missing");
    dms::wallpaper::GlowMaskRequest req;
    req.imagePath = (tmp.path() / "does-not-exist.png").string();
    req.cacheDir = (tmp.path() / "cache").string();

    dms::wallpaper::GlowMaskResult res;
    std::string err;
    EXPECT_FALSE(dms::wallpaper::computeGlowMask(req, &res, &err));
    EXPECT_FALSE(err.empty());
}
