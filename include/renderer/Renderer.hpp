#pragma once

#include "rhi/RHIDevice.hpp"
#include "core/Frustum.hpp"
#include "renderer/AtmosphereRenderer.hpp"
#include "renderer/FoliageRenderer.hpp"
#include "renderer/StructureRenderer.hpp"
#include "renderer/GTAORenderer.hpp"
#include "renderer/MaterialLibrary.hpp"
#include "renderer/PrecipitationRenderer.hpp"
#include "renderer/RayTracingManager.hpp"
#include "renderer/FrameGenSystem.hpp"
#include "renderer/ShadowRenderer.hpp"
#include "renderer/SkyRenderer.hpp"
#include "renderer/VolumetricRenderer.hpp"
#include "renderer/WaterRenderer.hpp"
#include "renderer/WeatherSystem.hpp"
#include "renderer/FrameContext.hpp"
#include "renderer/Atmosphere.hpp"
#include "camera/Camera.hpp"
#include "terrain/ChunkManager.hpp"
#include "terrain/TerrainTypes.hpp"
#include "plugin/ContentPackManager.hpp"
#include "plugin/PluginManager.hpp"
#include <array>
#include <memory>
#include <string>

struct HUDInfo {
    float fps = 0.0f;
    size_t activeChunks = 0;
    bool showHUD = true;
    bool mouseCaptured = true;
    bool snapRequested = false;
    PlayerState playerState{};
    std::string presetName = "Mountains";
};

struct FoliageKey {
    uint32_t seed = 0;
    int centerChunkX = -9999;
    int centerChunkZ = -9999;
    int radius = -1;
    bool showFoliage = true;
    bool showStructures = true;
    uint32_t presetType = 9999;
    float waterHeight = -9999.0f;
    float foliageDensity = -1.0f;
    float structureDensity = -1.0f;
    uint32_t structureCategoryMask = 0;
    float amplitude = -1.0f;
    float frequency = -1.0f;
    float warpStrength = -1.0f;
    float mountainPower = -1.0f;

    bool operator==(const FoliageKey& o) const {
        return seed == o.seed &&
            centerChunkX == o.centerChunkX &&
            centerChunkZ == o.centerChunkZ &&
            radius == o.radius &&
            showFoliage == o.showFoliage &&
            showStructures == o.showStructures &&
            presetType == o.presetType &&
            waterHeight == o.waterHeight &&
            foliageDensity == o.foliageDensity &&
            structureDensity == o.structureDensity &&
            structureCategoryMask == o.structureCategoryMask &&
            amplitude == o.amplitude &&
            frequency == o.frequency &&
            warpStrength == o.warpStrength &&
            mountainPower == o.mountainPower;
    }
};

class Renderer {
public:
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
    static constexpr uint32_t BLOOM_MIP_COUNT = 5;

    Renderer(rhi::RHIDevice& device, GLFWwindow* window, const std::string& extraPluginDir = "");
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool renderFrame(
        GLFWwindow* window,
        const Camera& camera,
        ChunkManager& chunkManager,
        TerrainConfig& config,
        HUDInfo& hudInfo,
        float time
    );

    float getAspectRatio() const;
    void setSmokeTestMode(bool smoke) { m_isSmokeTest = smoke; }
    void requestMaterialRebuild(uint32_t resolution) { m_pendingMaterialRes = resolution; }

    PluginManager& getPluginManager() { return *m_pluginManager; }
    ContentPackManager& getContentPackManager() { return *m_contentPackManager; }
    const StructureRenderer* getStructureRenderer() const { return m_structureRenderer.get(); }
    const FoliageRenderer* getFoliageRenderer() const { return m_foliageRenderer.get(); }

private:
    void createUBOBuffers();
    void createPipelines();
    void createScreenResources(uint32_t width, uint32_t height);
    void updateUBO(uint32_t frameIndex, const Camera& camera, const TerrainConfig& config, float time);
    void runBloomPasses(rhi::RHICommandList& cmd, const rhi::RHITexture& srcHDR, const TerrainConfig& config);
    void drawImGui(const Camera& camera, ChunkManager& chunkManager, TerrainConfig& config, HUDInfo& hudInfo);

private:
    rhi::RHIDevice& m_device;

