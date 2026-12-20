#include "spine_abi.h"

#include <spine/SkeletonRenderer.h>
#include <spine/spine.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace spine {
SpineExtension *getDefaultExtension()
{
    return new DefaultSpineExtension();
}
}

namespace {

void copyError(char *buf, uint32_t len, const char *msg)
{
    if (!buf || len == 0)
        return;
    std::snprintf(buf, len, "%s", msg ? msg : "unknown spine error");
}

int32_t mapBlendMode(spine::BlendMode mode)
{
    switch (mode) {
    case spine::BlendMode_Additive:
        return DUX_SPINE_BLEND_ADDITIVE;
    case spine::BlendMode_Multiply:
        return DUX_SPINE_BLEND_MULTIPLY;
    case spine::BlendMode_Screen:
        return DUX_SPINE_BLEND_SCREEN;
    case spine::BlendMode_Normal:
    default:
        return DUX_SPINE_BLEND_NORMAL;
    }
}

bool isMipmapFilter(spine::TextureFilter filter)
{
    return filter == spine::TextureFilter_MipMap ||
           filter == spine::TextureFilter_MipMapNearestNearest ||
           filter == spine::TextureFilter_MipMapLinearNearest ||
           filter == spine::TextureFilter_MipMapNearestLinear ||
           filter == spine::TextureFilter_MipMapLinearLinear;
}

class PageRecorder final : public spine::TextureLoader {
public:
    struct PageRecord {
        std::string path;
        int32_t width = 0;
        int32_t height = 0;
        int32_t pma = 0;
        int32_t mipmap = 0;
    };

    std::vector<PageRecord> pages;

    void load(spine::AtlasPage &page, const spine::String &path) override
    {
        const int32_t index = static_cast<int32_t>(pages.size());
        PageRecord rec;
        rec.path = path.buffer() ? path.buffer() : "";
        rec.width = static_cast<int32_t>(page.width);
        rec.height = static_cast<int32_t>(page.height);
        rec.pma = page.pma ? 1 : 0;
        rec.mipmap = isMipmapFilter(page.minFilter) ? 1 : 0;
        pages.push_back(std::move(rec));
        page.texture = reinterpret_cast<void *>(static_cast<uintptr_t>(index + 1));
    }

    void unload(void *) override {}
};

void unpackArgb(uint32_t argb, float &r, float &g, float &b, float &a)
{
    a = float((argb >> 24) & 0xffU) / 255.0f;
    r = float((argb >> 16) & 0xffU) / 255.0f;
    g = float((argb >> 8) & 0xffU) / 255.0f;
    b = float(argb & 0xffU) / 255.0f;
}

} // namespace

struct DuxSpineHandle {
    PageRecorder loader;
    std::unique_ptr<spine::Atlas> atlas;
    std::unique_ptr<spine::SkeletonData> data;
    std::unique_ptr<spine::Skin> combinedSkin;
    std::unique_ptr<spine::Skeleton> skeleton;
    std::unique_ptr<spine::AnimationStateData> stateData;
    std::unique_ptr<spine::AnimationState> state;
    spine::SkeletonRenderer renderer;

    std::vector<std::string> skinNames;
    std::vector<std::string> animNames;
    std::vector<float> animDurations;

    std::vector<DuxSpineVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<DuxSpineBatch> batches;

    struct StoredSlotTint {
        std::string slotName;
        float r = 1.0f;
        float g = 1.0f;
        float b = 1.0f;
        float a = 1.0f;
        float glowR = 0.0f;
        float glowG = 0.0f;
        float glowB = 0.0f;
    };
    std::vector<StoredSlotTint> slotTints;
};

