#include "spine_material.h"

#include <QSGTexture>
#include <cstring>

namespace {

struct alignas(16) SpineUniformBlock {
    float qtMatrix[16];
    float mvp[16];
    float qtOpacity;
    float layerOpacity;
    float twoColor;
    float premulTexture;
    float effectMode;
    float uvAspect;
    float pad1;
    float pad2;
    float effectA[4];
    float effectB[4];
    float effectC[4];
    float effectD[4];
    float effectE[4];
    float effectF[4];
};
static_assert(sizeof(SpineUniformBlock) == 256);

int compareVec4(const QVector4D &a, const QVector4D &b)
{
    if (a.x() != b.x()) return a.x() < b.x() ? -1 : 1;
    if (a.y() != b.y()) return a.y() < b.y() ? -1 : 1;
    if (a.z() != b.z()) return a.z() < b.z() ? -1 : 1;
    if (a.w() != b.w()) return a.w() < b.w() ? -1 : 1;
    return 0;
}

} // namespace

SpineMaterial::SpineMaterial()
{
    setFlag(QSGMaterial::Blending, true);
}

QSGMaterialType *SpineMaterial::type() const
{
    static QSGMaterialType materialType;
    return &materialType;
}

QSGMaterialShader *SpineMaterial::createShader(QSGRendererInterface::RenderMode) const
{
    return new SpineMaterialShader();
}

int SpineMaterial::compare(const QSGMaterial *other) const
{
    const auto *rhs = static_cast<const SpineMaterial *>(other);
    if (texture != rhs->texture) return texture < rhs->texture ? -1 : 1;
    if (blendMode != rhs->blendMode) return blendMode < rhs->blendMode ? -1 : 1;
    if (twoColor != rhs->twoColor) return twoColor ? 1 : -1;
    if (premulTexture != rhs->premulTexture) return premulTexture ? 1 : -1;
    if (effectMode != rhs->effectMode) return effectMode < rhs->effectMode ? -1 : 1;
    if (uvAspect != rhs->uvAspect) return uvAspect < rhs->uvAspect ? -1 : 1;
    if (layerOpacity != rhs->layerOpacity) return layerOpacity < rhs->layerOpacity ? -1 : 1;
    if (const int c = compareVec4(effectA, rhs->effectA); c != 0) return c;
    if (const int c = compareVec4(effectB, rhs->effectB); c != 0) return c;
    if (const int c = compareVec4(effectC, rhs->effectC); c != 0) return c;
    if (const int c = compareVec4(effectD, rhs->effectD); c != 0) return c;
    if (const int c = compareVec4(effectE, rhs->effectE); c != 0) return c;
    if (const int c = compareVec4(effectF, rhs->effectF); c != 0) return c;
    const int cmp = std::memcmp(mvp.constData(), rhs->mvp.constData(), 16 * sizeof(float));
    if (cmp != 0) return cmp < 0 ? -1 : 1;
    return 0;
}

SpineMaterialShader::SpineMaterialShader()
{
    setFlags(QSGMaterialShader::UpdatesGraphicsPipelineState);
    setShaderFileName(VertexStage, QStringLiteral(":/dux/spine/shaders/spine.vert.qsb"));
    setShaderFileName(FragmentStage, QStringLiteral(":/dux/spine/shaders/spine.frag.qsb"));
}

