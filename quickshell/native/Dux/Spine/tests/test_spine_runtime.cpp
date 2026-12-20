#include "spine_runtime.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <iostream>

namespace {

int fail(const QString &msg)
{
    std::cerr << "FAIL: " << msg.toStdString() << '\n';
    return 1;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    const QString assetsDir = QStringLiteral("/home/tz/Downloads/github/zzz-wallpaper-assets/spine");
    if (!QFileInfo::exists(assetsDir + QStringLiteral("/kv_da.json"))) {
        std::cout << "SKIP: assets dir not present\n";
        return 0;
    }

    // Load 4.3 (kv_da) and 4.2 (kv_xiao) simultaneously in the same process
    // to verify zero symbol collision between isolated runtime adapters.
    SpineInstance da;
    QString err;
    if (!da.load(assetsDir + QStringLiteral("/kv_da.json"),
                 assetsDir + QStringLiteral("/kv_da.atlas"), &err)) {
        return fail(QStringLiteral("kv_da load failed: %1").arg(err));
    }
    if (da.runtimeMajor() != 4 || da.runtimeMinor() != 3)
        return fail(QStringLiteral("expected 4.3 runtime for kv_da"));
    if (da.pages().size() != 2)
        return fail(QStringLiteral("expected 2 atlas pages for kv_da"));
    if (!da.setSkins({QStringLiteral("b")}, &err))
        return fail(QStringLiteral("kv_da setSkins failed: %1").arg(err));
    if (!da.setAnimation(0, QStringLiteral("idle"), true, &err))
        return fail(QStringLiteral("kv_da setAnimation failed: %1").arg(err));
    da.advance(0.25f);

    DuxSpineFrame daFrame{};
    if (!da.render(daFrame) || daFrame.batchCount == 0 || daFrame.indexCount == 0)
        return fail(QStringLiteral("kv_da render produced empty geometry"));

    QPointF orbCenter;
    if (!da.slotWorldCenter(QStringLiteral("qiu17 flash"), &orbCenter))
        return fail(QStringLiteral("kv_da slotWorldCenter failed for qiu17 flash"));

    // Verify untargeted vertices never carry glow RGB or sentinel flow values.
    for (uint32_t i = 0; i < daFrame.vertexCount; ++i) {
        const auto &v = daFrame.vertices[i];
        if (v.dr != 0.0f || v.dg != 0.0f || v.db != 0.0f)
            return fail(QStringLiteral("kv_da untargeted skin b vertex has unexpected glow"));
    }

    if (!da.setSkins({QStringLiteral("a")}, &err))
        return fail(QStringLiteral("kv_da setSkins(a) failed: %1").arg(err));
    da.advance(0.05f);
    da.setSlotTints({
        {QStringLiteral("da/daqiz20"), 1.0f, 1.0f, 1.0f, 1.0f, 0.45f, 0.75f, 1.10f},
        {QStringLiteral("da/daqiz19"), 1.0f, 1.0f, 1.0f, 1.0f, 0.25f, 0.55f, 0.90f},
    });
    DuxSpineFrame daStarFrame{};
    if (!da.render(daStarFrame) || daStarFrame.vertexCount == 0)
        return fail(QStringLiteral("kv_da skin a render produced empty geometry"));
    uint32_t glowedVerts = 0;
    uint32_t untouchedVerts = 0;
    for (uint32_t i = 0; i < daStarFrame.vertexCount; ++i) {
        const auto &v = daStarFrame.vertices[i];
        if (v.dr > 0.2f && v.dg > 0.5f && v.db > 0.8f) {
            ++glowedVerts;
        } else if (v.dr == 0.0f && v.dg == 0.0f && v.db == 0.0f) {
            ++untouchedVerts;
        }
    }
    if (glowedVerts == 0 || untouchedVerts == 0) {
        return fail(QStringLiteral("kv_da slotTints mismatch: glowed=%1 untouched=%2")
                        .arg(glowedVerts)
                        .arg(untouchedVerts));
    }
    da.setSlotTints({});
    DuxSpineFrame daClearedFrame{};
    if (!da.render(daClearedFrame))
        return fail(QStringLiteral("kv_da cleared render failed"));
    for (uint32_t i = 0; i < daClearedFrame.vertexCount; ++i) {
        const auto &v = daClearedFrame.vertices[i];
        if (v.dr != 0.0f || v.dg != 0.0f || v.db != 0.0f)
            return fail(QStringLiteral("kv_da cleared slotTints left non-zero glow"));
    }

    SpineInstance xiao;
    if (!xiao.load(assetsDir + QStringLiteral("/kv_xiao.json"),
                   assetsDir + QStringLiteral("/kv_xiao.atlas"), &err)) {
        return fail(QStringLiteral("kv_xiao load failed: %1").arg(err));
    }
    if (xiao.runtimeMajor() != 4 || xiao.runtimeMinor() != 2)
        return fail(QStringLiteral("expected 4.2 runtime for kv_xiao"));
    if (!xiao.setSkins({QStringLiteral("bady"), QStringLiteral("shou")}, &err))
        return fail(QStringLiteral("kv_xiao setSkins failed: %1").arg(err));
    if (!xiao.setAnimation(0, QStringLiteral("idle"), true, &err))
        return fail(QStringLiteral("kv_xiao setAnimation failed: %1").arg(err));
    xiao.advance(0.25f);

    DuxSpineFrame xiaoFrame{};
    if (!xiao.render(xiaoFrame) || xiaoFrame.batchCount == 0 || xiaoFrame.indexCount == 0)
        return fail(QStringLiteral("kv_xiao render produced empty geometry"));

    // Verify unknown skin / bad path returns cleanly with error
    if (xiao.setSkins({QStringLiteral("nonexistent_skin")}, &err))
        return fail(QStringLiteral("unknown skin unexpectedly succeeded"));

    SpineInstance missing;
    if (missing.load(QStringLiteral("/nonexistent/missing.json"),
                     QStringLiteral("/nonexistent/missing.atlas"), &err)) {
        return fail(QStringLiteral("missing file unexpectedly succeeded"));
    }

    std::cout << "PASS: 4.3 batches=" << daFrame.batchCount
              << " 4.2 batches=" << xiaoFrame.batchCount
              << " orb=(" << orbCenter.x() << "," << orbCenter.y() << ")\n";
    return 0;
}
