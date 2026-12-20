#include "spine_scene_view.h"
#include "spine_material.h"

#include <QFileInfo>
#include <QImageReader>
#include <QQuickWindow>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGNode>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

QString resolveLocalPath(const QString &input)
{
    if (input.isEmpty())
        return {};
    if (input.startsWith(QStringLiteral("file://")))
        return QUrl(input).toLocalFile();
    return input;
}

QVector3D parseVec3(const QVariant &v, const QVector3D &fallback = QVector3D())
{
    if (v.canConvert<QVector3D>() && v.typeId() == QMetaType::QVector3D)
        return v.value<QVector3D>();
    const QVariantList list = v.toList();
    if (list.size() >= 3)
        return QVector3D(list[0].toFloat(), list[1].toFloat(), list[2].toFloat());
    return fallback;
}

QVector4D parseVec4(const QVariant &v, const QVector4D &fallback = QVector4D())
{
    if (v.canConvert<QVector4D>() && v.typeId() == QMetaType::QVector4D)
        return v.value<QVector4D>();
    const QVariantList list = v.toList();
    if (list.size() >= 4)
        return QVector4D(list[0].toFloat(), list[1].toFloat(), list[2].toFloat(), list[3].toFloat());
    return fallback;
}

const QSGGeometry::AttributeSet &spineAttributeSet()
{
    static const QSGGeometry::Attribute attrs[] = {
        QSGGeometry::Attribute::create(0, 3, QSGGeometry::FloatType, true),
        QSGGeometry::Attribute::create(1, 2, QSGGeometry::FloatType, false),
        QSGGeometry::Attribute::create(2, 4, QSGGeometry::FloatType, false),
        QSGGeometry::Attribute::create(3, 4, QSGGeometry::FloatType, false),
    };
    static const QSGGeometry::AttributeSet set{4, sizeof(DuxSpineVertex), attrs};
    return set;
}

QSGGeometryNode *createBatchNode(const DuxSpineVertex *verts,
                                 uint32_t vCount,
                                 const uint16_t *indices,
                                 uint32_t iCount,
                                 const SpineMaterialParams &params)
{
    auto *geometry = new QSGGeometry(spineAttributeSet(), int(vCount), int(iCount), QSGGeometry::UnsignedShortType);
    geometry->setDrawingMode(QSGGeometry::DrawTriangles);
    std::memcpy(geometry->vertexData(), verts, vCount * sizeof(DuxSpineVertex));
    std::memcpy(geometry->indexData(), indices, iCount * sizeof(uint16_t));

    auto *mat = new SpineMaterial();
    mat->apply(params);
    auto *node = new QSGGeometryNode();
    node->setGeometry(geometry);
    node->setMaterial(mat);
    node->setFlags(QSGNode::OwnsGeometry | QSGNode::OwnsMaterial);
    return node;
}

QMatrix4x4 eulerXYZMatrix(const QVector3D &rotRad)
{
    QMatrix4x4 rx, ry, rz;
    rx.rotate(qRadiansToDegrees(rotRad.x()), 1.0f, 0.0f, 0.0f);
    ry.rotate(qRadiansToDegrees(rotRad.y()), 0.0f, 1.0f, 0.0f);
    rz.rotate(qRadiansToDegrees(rotRad.z()), 0.0f, 0.0f, 1.0f);
    return rx * ry * rz;
}

void buildQuadMeshFromMap(const QVariantMap &map,
                          QVector<DuxSpineVertex> &outVerts,
                          QVector<uint16_t> &outIndices)
{
    outVerts.clear();
    outIndices.clear();

    const QVariantList posList = map.value(QStringLiteral("positions")).toList();
    const QVariantList uvList = map.value(QStringLiteral("uvs")).toList();
    const QVariantList idxList = map.value(QStringLiteral("indices")).toList();
    const bool flipV = map.value(QStringLiteral("flipV"), true).toBool();

    if (!posList.isEmpty() && posList.size() % 3 == 0 && uvList.size() >= (posList.size() / 3) * 2 && !idxList.isEmpty()) {
        const int n = posList.size() / 3;
        outVerts.resize(n);
        for (int i = 0; i < n; ++i) {
            const float u = uvList[i * 2].toFloat();
            const float rawV = uvList[i * 2 + 1].toFloat();
            outVerts[i] = DuxSpineVertex{
                posList[i * 3].toFloat(),
                posList[i * 3 + 1].toFloat(),
                posList[i * 3 + 2].toFloat(),
                u,
                flipV ? (1.0f - rawV) : rawV,
                1.0f, 1.0f, 1.0f, 1.0f,
                0.0f, 0.0f, 0.0f, 1.0f,
            };
        }
        outIndices.reserve(idxList.size());
        for (const QVariant &iv : idxList)
            outIndices.push_back(static_cast<uint16_t>(iv.toUInt()));
        return;
    }

    const float w = map.value(QStringLiteral("width"), 100.0).toFloat() * 0.5f;
    const float h = map.value(QStringLiteral("height"), 100.0).toFloat() * 0.5f;
    outVerts = {
        {  w,  h, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f },
        { -w,  h, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f },
        { -w, -h, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f },
        {  w, -h, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f },
    };
    outIndices = { 0, 1, 2, 3, 0, 2 };
}

QImage preparePremulTextureImage(QImage img, bool alreadyPremul)
{
    if (img.isNull())
        return img;
    if (alreadyPremul) {
        img = img.convertToFormat(QImage::Format_RGBA8888);
        img.reinterpretAsFormat(QImage::Format_RGBA8888_Premultiplied);
        return img;
    }
    return img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

QSGTexture *createTextureFromImage(QQuickWindow *win, const QImage &image, bool mipmap)
{
    if (!win || image.isNull())
        return nullptr;
    QQuickWindow::CreateTextureOptions opts = QQuickWindow::TextureHasAlphaChannel;
    if (mipmap)
        opts |= QQuickWindow::TextureCanUseAtlas;
    QSGTexture *tex = win->createTextureFromImage(image, opts);
    if (tex) {
        tex->setFiltering(QSGTexture::Linear);
        tex->setMipmapFiltering(mipmap ? QSGTexture::Linear : QSGTexture::None);
        tex->setHorizontalWrapMode(QSGTexture::ClampToEdge);
        tex->setVerticalWrapMode(QSGTexture::ClampToEdge);
    }
    return tex;
}

} // namespace