    std::unique_ptr<AtmosphereRenderer> m_atmosphereRenderer;
    std::unique_ptr<ShadowRenderer> m_shadowRenderer;
    std::unique_ptr<MaterialLibrary> m_materialLibrary;
    std::unique_ptr<GTAORenderer> m_gtaoRenderer;
    std::unique_ptr<FoliageRenderer> m_foliageRenderer;
    std::unique_ptr<StructureRenderer> m_structureRenderer;
    std::unique_ptr<PrecipitationRenderer> m_precipitationRenderer;
    std::unique_ptr<WeatherSystem> m_weatherSystem;
    std::unique_ptr<SkyRenderer> m_skyRenderer;
    std::unique_ptr<VolumetricRenderer> m_volumetricRenderer;
    std::unique_ptr<WaterRenderer> m_waterRenderer;
    std::unique_ptr<RayTracingManager> m_rayTracingManager;
    std::unique_ptr<FrameGenSystem> m_frameGenSystem;
    std::unique_ptr<PluginManager> m_pluginManager;
    std::unique_ptr<ContentPackManager> m_contentPackManager;
    GlobalUBO m_currentUBO{};

    std::array<std::unique_ptr<rhi::RHIBuffer>, MAX_FRAMES_IN_FLIGHT> m_uboBuffers;
    std::unique_ptr<rhi::RHIPipeline> m_solidPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_wireframePipeline;

    uint32_t m_screenWidth = 0;
    uint32_t m_screenHeight = 0;
    std::unique_ptr<rhi::RHITexture> m_hdrColor;
    std::unique_ptr<rhi::RHITexture> m_motionVectors;
    std::unique_ptr<rhi::RHITexture> m_reactiveMask;
    std::array<std::unique_ptr<rhi::RHITexture>, 2> m_taaHistory;
    std::array<std::unique_ptr<rhi::RHITexture>, 2> m_sceneLDR;
    std::unique_ptr<rhi::RHITexture> m_sceneDepth;
    std::unique_ptr<rhi::RHITexture> m_prevSceneDepth;
    std::unique_ptr<rhi::RHITexture> m_opaqueColorCopy;
    std::unique_ptr<rhi::RHITexture> m_opaqueDepthCopy;
    std::unique_ptr<rhi::RHITexture> m_blackFallbackTex;
    std::unique_ptr<rhi::RHITexture> m_whiteFallbackTex;
    std::array<std::unique_ptr<rhi::RHITexture>, BLOOM_MIP_COUNT> m_bloomDownMips;
    std::array<std::unique_ptr<rhi::RHITexture>, BLOOM_MIP_COUNT - 1> m_bloomUpMips;
    std::unique_ptr<rhi::RHISampler> m_linearSampler;
    std::unique_ptr<rhi::RHISampler> m_pointSampler;

    std::unique_ptr<rhi::RHIPipeline> m_taaPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_bloomDownPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_bloomUpPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_postProcessPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_presentBlitPipeline;

    FoliageKey m_lastFoliageKey;
    float m_lastTime = 0.0f;
    float m_lastDeltaTime = 0.016f;
    uint32_t m_temporalParity = 0;
    uint32_t m_frameNumber = 0;
    bool m_hasTemporalHistory = false;
    bool m_sceneCut = true;
    bool m_isSmokeTest = false;
    uint32_t m_pendingMaterialRes = 0;
    glm::mat4 m_prevViewProj{1.0f};
    glm::mat4 m_prevUnjitteredViewProj{1.0f};
    glm::vec2 m_prevJitter{0.0f};
    glm::vec3 m_prevCamPos{0.0f};
    uint32_t m_prevPresetType = 0;
    uint32_t m_prevSeed = 0;
};