namespace {

void setupPose(spine::Skeleton &skeleton)
{
#if SPINE_RT_43
    skeleton.setupPose();
#else
    skeleton.setToSetupPose();
#endif
}

DuxSpineHandle *apiCreate(const char *jsonBytes, uint32_t jsonLen,
                          const char *atlasPath,
                          char *errBuf, uint32_t errBufLen)
{
    spine::Bone::setYDown(false);
    if (!jsonBytes || jsonLen == 0 || !atlasPath || !atlasPath[0]) {
        copyError(errBuf, errBufLen, "missing skeleton json or atlas path");
        return nullptr;
    }

    auto handle = std::make_unique<DuxSpineHandle>();
    handle->atlas = std::make_unique<spine::Atlas>(atlasPath, &handle->loader);
    if (handle->atlas->getPages().size() == 0 || handle->loader.pages.empty()) {
        copyError(errBuf, errBufLen, "atlas failed to load or contains no pages");
        return nullptr;
    }

#if SPINE_RT_43
    spine::SkeletonJson parser(*handle->atlas);
#else
    spine::SkeletonJson parser(handle->atlas.get());
#endif
    std::string jsonCopy(jsonBytes, jsonLen);
    handle->data.reset(parser.readSkeletonData(jsonCopy.c_str()));
    if (!handle->data) {
        const char *msg = parser.getError().buffer();
        copyError(errBuf, errBufLen, msg ? msg : "skeleton json parse failed");
        return nullptr;
    }

    handle->combinedSkin = std::make_unique<spine::Skin>("dux-combined");
#if SPINE_RT_43
    handle->skeleton = std::make_unique<spine::Skeleton>(*handle->data);
    handle->stateData = std::make_unique<spine::AnimationStateData>(*handle->data);
    handle->state = std::make_unique<spine::AnimationState>(*handle->stateData);
#else
    handle->skeleton = std::make_unique<spine::Skeleton>(handle->data.get());
    handle->stateData = std::make_unique<spine::AnimationStateData>(handle->data.get());
    handle->state = std::make_unique<spine::AnimationState>(handle->stateData.get());
#endif

    const auto &skins = handle->data->getSkins();
    handle->skinNames.reserve(skins.size());
    for (size_t i = 0; i < skins.size(); ++i) {
        const char *name = skins[i]->getName().buffer();
        handle->skinNames.emplace_back(name ? name : "");
    }

    const auto &anims = handle->data->getAnimations();
    handle->animNames.reserve(anims.size());
    handle->animDurations.reserve(anims.size());
    for (size_t i = 0; i < anims.size(); ++i) {
        const char *name = anims[i]->getName().buffer();
        handle->animNames.emplace_back(name ? name : "");
        handle->animDurations.push_back(anims[i]->getDuration());
    }

    setupPose(*handle->skeleton);
    handle->skeleton->updateWorldTransform(spine::Physics_Update);
    return handle.release();
}

void apiDestroy(DuxSpineHandle *handle)
{
    delete handle;
}

int32_t apiPageCount(const DuxSpineHandle *handle)
{
    return handle ? static_cast<int32_t>(handle->loader.pages.size()) : 0;
}

int32_t apiPageInfo(const DuxSpineHandle *handle, int32_t index, DuxSpinePageInfo *outInfo)
{
    if (!handle || !outInfo || index < 0 || index >= static_cast<int32_t>(handle->loader.pages.size()))
        return 0;
    const auto &rec = handle->loader.pages[static_cast<size_t>(index)];
    outInfo->path = rec.path.c_str();
    outInfo->width = rec.width;
    outInfo->height = rec.height;
    outInfo->pma = rec.pma;
    outInfo->mipmap = rec.mipmap;
    return 1;
}

int32_t apiSkinCount(const DuxSpineHandle *handle)
{
    return handle ? static_cast<int32_t>(handle->skinNames.size()) : 0;
}

const char *apiSkinName(const DuxSpineHandle *handle, int32_t index)
{
    if (!handle || index < 0 || index >= static_cast<int32_t>(handle->skinNames.size()))
        return nullptr;
    return handle->skinNames[static_cast<size_t>(index)].c_str();
}

int32_t apiAnimationCount(const DuxSpineHandle *handle)
{
    return handle ? static_cast<int32_t>(handle->animNames.size()) : 0;
}

const char *apiAnimationName(const DuxSpineHandle *handle, int32_t index, float *outDuration)
{
    if (!handle || index < 0 || index >= static_cast<int32_t>(handle->animNames.size()))
        return nullptr;
    if (outDuration)
        *outDuration = handle->animDurations[static_cast<size_t>(index)];
    return handle->animNames[static_cast<size_t>(index)].c_str();
}

int32_t apiSetSkins(DuxSpineHandle *handle, const char **skinNames, int32_t count,
                    char *errBuf, uint32_t errBufLen)
{
    if (!handle) {
        copyError(errBuf, errBufLen, "null handle");
        return 0;
    }
    handle->combinedSkin = std::make_unique<spine::Skin>("dux-combined");
    if (skinNames && count > 0) {
        for (int32_t i = 0; i < count; ++i) {
            if (!skinNames[i] || !skinNames[i][0])
                continue;
            spine::Skin *skin = handle->data->findSkin(skinNames[i]);
            if (!skin) {
                std::string msg = std::string("unknown skin: ") + skinNames[i];
                copyError(errBuf, errBufLen, msg.c_str());
                return 0;
            }
#if SPINE_RT_43
            handle->combinedSkin->addSkin(*skin);
#else
            handle->combinedSkin->addSkin(skin);
#endif
        }
        handle->skeleton->setSkin(handle->combinedSkin.get());
    } else {
        handle->skeleton->setSkin(static_cast<spine::Skin *>(nullptr));
    }
    setupPose(*handle->skeleton);
    handle->state->apply(*handle->skeleton);
    handle->skeleton->updateWorldTransform(spine::Physics_Update);
    return 1;
}

int32_t apiSetAnimation(DuxSpineHandle *handle, int32_t trackIndex,
                        const char *animName, int32_t loop,
                        char *errBuf, uint32_t errBufLen)
{
    if (!handle) {
        copyError(errBuf, errBufLen, "null handle");
        return 0;
    }
    if (!animName || !animName[0]) {
        handle->state->clearTrack(trackIndex);
        setupPose(*handle->skeleton);
        handle->skeleton->updateWorldTransform(spine::Physics_Update);
        return 1;
    }
    spine::Animation *anim = handle->data->findAnimation(animName);
    if (!anim) {
        std::string msg = std::string("unknown animation: ") + animName;
        copyError(errBuf, errBufLen, msg.c_str());
        return 0;
    }
#if SPINE_RT_43
    handle->state->setAnimation(trackIndex, *anim, loop != 0);
#else
    handle->state->setAnimation(trackIndex, anim, loop != 0);
#endif
    handle->state->apply(*handle->skeleton);
    handle->skeleton->updateWorldTransform(spine::Physics_Update);
    return 1;
}

void apiResetPose(DuxSpineHandle *handle)
{
    if (!handle)
        return;
    setupPose(*handle->skeleton);
    handle->state->apply(*handle->skeleton);
    handle->skeleton->updateWorldTransform(spine::Physics_Update);
}

void apiAdvance(DuxSpineHandle *handle, float deltaSeconds)
{
    if (!handle)
        return;
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f)
        deltaSeconds = 0.0f;
    handle->skeleton->update(deltaSeconds);
    handle->state->update(deltaSeconds);
    handle->state->apply(*handle->skeleton);
    handle->skeleton->updateWorldTransform(spine::Physics_Update);
}