// ============================================================================
// SpineSceneView
// ============================================================================

SpineSceneView::SpineSceneView(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &SpineSceneView::onTick);
}

SpineSceneView::~SpineSceneView()
{
    m_timer.stop();
    if (m_sharedSource)
        m_sharedSource->m_slices.removeAll(this);
    clearTextures();
}

bool SpineSceneView::ready() const
{
    return m_sharedSource ? m_sharedSource->ready() : m_ready;
}

void SpineSceneView::notifySlices()
{
    for (int i = m_slices.size() - 1; i >= 0; --i) {
        if (m_slices[i].isNull()) {
            m_slices.removeAt(i);
            continue;
        }
        m_slices[i]->update();
    }
}

void SpineSceneView::setDesignSize(const QSizeF &value)
{
    if (m_designSize == value)
        return;
    m_designSize = value;
    emit designSizeChanged();
    update();
    notifySlices();
}

void SpineSceneView::setFov(float value)
{
    if (qFuzzyCompare(m_fov, value))
        return;
    m_fov = value;
    emit fovChanged();
    update();
    notifySlices();
}

void SpineSceneView::setCameraPosition(const QVector3D &value)
{
    if (m_cameraPosition == value)
        return;
    m_cameraPosition = value;
    emit cameraPositionChanged();
    update();
    notifySlices();
}

void SpineSceneView::setCameraOffset(const QVector3D &value)
{
    if (m_cameraOffset == value)
        return;
    m_cameraOffset = value;
    emit cameraOffsetChanged();
    update();
    notifySlices();
}

void SpineSceneView::setFillCrop(bool value)
{
    if (m_fillCrop == value)
        return;
    m_fillCrop = value;
    emit fillCropChanged();
    update();
    notifySlices();
}

void SpineSceneView::setZoom(float value)
{
    if (qFuzzyCompare(m_zoom, value))
        return;
    m_zoom = value;
    emit zoomChanged();
    update();
    notifySlices();
}

void SpineSceneView::setPlaying(bool value)
{
    if (m_playing == value)
        return;
    m_playing = value;
    emit playingChanged();
    updatePlaybackTimer();
}

void SpineSceneView::setMaxFps(int value)
{
    const int clamped = std::clamp(value, 1, 120);
    if (m_maxFps == clamped)
        return;
    m_maxFps = clamped;
    emit maxFpsChanged();
    updatePlaybackTimer();
}

void SpineSceneView::setLayers(const QVariantList &value)
{
    m_layers = value;
    emit layersChanged();
    rebuildLayers();
}

void SpineSceneView::setLayerEffects(const QVariantMap &value)
{
    {
        std::lock_guard<std::mutex> lock(m_renderMutex);
        m_layerEffects = value;
    }
    emit layerEffectsChanged();
    update();
    notifySlices();
}

void SpineSceneView::setSharedSource(SpineSceneView *source)
{
    if (source == this)
        source = nullptr;
    if (m_sharedSource.data() == source)
        return;
    const bool prevReady = ready();
    if (m_sharedSource) {
        disconnect(m_sharedSource.data(), &SpineSceneView::readyChanged, this, &SpineSceneView::readyChanged);
        m_sharedSource->m_slices.removeAll(this);
    }
    m_sharedSource = source;
    if (m_sharedSource) {
        if (!m_sharedSource->m_slices.contains(this))
            m_sharedSource->m_slices.push_back(this);
        connect(m_sharedSource.data(), &SpineSceneView::readyChanged, this, &SpineSceneView::readyChanged);
    }
    clearTextures();
    emit sharedSourceChanged();
    if (prevReady != ready())
        emit readyChanged();
    updatePlaybackTimer();
    update();
}

void SpineSceneView::setIncludeLayerIds(const QStringList &value)
{
    if (m_includeLayerIds == value)
        return;
    m_includeLayerIds = value;
    m_includeSet = QSet<QString>(value.cbegin(), value.cend());
    emit includeLayerIdsChanged();
    update();
}

void SpineSceneView::setExcludeLayerIds(const QStringList &value)
{
    if (m_excludeLayerIds == value)
        return;
    m_excludeLayerIds = value;
    m_excludeSet = QSet<QString>(value.cbegin(), value.cend());
    emit excludeLayerIdsChanged();
    update();
}

void SpineSceneView::setError(const QString &err)
{
    if (m_errorString == err)
        return;
    m_errorString = err;
    emit errorStringChanged();
}

