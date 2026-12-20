#pragma once

#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

enum DuxSpineBlendMode : int32_t {
    DUX_SPINE_BLEND_NORMAL = 0,
    DUX_SPINE_BLEND_ADDITIVE = 1,
    DUX_SPINE_BLEND_MULTIPLY = 2,
    DUX_SPINE_BLEND_SCREEN = 3
};

struct DuxSpineVertex {
    float x;
    float y;
    float z;
    float u;
    float v;
    float r;
    float g;
    float b;
    float a;
    float dr;
    float dg;
    float db;
    float da;
};

struct DuxSpineBatch {
    uint32_t vertexOffset;
    uint32_t vertexCount;
    uint32_t indexOffset;
    uint32_t indexCount;
    int32_t pageIndex;
    int32_t blendMode;
};

struct DuxSpineFrame {
    const DuxSpineVertex *vertices;
    uint32_t vertexCount;
    const uint16_t *indices;
    uint32_t indexCount;
    const DuxSpineBatch *batches;
    uint32_t batchCount;
};

struct DuxSpinePageInfo {
    const char *path;
    int32_t width;
    int32_t height;
    int32_t pma;
    int32_t mipmap;
};

struct DuxSpineSlotTint {
    const char *slotName;
    float r;
    float g;
    float b;
    float a;
    float glowR;
    float glowG;
    float glowB;
};

struct DuxSpineHandle;

struct DuxSpineApi {
    uint32_t structSize;
    int32_t runtimeMajor;
    int32_t runtimeMinor;

    DuxSpineHandle *(*create)(const char *jsonBytes, uint32_t jsonLen,
                              const char *atlasPath,
                              char *errBuf, uint32_t errBufLen);
    void (*destroy)(DuxSpineHandle *handle);

    int32_t (*pageCount)(const DuxSpineHandle *handle);
    int32_t (*pageInfo)(const DuxSpineHandle *handle, int32_t index, DuxSpinePageInfo *outInfo);

    int32_t (*skinCount)(const DuxSpineHandle *handle);
    const char *(*skinName)(const DuxSpineHandle *handle, int32_t index);
    int32_t (*animationCount)(const DuxSpineHandle *handle);
    const char *(*animationName)(const DuxSpineHandle *handle, int32_t index, float *outDuration);

    int32_t (*setSkins)(DuxSpineHandle *handle, const char **skinNames, int32_t count,
                        char *errBuf, uint32_t errBufLen);
    int32_t (*setAnimation)(DuxSpineHandle *handle, int32_t trackIndex,
                            const char *animName, int32_t loop,
                            char *errBuf, uint32_t errBufLen);
    void (*resetPose)(DuxSpineHandle *handle);
    void (*advance)(DuxSpineHandle *handle, float deltaSeconds);
    int32_t (*render)(DuxSpineHandle *handle, DuxSpineFrame *outFrame);

    int32_t (*boneWorldPosition)(const DuxSpineHandle *handle, const char *boneName,
                                 float *outX, float *outY);
    int32_t (*slotWorldCenter)(const DuxSpineHandle *handle, const char *slotName,
                               float *outX, float *outY);
    void (*setSlotTints)(DuxSpineHandle *handle, const DuxSpineSlotTint *tints, int32_t count);
};

using DuxSpineGetApiFn = const DuxSpineApi *(*)();

#ifdef __cplusplus
}
#endif
