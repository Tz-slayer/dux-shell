#pragma once

#include "spine_abi.h"

#include <QMatrix4x4>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGTexture>
#include <QVector4D>

struct SpineMaterialParams {
    QSGTexture *texture = nullptr;
    QMatrix4x4 mvp;
    int blendMode = DUX_SPINE_BLEND_NORMAL;
    float layerOpacity = 1.0f;
    bool twoColor = false;
    bool premulTexture = false;
    float effectMode = 0.0f;
    float uvAspect = 1.0f;
    QVector4D effectA;
    QVector4D effectB;
    QVector4D effectC;
    QVector4D effectD;
    QVector4D effectE;
    QVector4D effectF;
};

class SpineMaterial final : public QSGMaterial {
public:
    SpineMaterial();

    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode renderMode) const override;
    int compare(const QSGMaterial *other) const override;

    void apply(const SpineMaterialParams &p)
    {
        texture = p.texture;
        mvp = p.mvp;
        blendMode = p.blendMode;
        layerOpacity = p.layerOpacity;
        twoColor = p.twoColor;
        premulTexture = p.premulTexture;
        effectMode = p.effectMode;
        uvAspect = p.uvAspect;
        effectA = p.effectA;
        effectB = p.effectB;
        effectC = p.effectC;
        effectD = p.effectD;
        effectE = p.effectE;
        effectF = p.effectF;
    }

    QSGTexture *texture = nullptr;
    QMatrix4x4 mvp;
    int blendMode = DUX_SPINE_BLEND_NORMAL;
    float layerOpacity = 1.0f;
    bool twoColor = false;
    bool premulTexture = false;
    float effectMode = 0.0f;
    float uvAspect = 1.0f;
    QVector4D effectA;
    QVector4D effectB;
    QVector4D effectC;
    QVector4D effectD;
    QVector4D effectE;
    QVector4D effectF;
};

class SpineMaterialShader final : public QSGMaterialShader {
public:
    SpineMaterialShader();

    bool updateUniformData(RenderState &state,
                           QSGMaterial *newMaterial,
                           QSGMaterial *oldMaterial) override;
    void updateSampledImage(RenderState &state,
                            int binding,
                            QSGTexture **texture,
                            QSGMaterial *newMaterial,
                            QSGMaterial *oldMaterial) override;
    bool updateGraphicsPipelineState(RenderState &state,
                                     GraphicsPipelineState *ps,
                                     QSGMaterial *newMaterial,
                                     QSGMaterial *oldMaterial) override;
};