void SpineSceneView::rebuildLayers()
{
    QStringList errors;
    std::vector<std::unique_ptr<LayerEntry>> nextEntries;
    QHash<QString, int> nextIdMap;
    QHash<QString, QImage> nextImages;

    for (int i = 0; i < m_layers.size(); ++i) {
        const QVariantMap map = m_layers[i].toMap();
        auto entry = std::make_unique<LayerEntry>();
        entry->id = map.value(QStringLiteral("id"), QStringLiteral("layer_%1").arg(i)).toString();
        entry->kind = map.value(QStringLiteral("kind"), QStringLiteral("spine")).toString();
        entry->position = parseVec3(map.value(QStringLiteral("position")));
        entry->rotation = parseVec3(map.value(QStringLiteral("rotation")));
        entry->scale = parseVec3(map.value(QStringLiteral("scale")), QVector3D(1.0f, 1.0f, 1.0f));
        entry->renderOrder = map.value(QStringLiteral("renderOrder"), 0).toInt();
        entry->sourceIndex = i;
        entry->opacity = map.value(QStringLiteral("opacity"), 1.0).toFloat();
        entry->visible = map.value(QStringLiteral("visible"), true).toBool();
        entry->twoColor = map.value(QStringLiteral("twoColor"), false).toBool();
        entry->effectMode = map.value(QStringLiteral("effectMode"), 0.0).toFloat();
        entry->uvAspect = map.value(QStringLiteral("uvAspect"), 1.0).toFloat();
        entry->effectA = parseVec4(map.value(QStringLiteral("effectA")));
        entry->effectB = parseVec4(map.value(QStringLiteral("effectB")));
        entry->effectC = parseVec4(map.value(QStringLiteral("effectC")));
        entry->effectD = parseVec4(map.value(QStringLiteral("effectD")));
        entry->effectE = parseVec4(map.value(QStringLiteral("effectE")));
        entry->effectF = parseVec4(map.value(QStringLiteral("effectF")));

        if (entry->kind == QStringLiteral("spine")) {
            entry->jsonPath = resolveLocalPath(map.value(QStringLiteral("json")).toString());
            entry->atlasPath = resolveLocalPath(map.value(QStringLiteral("atlas")).toString());
            entry->skins = map.value(QStringLiteral("skins")).toStringList();
            entry->animation = map.value(QStringLiteral("animation")).toString();
            entry->loop = map.value(QStringLiteral("loop"), true).toBool();

            entry->spine = std::make_unique<SpineInstance>();
            QString err;
            if (!entry->spine->load(entry->jsonPath, entry->atlasPath, &err)) {
                errors.push_back(QStringLiteral("%1: %2").arg(entry->id, err));
                entry->spine.reset();
            } else {
                if (!entry->skins.isEmpty() && !entry->spine->setSkins(entry->skins, &err))
                    errors.push_back(QStringLiteral("%1: %2").arg(entry->id, err));
                if (!entry->animation.isEmpty() && !entry->spine->setAnimation(0, entry->animation, entry->loop, &err))
                    errors.push_back(QStringLiteral("%1: %2").arg(entry->id, err));
                entry->spine->advance(0.0f);
                for (const auto &page : entry->spine->pages()) {
                    if (!nextImages.contains(page.path)) {
                        QImage img(page.path);
                        if (img.isNull())
                            errors.push_back(QStringLiteral("%1: failed to decode %2").arg(entry->id, page.path));
                        else
                            nextImages.insert(page.path, preparePremulTextureImage(img, page.pma));
                    }
                }
            }
        } else {
            entry->texturePath = resolveLocalPath(map.value(QStringLiteral("texture")).toString());
            buildQuadMeshFromMap(map, entry->quadVertices, entry->quadIndices);
            if (!entry->texturePath.isEmpty() && !nextImages.contains(entry->texturePath)) {
                QImage img(entry->texturePath);
                if (img.isNull())
                    errors.push_back(QStringLiteral("%1: failed to decode %2").arg(entry->id, entry->texturePath));
                else
                    nextImages.insert(entry->texturePath, preparePremulTextureImage(img, false));
            }
        }

        nextIdMap.insert(entry->id, int(nextEntries.size()));
        nextEntries.push_back(std::move(entry));
    }

    bool nowReady = false;
    {
        std::lock_guard<std::mutex> lock(m_renderMutex);
        m_entries = std::move(nextEntries);
        m_idToEntryIndex = std::move(nextIdMap);
        m_imageCache = std::move(nextImages);
        nowReady = !m_entries.empty() && errors.isEmpty();
    }

    clearTextures();
    for (const auto &slice : m_slices) {
        if (!slice.isNull())
            slice->clearTextures();
    }
    setError(errors.isEmpty() ? QString() : errors.join(QStringLiteral("; ")));
    if (m_ready != nowReady) {
        m_ready = nowReady;
        emit readyChanged();
    }
    m_geometryDirty = true;
    updatePlaybackTimer();
    update();
    notifySlices();
}

void SpineSceneView::updatePlaybackTimer()
{
    const bool active = m_sharedSource.isNull() && m_playing && isVisible() && window() != nullptr && !m_entries.empty();
    if (!active) {
        m_timer.stop();
        m_hasLastFrame = false;
        return;
    }
    const int intervalMs = std::max(8, qRound(1000.0 / std::max(1, m_maxFps)));
    m_timer.setInterval(intervalMs);
    if (!m_timer.isActive()) {
        m_elapsed.start();
        m_hasLastFrame = true;
        m_timer.start();
    }
}

void SpineSceneView::onTick()
{
    if (!m_sharedSource.isNull() || !m_playing || !isVisible() || !window()) {
        updatePlaybackTimer();
        return;
    }
    double dt = 1.0 / std::max(1, m_maxFps);
    if (m_hasLastFrame) {
        dt = double(m_elapsed.restart()) / 1000.0;
        if (dt > 0.1)
            dt = 1.0 / std::max(1, m_maxFps);
    } else {
        m_elapsed.start();
        m_hasLastFrame = true;
    }
    advanceBy(dt);
}

void SpineSceneView::advanceBy(double seconds)
{
    const double safeSec = std::max(0.0, seconds);
    const float dt = static_cast<float>(safeSec);
    {
        std::lock_guard<std::mutex> lock(m_renderMutex);
        for (auto &entry : m_entries) {
            if (entry->spine && entry->spine->isValid())
                entry->spine->advance(dt);
        }
    }
    update();
    notifySlices();
}

void SpineSceneView::resetAnimations()
{
    {
        std::lock_guard<std::mutex> lock(m_renderMutex);
        for (auto &entry : m_entries) {
            if (!entry->spine || !entry->spine->isValid())
                continue;
            entry->spine->resetPose();
            if (!entry->animation.isEmpty())
                entry->spine->setAnimation(0, entry->animation, entry->loop);
            entry->spine->advance(0.0f);
        }
    }
    update();
    notifySlices();
}

