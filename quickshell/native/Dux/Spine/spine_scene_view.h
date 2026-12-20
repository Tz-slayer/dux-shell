#pragma once

#include "spine_runtime.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QMatrix4x4>
#include <QPointer>
#include <QQuickItem>
#include <QSGTexture>
#include <QSet>
#include <QSizeF>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QVector3D>
#include <QVector4D>

#include <memory>
#include <mutex>
#include <vector>

class SpineSceneView : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QSizeF designSize READ designSize WRITE setDesignSize NOTIFY designSizeChanged)
    Q_PROPERTY(float fov READ fov WRITE setFov NOTIFY fovChanged)
    Q_PROPERTY(QVector3D cameraPosition READ cameraPosition WRITE setCameraPosition NOTIFY cameraPositionChanged)
    Q_PROPERTY(QVector3D cameraOffset READ cameraOffset WRITE setCameraOffset NOTIFY cameraOffsetChanged)
    Q_PROPERTY(bool fillCrop READ fillCrop WRITE setFillCrop NOTIFY fillCropChanged)
    Q_PROPERTY(float zoom READ zoom WRITE setZoom NOTIFY zoomChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(int maxFps READ maxFps WRITE setMaxFps NOTIFY maxFpsChanged)
    Q_PROPERTY(QVariantList layers READ layers WRITE setLayers NOTIFY layersChanged)
    Q_PROPERTY(QVariantMap layerEffects READ layerEffects WRITE setLayerEffects NOTIFY layerEffectsChanged)
    Q_PROPERTY(SpineSceneView *sharedSource READ sharedSource WRITE setSharedSource NOTIFY sharedSourceChanged)
    Q_PROPERTY(QStringList includeLayerIds READ includeLayerIds WRITE setIncludeLayerIds NOTIFY includeLayerIdsChanged)
    Q_PROPERTY(QStringList excludeLayerIds READ excludeLayerIds WRITE setExcludeLayerIds NOTIFY excludeLayerIdsChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorStringChanged)

public:
    explicit SpineSceneView(QQuickItem *parent = nullptr);
    ~SpineSceneView() override;

    QSizeF designSize() const { return m_designSize; }
    float fov() const { return m_fov; }
    QVector3D cameraPosition() const { return m_cameraPosition; }
    QVector3D cameraOffset() const { return m_cameraOffset; }
    bool fillCrop() const { return m_fillCrop; }
    float zoom() const { return m_zoom; }
    bool playing() const { return m_playing; }
    int maxFps() const { return m_maxFps; }
    QVariantList layers() const { return m_layers; }
    QVariantMap layerEffects() const { return m_layerEffects; }
    SpineSceneView *sharedSource() const { return m_sharedSource.data(); }
    QStringList includeLayerIds() const { return m_includeLayerIds; }
    QStringList excludeLayerIds() const { return m_excludeLayerIds; }
    bool ready() const;
    QString errorString() const { return m_errorString; }

    void setDesignSize(const QSizeF &value);
    void setFov(float value);
    void setCameraPosition(const QVector3D &value);
    void setCameraOffset(const QVector3D &value);
    void setFillCrop(bool value);
    void setZoom(float value);
    void setPlaying(bool value);
    void setMaxFps(int value);
    void setLayers(const QVariantList &value);
    void setLayerEffects(const QVariantMap &value);
    void setSharedSource(SpineSceneView *source);
    void setIncludeLayerIds(const QStringList &value);
    void setExcludeLayerIds(const QStringList &value);

    Q_INVOKABLE void advanceBy(double seconds);
    Q_INVOKABLE void resetAnimations();
    Q_INVOKABLE QVariantMap projectPoint(const QVector3D &worldPos) const;
    Q_INVOKABLE QVariantMap layerBoneScreenPos(const QString &layerId, const QString &boneName) const;
    Q_INVOKABLE QVariantMap layerSlotScreenPos(const QString &layerId, const QString &slotName) const;
    Q_INVOKABLE QVariantMap layerSlotWorldPos(const QString &layerId, const QString &slotName) const;
    Q_INVOKABLE QVariantMap screenToLayerPlaneUv(const QString &layerId, qreal normX, qreal normY) const;
    Q_INVOKABLE QVariantMap projectWorldToLayerPlaneUv(const QString &layerId, const QVector3D &worldPos) const;

signals:
    void designSizeChanged();
    void fovChanged();
    void cameraPositionChanged();
    void cameraOffsetChanged();
    void fillCropChanged();
    void zoomChanged();
    void playingChanged();
    void maxFpsChanged();
    void layersChanged();
    void layerEffectsChanged();
    void sharedSourceChanged();
    void includeLayerIdsChanged();
    void excludeLayerIdsChanged();
    void readyChanged();
    void errorStringChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    void releaseResources() override;

private:
    struct LayerEntry {
        QString id;
        QString kind; // "spine" or "quad"
        QString jsonPath;
        QString atlasPath;
        QStringList skins;
        QString animation;
        bool loop = true;
        bool twoColor = false;
        QString texturePath;
        QVector<DuxSpineVertex> quadVertices;
        QVector<uint16_t> quadIndices;
        QVector3D position;
        QVector3D rotation;
        QVector3D scale = QVector3D(1.0f, 1.0f, 1.0f);
        int renderOrder = 0;
        int sourceIndex = 0;
        float opacity = 1.0f;
        bool visible = true;
        float effectMode = 0.0f;
        float uvAspect = 1.0f;
        QVector4D effectA;
        QVector4D effectB;
        QVector4D effectC;
        QVector4D effectD;
        QVector4D effectE;
        QVector4D effectF;
        std::unique_ptr<SpineInstance> spine;
    };

    void rebuildLayers();
    void updatePlaybackTimer();
    void notifySlices();
    void onTick();
    QMatrix4x4 computeViewProjectionMatrix() const;
    QMatrix4x4 layerModelMatrix(const LayerEntry &entry, const QVariantMap &overrideMap) const;
    QSGTexture *textureForPath(QQuickWindow *win, const SpineSceneView *imageOwner, const QString &path, bool mipmap);
    QSGTexture *dummyTexture(QQuickWindow *win);
    void clearTextures();
    void setError(const QString &err);

    QSizeF m_designSize = QSizeF(2500.0, 1080.0);
    float m_fov = 31.417f;
    QVector3D m_cameraPosition = QVector3D(0.0f, 0.0f, 1920.0f);
    QVector3D m_cameraOffset;
    bool m_fillCrop = true;
    float m_zoom = 1.0f;
    bool m_playing = true;
    int m_maxFps = 60;
    QVariantList m_layers;
    QVariantMap m_layerEffects;
    QPointer<SpineSceneView> m_sharedSource;
    QStringList m_includeLayerIds;
    QStringList m_excludeLayerIds;
    QSet<QString> m_includeSet;
    QSet<QString> m_excludeSet;
    QList<QPointer<SpineSceneView>> m_slices;
    bool m_ready = false;
    QString m_errorString;

    mutable std::mutex m_renderMutex;
    std::vector<std::unique_ptr<LayerEntry>> m_entries;
    QHash<QString, int> m_idToEntryIndex;
    QHash<QString, QImage> m_imageCache;
    QHash<QString, QSGTexture *> m_textureCache;
    QSGTexture *m_dummyTexture = nullptr;
    QQuickWindow *m_textureWindow = nullptr;
    bool m_geometryDirty = true;

    QTimer m_timer;
    QElapsedTimer m_elapsed;
    bool m_hasLastFrame = false;
};

class SpineItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QString atlas READ atlas WRITE setAtlas NOTIFY atlasChanged)
    Q_PROPERTY(QStringList skins READ skins WRITE setSkins NOTIFY skinsChanged)
    Q_PROPERTY(QString animation READ animation WRITE setAnimation NOTIFY animationChanged)
    Q_PROPERTY(bool loop READ loop WRITE setLoop NOTIFY loopChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(bool twoColor READ twoColor WRITE setTwoColor NOTIFY twoColorChanged)
    Q_PROPERTY(int maxFps READ maxFps WRITE setMaxFps NOTIFY maxFpsChanged)
    Q_PROPERTY(QSizeF designSize READ designSize WRITE setDesignSize NOTIFY designSizeChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorStringChanged)
    Q_PROPERTY(QStringList availableSkins READ availableSkins NOTIFY metadataChanged)
    Q_PROPERTY(QStringList availableAnimations READ availableAnimations NOTIFY metadataChanged)

public:
    explicit SpineItem(QQuickItem *parent = nullptr);
    ~SpineItem() override;

    QString source() const { return m_source; }
    QString atlas() const { return m_atlas; }
    QStringList skins() const { return m_skins; }
    QString animation() const { return m_animation; }
    bool loop() const { return m_loop; }
    bool playing() const { return m_playing; }
    bool twoColor() const { return m_twoColor; }
    int maxFps() const { return m_maxFps; }
    QSizeF designSize() const { return m_designSize; }
    bool ready() const { return m_ready; }
    QString errorString() const { return m_errorString; }
    QStringList availableSkins() const { return m_instance.skins(); }
    QStringList availableAnimations() const { return m_instance.animations(); }

    void setSource(const QString &value);
    void setAtlas(const QString &value);
    void setSkins(const QStringList &value);
    void setAnimation(const QString &value);
    void setLoop(bool value);
    void setPlaying(bool value);
    void setTwoColor(bool value);
    void setMaxFps(int value);
    void setDesignSize(const QSizeF &value);

    Q_INVOKABLE void advanceBy(double seconds);
    Q_INVOKABLE QPointF bonePosition(const QString &boneName) const;
    Q_INVOKABLE QPointF slotCenter(const QString &slotName) const;

signals:
    void sourceChanged();
    void atlasChanged();
    void skinsChanged();
    void animationChanged();
    void loopChanged();
    void playingChanged();
    void twoColorChanged();
    void maxFpsChanged();
    void designSizeChanged();
    void readyChanged();
    void errorStringChanged();
    void metadataChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    void releaseResources() override;

private:
    void reloadSkeleton();
    void updatePlaybackTimer();
    void onTick();
    QSGTexture *textureForPage(QQuickWindow *win, int pageIndex);
    void clearTextures();
    void setError(const QString &err);

    QString m_source;
    QString m_atlas;
    QStringList m_skins;
    QString m_animation;
    bool m_loop = true;
    bool m_playing = true;
    bool m_twoColor = false;
    int m_maxFps = 60;
    QSizeF m_designSize = QSizeF(2500.0, 1080.0);
    bool m_ready = false;
    QString m_errorString;

    SpineInstance m_instance;
    QVector<QSGTexture *> m_pageTextures;
    QQuickWindow *m_textureWindow = nullptr;
    QTimer m_timer;
    QElapsedTimer m_elapsed;
    bool m_hasLastFrame = false;
};
