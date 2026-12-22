#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
    #define STRATA_EXPORT __declspec(dllexport)
#else
    #define STRATA_EXPORT __attribute__((visibility("default")))
#endif

#define STRATA_PLUGIN_API_VERSION 1

typedef enum StrataPluginCapFlags {
    STRATA_CAP_NONE        = 0,
    STRATA_CAP_RENDER_PASS = 1u << 0,
    STRATA_CAP_TERRAIN_GEN = 1u << 1,
    STRATA_CAP_UPSCALER    = 1u << 2,
    STRATA_CAP_FRAME_GEN   = 1u << 3,
    STRATA_CAP_IMGUI_PANEL = 1u << 4
} StrataPluginCapFlags;

typedef enum StrataHookPoint {
    STRATA_HOOK_PRE_COMPUTE = 0,
    STRATA_HOOK_POST_OPAQUE = 1,
    STRATA_HOOK_POST_WATER = 2,
    STRATA_HOOK_PRE_POSTPROCESS = 3,
    STRATA_HOOK_POST_TONEMAP = 4,
    STRATA_HOOK_OVERLAY_UI = 5
} StrataHookPoint;

typedef struct StrataFrameInfo {
    uint32_t frameIndex;
    uint32_t width;
    uint32_t height;
    float deltaTime;
    float elapsedTime;
    float cameraPos[3];
    float viewProj[16];
    float prevViewProj[16];
    void* cmdList;       // rhi::RHICommandList*
    void* hdrColor;      // rhi::RHITexture*
    void* sceneDepth;    // rhi::RHITexture*
    void* motionVectors; // rhi::RHITexture* (optional)
    void* sceneLDR;      // rhi::RHITexture* (optional)
} StrataFrameInfo;

typedef struct StrataPluginDesc {
    uint32_t apiVersion;
    const char* id;
    const char* name;
    const char* version;
    uint32_t capabilities;
} StrataPluginDesc;

typedef void (*StrataRenderCallback)(const StrataFrameInfo* frame, void* userData);
typedef void (*StrataImGuiCallback)(void* imguiContext, void* userData);

typedef struct StrataUpscalerVTable {
    const char* name;
    bool (*isSupported)(void* userData);
    void (*resize)(uint32_t renderW, uint32_t renderH, uint32_t outputW, uint32_t outputH, void* userData);
    void (*execute)(
        void* cmdList,
        void* colorIn,
        void* depthIn,
        void* motionIn,
        void* reactiveIn,
        void* colorOut,
        float jitterX,
        float jitterY,
        bool resetHistory,
        void* userData
    );
} StrataUpscalerVTable;

typedef struct StrataFrameGenVTable {
    const char* name;
    bool (*isSupported)(void* userData);
    void (*resize)(uint32_t width, uint32_t height, void* userData);
    bool (*generateInterpolatedFrame)(
        void* cmdList,
        void* prevLDR,
        void* currLDR,
        void* prevDepth,
        void* currDepth,
        void* motionVectors,
        void* reactiveMask,
        void* outInterpolatedLDR,
        bool sceneCut,
        void* userData
    );
} StrataFrameGenVTable;

typedef struct StrataHostAPI {
    void* rhiDevice; // rhi::RHIDevice*
    const char* (*getBackendName)(void* rhiDevice);
    void (*registerRenderHook)(StrataHookPoint point, StrataRenderCallback cb, void* userData);
    void (*registerUpscaler)(const StrataUpscalerVTable* vtable, void* userData);
    void (*registerFrameGen)(const StrataFrameGenVTable* vtable, void* userData);
    void (*registerImGuiPanel)(const char* title, StrataImGuiCallback cb, void* userData);
    void (*logMessage)(int level, const char* msg);
} StrataHostAPI;

typedef bool (*StrataPluginInitFn)(const StrataHostAPI* host, StrataPluginDesc* outDesc);
typedef void (*StrataPluginShutdownFn)(void);

#ifdef __cplusplus
}
#endif