QMatrix4x4 SpineSceneView::computeViewProjectionMatrix() const
{
    const SpineSceneView *cam = m_sharedSource ? m_sharedSource.data() : this;
    const double viewW = std::max(1.0, width());
    const double viewH = std::max(1.0, height());
    const double viewAspect = viewW / viewH;

    const double desW = std::max(1.0, cam->m_designSize.width());
    const double desH = std::max(1.0, cam->m_designSize.height());
    const double desAspect = desW / desH;

    const float halfFovRad = qDegreesToRadians(cam->m_fov * 0.5f);
    float tanHalfY = std::tan(halfFovRad) / std::max(0.1f, cam->m_zoom);
    if (cam->m_fillCrop && viewAspect > desAspect)
        tanHalfY *= float(desAspect / viewAspect);

    const float effectiveVerticalFovDeg = qRadiansToDegrees(2.0f * std::atan(tanHalfY));

    QMatrix4x4 proj;
    proj.perspective(effectiveVerticalFovDeg, float(viewAspect), 10.0f, 20000.0f);

    const QVector3D eye = cam->m_cameraPosition + cam->m_cameraOffset;
    const QVector3D center(cam->m_cameraOffset.x() * 0.15f, cam->m_cameraOffset.y() * 0.15f, 0.0f);
    QMatrix4x4 view;
    view.lookAt(eye, center, QVector3D(0.0f, 1.0f, 0.0f));

    QMatrix4x4 viewport;
    viewport.setToIdentity();
    viewport(0, 0) = float(viewW) * 0.5f;
    viewport(0, 3) = float(viewW) * 0.5f;
    viewport(1, 1) = -float(viewH) * 0.5f;
    viewport(1, 3) = float(viewH) * 0.5f;

    return viewport * proj * view;
}

QMatrix4x4 SpineSceneView::layerModelMatrix(const LayerEntry &entry, const QVariantMap &overrideMap) const
{
    const QVector3D pos = overrideMap.contains(QStringLiteral("position"))
                              ? parseVec3(overrideMap.value(QStringLiteral("position")), entry.position)
                              : entry.position;
    const QVector3D rot = overrideMap.contains(QStringLiteral("rotation"))
                              ? parseVec3(overrideMap.value(QStringLiteral("rotation")), entry.rotation)
                              : entry.rotation;
    const QVector3D scl = overrideMap.contains(QStringLiteral("scale"))
                              ? parseVec3(overrideMap.value(QStringLiteral("scale")), entry.scale)
                              : entry.scale;

    QMatrix4x4 model;
    model.translate(pos);
    model *= eulerXYZMatrix(rot);
    model.scale(scl);
    return model;
}

QVariantMap SpineSceneView::projectPoint(const QVector3D &worldPos) const
{
    const double viewW = std::max(1.0, width());
    const double viewH = std::max(1.0, height());
    const QMatrix4x4 vp = computeViewProjectionMatrix();
    const QVector4D clip = vp * QVector4D(worldPos, 1.0f);
    if (clip.w() <= 1e-5f)
        return {{QStringLiteral("valid"), false}};
    const double x = double(clip.x()) / double(clip.w());
    const double y = double(clip.y()) / double(clip.w());
    return {
        {QStringLiteral("valid"), true},
        {QStringLiteral("x"), x},
        {QStringLiteral("y"), y},
        {QStringLiteral("u"), x / viewW},
        {QStringLiteral("v"), y / viewH},
    };
}

QVariantMap SpineSceneView::layerBoneScreenPos(const QString &layerId, const QString &boneName) const
{
    const int idx = m_idToEntryIndex.value(layerId, -1);
    if (idx < 0 || !m_entries[size_t(idx)]->spine)
        return {{QStringLiteral("valid"), false}};
    const auto &entry = *m_entries[size_t(idx)];
    QPointF localPos;
    if (!entry.spine->boneWorldPosition(boneName, &localPos))
        return {{QStringLiteral("valid"), false}};
    const QVariantMap overrideMap = m_layerEffects.value(entry.id).toMap();
    const QMatrix4x4 model = layerModelMatrix(entry, overrideMap);
    const QVector3D world = model.map(QVector3D(float(localPos.x()), float(localPos.y()), 0.0f));
    return projectPoint(world);
}

QVariantMap SpineSceneView::layerSlotWorldPos(const QString &layerId, const QString &slotName) const
{
    const int idx = m_idToEntryIndex.value(layerId, -1);
    if (idx < 0 || !m_entries[size_t(idx)]->spine)
        return {{QStringLiteral("valid"), false}};
    const auto &entry = *m_entries[size_t(idx)];
    QPointF localPos;
    if (!entry.spine->slotWorldCenter(slotName, &localPos))
        return {{QStringLiteral("valid"), false}};
    const QVariantMap overrideMap = m_layerEffects.value(entry.id).toMap();
    const QMatrix4x4 model = layerModelMatrix(entry, overrideMap);
    const QVector3D world = model.map(QVector3D(float(localPos.x()), float(localPos.y()), 0.0f));
    return {
        {QStringLiteral("valid"), true},
        {QStringLiteral("x"), world.x()},
        {QStringLiteral("y"), world.y()},
        {QStringLiteral("z"), world.z()},
    };
}

QVariantMap SpineSceneView::layerSlotScreenPos(const QString &layerId, const QString &slotName) const
{
    const int idx = m_idToEntryIndex.value(layerId, -1);
    if (idx < 0 || !m_entries[size_t(idx)]->spine)
        return {{QStringLiteral("valid"), false}};
    const auto &entry = *m_entries[size_t(idx)];
    QPointF localPos;
    if (!entry.spine->slotWorldCenter(slotName, &localPos))
        return {{QStringLiteral("valid"), false}};
    const QVariantMap overrideMap = m_layerEffects.value(entry.id).toMap();
    const QMatrix4x4 model = layerModelMatrix(entry, overrideMap);
    const QVector3D world = model.map(QVector3D(float(localPos.x()), float(localPos.y()), 0.0f));
    return projectPoint(world);
}