struct ResolvedSlotBox {
    int32_t pageIndex = -1;
    float uMin = 0.0f;
    float vMin = 0.0f;
    float uMax = 0.0f;
    float vMax = 0.0f;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
    float glowR = 0.0f;
    float glowG = 0.0f;
    float glowB = 0.0f;
};

bool resolveSlotBox(DuxSpineHandle *handle,
                    const DuxSpineHandle::StoredSlotTint &tint,
                    ResolvedSlotBox &outBox)
{
    if (!handle || !handle->skeleton || tint.slotName.empty())
        return false;
    spine::Slot *slot = handle->skeleton->findSlot(tint.slotName.c_str());
    if (!slot)
        return false;

#if SPINE_RT_43
    spine::Attachment *att = slot->getAppliedPose().getAttachment();
#else
    spine::Attachment *att = slot->getAttachment();
#endif
    if (!att)
        return false;

    spine::TextureRegion *region = nullptr;
    if (att->getRTTI().isExactly(spine::RegionAttachment::rtti)) {
        auto *regAtt = static_cast<spine::RegionAttachment *>(att);
#if SPINE_RT_43
        spine::Sequence &seq = regAtt->getSequence();
        region = seq.getRegion(seq.resolveIndex(slot->getAppliedPose()));
#else
        region = regAtt->getRegion();
#endif
    } else if (att->getRTTI().isExactly(spine::MeshAttachment::rtti)) {
        auto *meshAtt = static_cast<spine::MeshAttachment *>(att);
#if SPINE_RT_43
        spine::Sequence &seq = meshAtt->getSequence();
        region = seq.getRegion(seq.resolveIndex(slot->getAppliedPose()));
#else
        region = meshAtt->getRegion();
#endif
    }
    if (!region)
        return false;

#if SPINE_RT_43
    const void *texPtr = region->getRendererObject();
    const float u1 = region->getU();
    const float v1 = region->getV();
    const float u2 = region->getU2();
    const float v2 = region->getV2();
#else
    const void *texPtr = region->rendererObject;
    const float u1 = region->u;
    const float v1 = region->v;
    const float u2 = region->u2;
    const float v2 = region->v2;
#endif
    const int32_t pageIndex = static_cast<int32_t>(reinterpret_cast<uintptr_t>(texPtr)) - 1;
    if (pageIndex < 0 || pageIndex >= static_cast<int32_t>(handle->loader.pages.size()))
        return false;

    constexpr float kEps = 1e-4f;
    outBox.pageIndex = pageIndex;
    outBox.uMin = std::min(u1, u2) - kEps;
    outBox.uMax = std::max(u1, u2) + kEps;
    outBox.vMin = std::min(v1, v2) - kEps;
    outBox.vMax = std::max(v1, v2) + kEps;
    outBox.r = tint.r;
    outBox.g = tint.g;
    outBox.b = tint.b;
    outBox.a = tint.a;
    outBox.glowR = tint.glowR;
    outBox.glowG = tint.glowG;
    outBox.glowB = tint.glowB;
    return true;
}