bool SpineMaterialShader::updateUniformData(RenderState &state,
                                            QSGMaterial *newMaterial,
                                            QSGMaterial *)
{
    auto *mat = static_cast<SpineMaterial *>(newMaterial);
    QByteArray *buf = state.uniformData();
    if (buf->size() < int(sizeof(SpineUniformBlock)))
        return false;

    SpineUniformBlock block{};
    std::memcpy(block.qtMatrix, state.combinedMatrix().constData(), sizeof(block.qtMatrix));
    std::memcpy(block.mvp, mat->mvp.constData(), sizeof(block.mvp));
    block.qtOpacity = state.opacity();
    block.layerOpacity = mat->layerOpacity;
    block.twoColor = mat->twoColor ? 1.0f : 0.0f;
    block.premulTexture = mat->premulTexture ? 1.0f : 0.0f;
    block.effectMode = mat->effectMode;
    block.uvAspect = mat->uvAspect;
    block.effectA[0] = mat->effectA.x();
    block.effectA[1] = mat->effectA.y();
    block.effectA[2] = mat->effectA.z();
    block.effectA[3] = mat->effectA.w();
    block.effectB[0] = mat->effectB.x();
    block.effectB[1] = mat->effectB.y();
    block.effectB[2] = mat->effectB.z();
    block.effectB[3] = mat->effectB.w();
    block.effectC[0] = mat->effectC.x();
    block.effectC[1] = mat->effectC.y();
    block.effectC[2] = mat->effectC.z();
    block.effectC[3] = mat->effectC.w();
    block.effectD[0] = mat->effectD.x();
    block.effectD[1] = mat->effectD.y();
    block.effectD[2] = mat->effectD.z();
    block.effectD[3] = mat->effectD.w();
    block.effectE[0] = mat->effectE.x();
    block.effectE[1] = mat->effectE.y();
    block.effectE[2] = mat->effectE.z();
    block.effectE[3] = mat->effectE.w();
    block.effectF[0] = mat->effectF.x();
    block.effectF[1] = mat->effectF.y();
    block.effectF[2] = mat->effectF.z();
    block.effectF[3] = mat->effectF.w();

    std::memcpy(buf->data(), &block, sizeof(SpineUniformBlock));
    return true;
}

void SpineMaterialShader::updateSampledImage(RenderState &state,
                                             int binding,
                                             QSGTexture **texture,
                                             QSGMaterial *newMaterial,
                                             QSGMaterial *)
{
    if (binding != 1)
        return;
    auto *mat = static_cast<SpineMaterial *>(newMaterial);
    if (mat->texture)
        mat->texture->commitTextureOperations(state.rhi(), state.resourceUpdateBatch());
    *texture = mat->texture;
}

bool SpineMaterialShader::updateGraphicsPipelineState(RenderState &,
                                                      GraphicsPipelineState *ps,
                                                      QSGMaterial *newMaterial,
                                                      QSGMaterial *)
{
    auto *mat = static_cast<SpineMaterial *>(newMaterial);
    ps->blendEnable = true;
    ps->cullMode = GraphicsPipelineState::CullNone;
    ps->separateBlendFactors = true;

    switch (mat->blendMode) {
    case DUX_SPINE_BLEND_ADDITIVE:
        ps->srcColor = GraphicsPipelineState::One;
        ps->dstColor = GraphicsPipelineState::One;
        ps->srcAlpha = GraphicsPipelineState::Zero;
        ps->dstAlpha = GraphicsPipelineState::One;
        break;
    case DUX_SPINE_BLEND_MULTIPLY:
        ps->srcColor = GraphicsPipelineState::DstColor;
        ps->dstColor = GraphicsPipelineState::OneMinusSrcAlpha;
        ps->srcAlpha = GraphicsPipelineState::Zero;
        ps->dstAlpha = GraphicsPipelineState::One;
        break;
    case DUX_SPINE_BLEND_SCREEN:
        ps->srcColor = GraphicsPipelineState::One;
        ps->dstColor = GraphicsPipelineState::OneMinusSrcColor;
        ps->srcAlpha = GraphicsPipelineState::Zero;
        ps->dstAlpha = GraphicsPipelineState::One;
        break;
    case DUX_SPINE_BLEND_NORMAL:
    default:
        ps->srcColor = GraphicsPipelineState::One;
        ps->dstColor = GraphicsPipelineState::OneMinusSrcAlpha;
        ps->srcAlpha = GraphicsPipelineState::One;
        ps->dstAlpha = GraphicsPipelineState::OneMinusSrcAlpha;
        break;
    }
    return true;
}