QVariantMap SpineSceneView::projectWorldToLayerPlaneUv(const QString &layerId, const QVector3D &worldPos) const
{
    const int idx = m_idToEntryIndex.value(layerId, -1);
    if (idx < 0)
        return {{QStringLiteral("valid"), false}};
    const auto &entry = *m_entries[size_t(idx)];
    if (entry.quadVertices.size() < 3)
        return {{QStringLiteral("valid"), false}};

    const QVariantMap overrideMap = m_layerEffects.value(entry.id).toMap();
    const QMatrix4x4 model = layerModelMatrix(entry, overrideMap);
    bool invOk = false;
    const QMatrix4x4 invModel = model.inverted(&invOk);
    if (!invOk)
        return {{QStringLiteral("valid"), false}};

    const QVector3D local = invModel.map(worldPos);
    // Compute planar UV by interpolating bounding quad vertices
    float minX = entry.quadVertices[0].x, maxX = minX;
    float minY = entry.quadVertices[0].y, maxY = minY;
    for (const auto &v : entry.quadVertices) {
        minX = std::min(minX, v.x);
        maxX = std::max(maxX, v.x);
        minY = std::min(minY, v.y);
        maxY = std::max(maxY, v.y);
    }
    const float u = (maxX > minX) ? (local.x() - minX) / (maxX - minX) : 0.5f;
    const float v = (maxY > minY) ? 1.0f - (local.y() - minY) / (maxY - minY) : 0.5f;
    return {{QStringLiteral("valid"), true}, {QStringLiteral("u"), u}, {QStringLiteral("v"), v}};
}

QVariantMap SpineSceneView::screenToLayerPlaneUv(const QString &layerId, qreal normX, qreal normY) const
{
    const int idx = m_idToEntryIndex.value(layerId, -1);
    if (idx < 0)
        return {{QStringLiteral("valid"), false}};
    const auto &entry = *m_entries[size_t(idx)];
    if (entry.quadVertices.size() < 3)
        return {{QStringLiteral("valid"), false}};

    const QVariantMap overrideMap = m_layerEffects.value(entry.id).toMap();
    const QMatrix4x4 mvp = computeViewProjectionMatrix() * layerModelMatrix(entry, overrideMap);
    bool ok = false;
    const QMatrix4x4 invMvp = mvp.inverted(&ok);
    if (!ok)
        return {{QStringLiteral("valid"), false}};

    const float px = float(normX * std::max(1.0, width()));
    const float py = float(normY * std::max(1.0, height()));
    const QVector4D nearH = invMvp * QVector4D(px, py, 0.0f, 1.0f);
    const QVector4D farH = invMvp * QVector4D(px, py, 1.0f, 1.0f);
    if (qFuzzyIsNull(nearH.w()) || qFuzzyIsNull(farH.w()))
        return {{QStringLiteral("valid"), false}};

    const QVector3D p0 = nearH.toVector3DAffine();
    const QVector3D p1 = farH.toVector3DAffine();
    const QVector3D dir = p1 - p0;

    // Intersect with plane of first triangle in layer local space
    const QVector3D a(entry.quadVertices[0].x, entry.quadVertices[0].y, entry.quadVertices[0].z);
    const QVector3D b(entry.quadVertices[1].x, entry.quadVertices[1].y, entry.quadVertices[1].z);
    const QVector3D c(entry.quadVertices[2].x, entry.quadVertices[2].y, entry.quadVertices[2].z);
    const QVector3D n = QVector3D::crossProduct(b - a, c - a).normalized();
    const float denom = QVector3D::dotProduct(n, dir);
    if (std::abs(denom) < 1e-6f)
        return {{QStringLiteral("valid"), false}};
    const float t = QVector3D::dotProduct(a - p0, n) / denom;
    const QVector3D hit = p0 + dir * t;

    float minX = entry.quadVertices[0].x, maxX = minX;
    float minY = entry.quadVertices[0].y, maxY = minY;
    for (const auto &v : entry.quadVertices) {
        minX = std::min(minX, v.x);
        maxX = std::max(maxX, v.x);
        minY = std::min(minY, v.y);
        maxY = std::max(maxY, v.y);
    }
    const float u = (maxX > minX) ? (hit.x() - minX) / (maxX - minX) : 0.5f;
    const float v = (maxY > minY) ? 1.0f - (hit.y() - minY) / (maxY - minY) : 0.5f;
    return {{QStringLiteral("valid"), true}, {QStringLiteral("u"), u}, {QStringLiteral("v"), v}};
}

QSGTexture *SpineSceneView::textureForPath(QQuickWindow *win, const SpineSceneView *imageOwner, const QString &path, bool mipmap)
{
    if (!win || !imageOwner || path.isEmpty())
        return nullptr;
    if (m_textureWindow != win) {
        clearTextures();
        m_textureWindow = win;
    }
    auto it = m_textureCache.constFind(path);
    if (it != m_textureCache.constEnd())
        return it.value();

    const QImage img = imageOwner->m_imageCache.value(path);
    if (img.isNull())
        return nullptr;
    QSGTexture *tex = createTextureFromImage(win, img, mipmap);
    if (tex)
        m_textureCache.insert(path, tex);
    return tex;
}

QSGTexture *SpineSceneView::dummyTexture(QQuickWindow *win)
{
    if (!win)
        return nullptr;
    if (m_textureWindow != win) {
        clearTextures();
        m_textureWindow = win;
    }
    if (!m_dummyTexture) {
        QImage img(1, 1, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::white);
        m_dummyTexture = createTextureFromImage(win, img, false);
    }
    return m_dummyTexture;
}

void SpineSceneView::clearTextures()
{
    qDeleteAll(m_textureCache);
    m_textureCache.clear();
    delete m_dummyTexture;
    m_dummyTexture = nullptr;
    m_textureWindow = nullptr;
}