void apiSetSlotTints(DuxSpineHandle *handle, const DuxSpineSlotTint *tints, int32_t count)
{
    if (!handle)
        return;
    handle->slotTints.clear();
    if (!tints || count <= 0)
        return;
    handle->slotTints.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        if (!tints[i].slotName || !tints[i].slotName[0])
            continue;
        DuxSpineHandle::StoredSlotTint rec;
        rec.slotName = tints[i].slotName;
        rec.r = tints[i].r;
        rec.g = tints[i].g;
        rec.b = tints[i].b;
        rec.a = tints[i].a;
        rec.glowR = tints[i].glowR;
        rec.glowG = tints[i].glowG;
        rec.glowB = tints[i].glowB;
        handle->slotTints.push_back(std::move(rec));
    }
}

int32_t apiRender(DuxSpineHandle *handle, DuxSpineFrame *outFrame)
{
    if (!handle || !outFrame)
        return 0;

    handle->vertices.clear();
    handle->indices.clear();
    handle->batches.clear();

    std::vector<ResolvedSlotBox> resolvedBoxes;
    if (!handle->slotTints.empty()) {
        resolvedBoxes.reserve(handle->slotTints.size());
        for (const auto &tint : handle->slotTints) {
            ResolvedSlotBox box;
            if (resolveSlotBox(handle, tint, box))
                resolvedBoxes.push_back(box);
        }
    }

    spine::RenderCommand *cmd = handle->renderer.render(*handle->skeleton);
    for (; cmd; cmd = cmd->next) {
        if (cmd->numVertices <= 0 || cmd->numIndices <= 0 || !cmd->texture || !cmd->positions || !cmd->uvs)
            continue;

        const uintptr_t texTag = reinterpret_cast<uintptr_t>(cmd->texture);
        const int32_t pageIndex = static_cast<int32_t>(texTag) - 1;
        if (pageIndex < 0 || pageIndex >= static_cast<int32_t>(handle->loader.pages.size()))
            continue;

        const uint32_t vOffset = static_cast<uint32_t>(handle->vertices.size());
        const uint32_t iOffset = static_cast<uint32_t>(handle->indices.size());
        const uint32_t vCount = static_cast<uint32_t>(cmd->numVertices);
        const uint32_t iCount = static_cast<uint32_t>(cmd->numIndices);

        handle->vertices.resize(vOffset + vCount);
        for (uint32_t i = 0; i < vCount; ++i) {
            DuxSpineVertex &v = handle->vertices[vOffset + i];
            v.x = cmd->positions[i * 2];
            v.y = cmd->positions[i * 2 + 1];
            v.z = 0.0f;
            v.u = cmd->uvs[i * 2];
            v.v = cmd->uvs[i * 2 + 1];
            unpackArgb(cmd->colors ? cmd->colors[i] : 0xffffffffU, v.r, v.g, v.b, v.a);
            unpackArgb(cmd->darkColors ? cmd->darkColors[i] : 0x00000000U, v.dr, v.dg, v.db, v.da);
            for (const ResolvedSlotBox &box : resolvedBoxes) {
                if (box.pageIndex == pageIndex &&
                    v.u >= box.uMin && v.u <= box.uMax &&
                    v.v >= box.vMin && v.v <= box.vMax) {
                    v.r *= box.r;
                    v.g *= box.g;
                    v.b *= box.b;
                    v.a *= box.a;
                    v.dr = box.glowR;
                    v.dg = box.glowG;
                    v.db = box.glowB;
                    break;
                }
            }
        }

        handle->indices.resize(iOffset + iCount);
        std::memcpy(handle->indices.data() + iOffset, cmd->indices, iCount * sizeof(uint16_t));

        handle->batches.push_back(DuxSpineBatch{
            vOffset,
            vCount,
            iOffset,
            iCount,
            pageIndex,
            mapBlendMode(cmd->blendMode),
        });
    }

    outFrame->vertices = handle->vertices.data();
    outFrame->vertexCount = static_cast<uint32_t>(handle->vertices.size());
    outFrame->indices = handle->indices.data();
    outFrame->indexCount = static_cast<uint32_t>(handle->indices.size());
    outFrame->batches = handle->batches.data();
    outFrame->batchCount = static_cast<uint32_t>(handle->batches.size());
    return 1;
}