void SpineSceneView::releaseResources()
{
    m_timer.stop();
    clearTextures();
}

void SpineSceneView::itemChange(ItemChange change, const ItemChangeData &value)
{
    if (change == ItemVisibleHasChanged || change == ItemSceneChange) {
        if (change == ItemSceneChange && value.window != m_textureWindow)
            clearTextures();
        updatePlaybackTimer();
    }
    QQuickItem::itemChange(change, value);
}

QSGNode *SpineSceneView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    QSGNode *rootNode = oldNode ? oldNode : new QSGNode();
    while (rootNode->childCount() > 0) {
        QSGNode *child = rootNode->firstChild();
        rootNode->removeChildNode(child);
        delete child;
    }

    const SpineSceneView *src = m_sharedSource ? m_sharedSource.data() : this;
    QQuickWindow *win = window();
    if (!win || width() <= 0 || height() <= 0 || !src)
        return rootNode;

    std::lock_guard<std::mutex> lock(src->m_renderMutex);
    if (src->m_entries.empty())
        return rootNode;

    const QMatrix4x4 vp = computeViewProjectionMatrix();

    struct DrawSortable {
        const LayerEntry *entry;
        QVariantMap overrideMap;
        QMatrix4x4 model;
        int renderOrder;
        float sortZ;
        int sourceIndex;
    };

    std::vector<DrawSortable> ordered;
    ordered.reserve(src->m_entries.size());

    for (const auto &entryPtr : src->m_entries) {
        const LayerEntry &entry = *entryPtr;
        if ((!m_sharedSource.isNull() || !m_includeLayerIds.isEmpty()) && !m_includeSet.contains(entry.id))
            continue;
        if (m_excludeSet.contains(entry.id))
            continue;
        const QVariantMap ov = src->m_layerEffects.value(entry.id).toMap();
        const bool vis = ov.contains(QStringLiteral("visible")) ? ov.value(QStringLiteral("visible")).toBool() : entry.visible;
        if (!vis)
            continue;
        const float op = ov.contains(QStringLiteral("opacity")) ? ov.value(QStringLiteral("opacity")).toFloat() : entry.opacity;
        if (op <= 0.001f)
            continue;

        const QMatrix4x4 model = layerModelMatrix(entry, ov);
        const float worldZ = model(2, 3);
        const int ro = ov.contains(QStringLiteral("renderOrder")) ? ov.value(QStringLiteral("renderOrder")).toInt() : entry.renderOrder;
        ordered.push_back(DrawSortable{&entry, ov, model, ro, worldZ, entry.sourceIndex});
    }

    // Painter's order matching Three.js transparent rendering: (renderOrder ASC, cameraZ farthest first, sourceIndex ASC)
    std::stable_sort(ordered.begin(), ordered.end(), [](const DrawSortable &a, const DrawSortable &b) {
        if (a.renderOrder != b.renderOrder)
            return a.renderOrder < b.renderOrder;
        if (a.sortZ != b.sortZ)
            return a.sortZ < b.sortZ;
        return a.sourceIndex < b.sourceIndex;
    });

    for (const DrawSortable &item : ordered) {
        const LayerEntry &entry = *item.entry;
        const float layerOpacity = item.overrideMap.contains(QStringLiteral("opacity"))
                                       ? item.overrideMap.value(QStringLiteral("opacity")).toFloat()
                                       : entry.opacity;
        const float effectMode = item.overrideMap.contains(QStringLiteral("effectMode"))
                                     ? item.overrideMap.value(QStringLiteral("effectMode")).toFloat()
                                     : entry.effectMode;
        const float uvAspect = item.overrideMap.contains(QStringLiteral("uvAspect"))
                                   ? item.overrideMap.value(QStringLiteral("uvAspect")).toFloat()
                                   : entry.uvAspect;
        const QVector4D effectA = item.overrideMap.contains(QStringLiteral("effectA"))
                                      ? parseVec4(item.overrideMap.value(QStringLiteral("effectA")), entry.effectA)
                                      : entry.effectA;
        const QVector4D effectB = item.overrideMap.contains(QStringLiteral("effectB"))
                                      ? parseVec4(item.overrideMap.value(QStringLiteral("effectB")), entry.effectB)
                                      : entry.effectB;
        const QVector4D effectC = item.overrideMap.contains(QStringLiteral("effectC"))
                                      ? parseVec4(item.overrideMap.value(QStringLiteral("effectC")), entry.effectC)
                                      : entry.effectC;
        const QVector4D effectD = item.overrideMap.contains(QStringLiteral("effectD"))
                                      ? parseVec4(item.overrideMap.value(QStringLiteral("effectD")), entry.effectD)
                                      : entry.effectD;
        const QVector4D effectE = item.overrideMap.contains(QStringLiteral("effectE"))
                                      ? parseVec4(item.overrideMap.value(QStringLiteral("effectE")), entry.effectE)
                                      : entry.effectE;
        const QVector4D effectF = item.overrideMap.contains(QStringLiteral("effectF"))
                                      ? parseVec4(item.overrideMap.value(QStringLiteral("effectF")), entry.effectF)
                                      : entry.effectF;

        const QMatrix4x4 mvp = vp * item.model;

        if (entry.kind == QStringLiteral("spine")) {
            if (!entry.spine || !entry.spine->isValid())
                continue;
            QVector<SpineInstance::SlotTint> slotTints;
            if (item.overrideMap.contains(QStringLiteral("slotEffects"))) {
                const QVariantMap slotMap = item.overrideMap.value(QStringLiteral("slotEffects")).toMap();
                slotTints.reserve(slotMap.size());
                for (auto it = slotMap.cbegin(); it != slotMap.cend(); ++it) {
                    const QVariantMap spec = it.value().toMap();
                    SpineInstance::SlotTint st;
                    st.slotName = it.key();
                    st.r = spec.value(QStringLiteral("r"), 1.0).toFloat();
                    st.g = spec.value(QStringLiteral("g"), 1.0).toFloat();
                    st.b = spec.value(QStringLiteral("b"), 1.0).toFloat();
                    st.a = spec.value(QStringLiteral("a"), 1.0).toFloat();
                    st.glowR = spec.value(QStringLiteral("glowR"), 0.0).toFloat();
                    st.glowG = spec.value(QStringLiteral("glowG"), 0.0).toFloat();
                    st.glowB = spec.value(QStringLiteral("glowB"), 0.0).toFloat();
                    slotTints.push_back(std::move(st));
                }
            }
            entry.spine->setSlotTints(slotTints);

            DuxSpineFrame frame{};
            if (!entry.spine->render(frame) || frame.batchCount == 0)
                continue;
            const auto &pages = entry.spine->pages();
            for (uint32_t b = 0; b < frame.batchCount; ++b) {
                const DuxSpineBatch &batch = frame.batches[b];
                if (batch.pageIndex < 0 || batch.pageIndex >= pages.size() || batch.vertexCount == 0 || batch.indexCount == 0)
                    continue;
                const auto &page = pages[batch.pageIndex];
                QSGTexture *tex = textureForPath(win, src, page.path, page.mipmap);
                if (!tex)
                    continue;

                SpineMaterialParams mat;
                mat.texture = tex;
                mat.mvp = mvp;
                mat.blendMode = batch.blendMode;
                mat.layerOpacity = layerOpacity;
                mat.twoColor = entry.twoColor;
                mat.premulTexture = true;
                mat.effectMode = effectMode;
                mat.uvAspect = uvAspect;
                mat.effectA = effectA;
                mat.effectB = effectB;
                mat.effectC = effectC;
                mat.effectD = effectD;
                mat.effectE = effectE;
                mat.effectF = effectF;

                rootNode->appendChildNode(createBatchNode(
                    frame.vertices + batch.vertexOffset,
                    batch.vertexCount,
                    frame.indices + batch.indexOffset,
                    batch.indexCount,
                    mat));
            }
        } else {
            if (entry.quadVertices.isEmpty() || entry.quadIndices.isEmpty())
                continue;
            QSGTexture *tex = (effectMode <= 1.5f)
                                  ? textureForPath(win, src, entry.texturePath, false)
                                  : dummyTexture(win);
            if (!tex)
                continue;
            SpineMaterialParams mat;
            mat.texture = tex;
            mat.mvp = mvp;
            mat.blendMode = item.overrideMap.contains(QStringLiteral("blendMode"))
                                ? item.overrideMap.value(QStringLiteral("blendMode")).toInt()
                                : (effectMode > 1.5f ? DUX_SPINE_BLEND_ADDITIVE : DUX_SPINE_BLEND_NORMAL);
            mat.layerOpacity = layerOpacity;
            mat.twoColor = false;
            mat.premulTexture = true;
            mat.effectMode = effectMode;
            mat.uvAspect = uvAspect;
            mat.effectA = effectA;
            mat.effectB = effectB;
            mat.effectC = effectC;
            mat.effectD = effectD;
            mat.effectE = effectE;
            mat.effectF = effectF;

            rootNode->appendChildNode(createBatchNode(
                entry.quadVertices.constData(),
                uint32_t(entry.quadVertices.size()),
                entry.quadIndices.constData(),
                uint32_t(entry.quadIndices.size()),
                mat));
        }
    }

    return rootNode;
}

// ============================================================================
// SpineItem
// ============================================================================

SpineItem::SpineItem(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &SpineItem::onTick);
}

SpineItem::~SpineItem()
{
    m_timer.stop();
    clearTextures();
}

void SpineItem::setSource(const QString &value)
{
    if (m_source == value) return;
    m_source = value;
    emit sourceChanged();
    reloadSkeleton();
}

void SpineItem::setAtlas(const QString &value)
{
    if (m_atlas == value) return;
    m_atlas = value;
    emit atlasChanged();
    reloadSkeleton();
}

void SpineItem::setSkins(const QStringList &value)
{
    if (m_skins == value) return;
    m_skins = value;
    emit skinsChanged();
    if (m_instance.isValid()) {
        QString err;
        if (!m_instance.setSkins(m_skins, &err))
            setError(err);
        m_instance.advance(0.0f);
        update();
    }
}

void SpineItem::setAnimation(const QString &value)
{
    if (m_animation == value) return;
    m_animation = value;
    emit animationChanged();
    if (m_instance.isValid()) {
        QString err;
        if (!m_instance.setAnimation(0, m_animation, m_loop, &err))
            setError(err);
        m_instance.advance(0.0f);
        update();
    }
}

void SpineItem::setLoop(bool value)
{
    if (m_loop == value) return;
    m_loop = value;
    emit loopChanged();
    if (m_instance.isValid() && !m_animation.isEmpty()) {
        m_instance.setAnimation(0, m_animation, m_loop);
        update();
    }
}

void SpineItem::setPlaying(bool value)
{
    if (m_playing == value) return;
    m_playing = value;
    emit playingChanged();
    updatePlaybackTimer();
}

void SpineItem::setTwoColor(bool value)
{
    if (m_twoColor == value) return;
    m_twoColor = value;
    emit twoColorChanged();
    update();
}

void SpineItem::setMaxFps(int value)
{
    const int clamped = std::clamp(value, 1, 120);
    if (m_maxFps == clamped) return;
    m_maxFps = clamped;
    emit maxFpsChanged();
    updatePlaybackTimer();
}

void SpineItem::setDesignSize(const QSizeF &value)
{
    if (m_designSize == value) return;
    m_designSize = value;
    emit designSizeChanged();
    update();
}

void SpineItem::setError(const QString &err)
{
    if (m_errorString == err) return;
    m_errorString = err;
    emit errorStringChanged();
}