int32_t apiBoneWorldPosition(const DuxSpineHandle *handle, const char *boneName,
                             float *outX, float *outY)
{
    if (!handle || !boneName || !boneName[0])
        return 0;
    spine::Bone *bone = handle->skeleton->findBone(boneName);
    if (!bone)
        return 0;
#if SPINE_RT_43
    if (outX) *outX = bone->getAppliedPose().getWorldX();
    if (outY) *outY = bone->getAppliedPose().getWorldY();
#else
    if (outX) *outX = bone->getWorldX();
    if (outY) *outY = bone->getWorldY();
#endif
    return 1;
}

int32_t apiSlotWorldCenter(const DuxSpineHandle *handle, const char *slotName,
                           float *outX, float *outY)
{
    if (!handle || !slotName || !slotName[0])
        return 0;
    spine::Slot *slot = handle->skeleton->findSlot(slotName);
    if (!slot)
        return 0;

#if SPINE_RT_43
    spine::Attachment *att = slot->getAppliedPose().getAttachment();
#else
    spine::Attachment *att = slot->getAttachment();
#endif
    if (!att) {
#if SPINE_RT_43
        if (outX) *outX = slot->getBone().getAppliedPose().getWorldX();
        if (outY) *outY = slot->getBone().getAppliedPose().getWorldY();
#else
        if (outX) *outX = slot->getBone().getWorldX();
        if (outY) *outY = slot->getBone().getWorldY();
#endif
        return 1;
    }

#if SPINE_RT_43
    spine::Array<float> worldVerts;
#else
    spine::Vector<float> worldVerts;
#endif
    if (att->getRTTI().isExactly(spine::RegionAttachment::rtti)) {
        auto *region = static_cast<spine::RegionAttachment *>(att);
        worldVerts.setSize(8, 0);
#if SPINE_RT_43
        region->computeWorldVertices(*slot, region->getOffsets(slot->getAppliedPose()), worldVerts, 0, 2);
#else
        region->computeWorldVertices(*slot, worldVerts, 0, 2);
#endif
    } else if (att->getRTTI().isExactly(spine::MeshAttachment::rtti)) {
        auto *mesh = static_cast<spine::MeshAttachment *>(att);
        worldVerts.setSize(mesh->getWorldVerticesLength(), 0);
#if SPINE_RT_43
        mesh->computeWorldVertices(*handle->skeleton, *slot, 0, mesh->getWorldVerticesLength(), worldVerts.buffer(), 0, 2);
#else
        mesh->computeWorldVertices(*slot, 0, mesh->getWorldVerticesLength(), worldVerts.buffer(), 0, 2);
#endif
    } else {
#if SPINE_RT_43
        if (outX) *outX = slot->getBone().getAppliedPose().getWorldX();
        if (outY) *outY = slot->getBone().getAppliedPose().getWorldY();
#else
        if (outX) *outX = slot->getBone().getWorldX();
        if (outY) *outY = slot->getBone().getWorldY();
#endif
        return 1;
    }

    const int n = static_cast<int>(worldVerts.size() / 2);
    if (n <= 0)
        return 0;
    double sx = 0.0, sy = 0.0;
    for (int i = 0; i < n; ++i) {
        sx += worldVerts[static_cast<size_t>(i * 2)];
        sy += worldVerts[static_cast<size_t>(i * 2 + 1)];
    }
    if (outX) *outX = static_cast<float>(sx / n);
    if (outY) *outY = static_cast<float>(sy / n);
    return 1;
}

const DuxSpineApi kApi = {
    sizeof(DuxSpineApi),
#if SPINE_RT_43
    4,
    3,
#else
    4,
    2,
#endif
    apiCreate,
    apiDestroy,
    apiPageCount,
    apiPageInfo,
    apiSkinCount,
    apiSkinName,
    apiAnimationCount,
    apiAnimationName,
    apiSetSkins,
    apiSetAnimation,
    apiResetPose,
    apiAdvance,
    apiRender,
    apiBoneWorldPosition,
    apiSlotWorldCenter,
    apiSetSlotTints,
};

} // namespace

extern "C" __attribute__((visibility("default"))) const DuxSpineApi *dux_spine_runtime_api_v1()
{
    return &kApi;
}