void SpineItem::reloadSkeleton()
{
    clearTextures();
    m_instance.unload();
    setError({});

    const QString jsonPath = resolveLocalPath(m_source);
    const QString atlasPath = resolveLocalPath(m_atlas);
    if (jsonPath.isEmpty() || atlasPath.isEmpty()) {
        if (m_ready) {
            m_ready = false;
            emit readyChanged();
        }
        emit metadataChanged();
        update();
        return;
    }

    QString err;
    if (!m_instance.load(jsonPath, atlasPath, &err)) {
        setError(err);
        if (m_ready) {
            m_ready = false;
            emit readyChanged();
        }
        emit metadataChanged();
        update();
        return;
    }

    if (!m_skins.isEmpty() && !m_instance.setSkins(m_skins, &err))
        setError(err);
    if (!m_animation.isEmpty() && !m_instance.setAnimation(0, m_animation, m_loop, &err))
        setError(err);
    m_instance.advance(0.0f);

    if (!m_ready) {
        m_ready = true;
        emit readyChanged();
    }
    emit metadataChanged();
    updatePlaybackTimer();
    update();
}

void SpineItem::updatePlaybackTimer()
{
    const bool active = m_playing && isVisible() && window() != nullptr && m_instance.isValid();
    if (!active) {
        m_timer.stop();
        m_hasLastFrame = false;
        return;
    }
    m_timer.setInterval(std::max(8, qRound(1000.0 / std::max(1, m_maxFps))));
    if (!m_timer.isActive()) {
        m_elapsed.start();
        m_hasLastFrame = true;
        m_timer.start();
    }
}

void SpineItem::onTick()
{
    if (!m_playing || !isVisible() || !window()) {
        updatePlaybackTimer();
        return;
    }
    double dt = 1.0 / std::max(1, m_maxFps);
    if (m_hasLastFrame) {
        dt = double(m_elapsed.restart()) / 1000.0;
        if (dt > 0.1) dt = 1.0 / std::max(1, m_maxFps);
    } else {
        m_elapsed.start();
        m_hasLastFrame = true;
    }
    advanceBy(dt);
}

void SpineItem::advanceBy(double seconds)
{
    if (!m_instance.isValid())
        return;
    m_instance.advance(static_cast<float>(std::max(0.0, seconds)));
    update();
}

QPointF SpineItem::bonePosition(const QString &boneName) const
{
    QPointF pos;
    return m_instance.boneWorldPosition(boneName, &pos) ? pos : QPointF();
}

QPointF SpineItem::slotCenter(const QString &slotName) const
{
    QPointF pos;
    return m_instance.slotWorldCenter(slotName, &pos) ? pos : QPointF();
}

QSGTexture *SpineItem::textureForPage(QQuickWindow *win, int pageIndex)
{
    const auto &pages = m_instance.pages();
    if (!win || pageIndex < 0 || pageIndex >= pages.size())
        return nullptr;
    if (m_textureWindow != win) {
        clearTextures();
        m_textureWindow = win;
    }
    if (m_pageTextures.size() != pages.size())
        m_pageTextures.resize(pages.size(), nullptr);
    if (m_pageTextures[pageIndex])
        return m_pageTextures[pageIndex];

    QImage img(pages[pageIndex].path);
    if (img.isNull())
        return nullptr;
    QSGTexture *tex = createTextureFromImage(win, preparePremulTextureImage(img, pages[pageIndex].pma), pages[pageIndex].mipmap);
    m_pageTextures[pageIndex] = tex;
    return tex;
}

void SpineItem::clearTextures()
{
    qDeleteAll(m_pageTextures);
    m_pageTextures.clear();
    m_textureWindow = nullptr;
}

void SpineItem::releaseResources()
{
    m_timer.stop();
    clearTextures();
}

void SpineItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    if (change == ItemVisibleHasChanged || change == ItemSceneChange) {
        if (change == ItemSceneChange && value.window != m_textureWindow)
            clearTextures();
        updatePlaybackTimer();
    }
    QQuickItem::itemChange(change, value);
}

QSGNode *SpineItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    QSGNode *rootNode = oldNode ? oldNode : new QSGNode();
    while (rootNode->childCount() > 0) {
        QSGNode *child = rootNode->firstChild();
        rootNode->removeChildNode(child);
        delete child;
    }

    QQuickWindow *win = window();
    if (!win || !m_instance.isValid() || width() <= 0 || height() <= 0)
        return rootNode;

    DuxSpineFrame frame{};
    if (!m_instance.render(frame) || frame.batchCount == 0)
        return rootNode;

    const float viewW = float(width());
    const float viewH = float(height());
    const float desW = float(std::max(1.0, m_designSize.width()));
    const float desH = float(std::max(1.0, m_designSize.height()));
    const float s = std::min(viewW / desW, viewH / desH);

    QMatrix4x4 mvp;
    mvp.translate(viewW * 0.5f, viewH * 0.5f, 0.0f);
    mvp.scale(s, -s, 1.0f);

    const auto &pages = m_instance.pages();
    for (uint32_t b = 0; b < frame.batchCount; ++b) {
        const DuxSpineBatch &batch = frame.batches[b];
        if (batch.pageIndex < 0 || batch.pageIndex >= pages.size() || batch.vertexCount == 0 || batch.indexCount == 0)
            continue;
        QSGTexture *tex = textureForPage(win, batch.pageIndex);
        if (!tex)
            continue;

        SpineMaterialParams mat;
        mat.texture = tex;
        mat.mvp = mvp;
        mat.blendMode = batch.blendMode;
        mat.layerOpacity = 1.0f;
        mat.twoColor = m_twoColor;
        mat.premulTexture = true;
        rootNode->appendChildNode(createBatchNode(
            frame.vertices + batch.vertexOffset,
            batch.vertexCount,
            frame.indices + batch.indexOffset,
            batch.indexCount,
            mat));
    }

    return rootNode;
}
