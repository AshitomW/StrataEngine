#pragma once

#include "rhi/RHIDevice.hpp"
#include "terrain/ChunkManager.hpp"
#include "terrain/TerrainTypes.hpp"
#include "renderer/FoliageRenderer.hpp"
#include "renderer/StructureRenderer.hpp"
#include <array>
#include <memory>
#include <vector>

struct RTParamsData {
    glm::mat4 invViewProj;
    glm::vec4 cameraPos; // xyz, w: waterHeight
    glm::vec4 sunDir;    // xyz, w: frameIndex
    glm::vec4 sunColor;  // rgb, w: sunIntensity
    glm::vec4 params0;   // x: rtShadowsOn, y: rtWaterOn, z: rtGIOn, w: giIntensity
};

class RayTracingManager {
public:
    static constexpr uint32_t MAX_TLAS_INSTANCES = 2560;

    RayTracingManager(rhi::RHIDevice& device, uint32_t width, uint32_t height, FoliageRenderer& foliage, const StructureRenderer* structures = nullptr);
    ~RayTracingManager() = default;

    RayTracingManager(const RayTracingManager&) = delete;
    RayTracingManager& operator=(const RayTracingManager&) = delete;

    void resize(uint32_t width, uint32_t height);

    void updateAccelerationStructures(
        rhi::RHICommandList& cmd,
        ChunkManager& chunkManager,
        const FoliageRenderer& foliage,
        const glm::vec3& cameraPos,
        const StructureRenderer* structures = nullptr
    );

    void dispatchWaterReflection(
        rhi::RHICommandList& cmd,
        const rhi::RHITexture& opaqueDepth,
        const rhi::RHITexture& skyViewLUT,
        const GlobalUBO& ubo,
        const TerrainConfig& config,
        uint32_t frameIndex
    );

    void dispatchShadowsAndGI(
        rhi::RHICommandList& cmd,
        const rhi::RHITexture& sceneDepth,
        const rhi::RHITexture& skyViewLUT,
        const GlobalUBO& ubo,
        const TerrainConfig& config,
        uint32_t frameIndex
    );

    bool isSupported() const { return m_supported; }
    const rhi::RHITexture* getShadowTexture() const { return m_rtShadowDenoised.get(); }
    const rhi::RHITexture* getWaterReflTexture() const { return m_rtWaterRefl.get(); }
    const rhi::RHITexture* getGITexture() const { return m_rtGIDenoised.get(); }
    const rhi::RHISampler& getLinearSampler() const { return *m_linearSampler; }

private:
    void createScreenImages();
    void updateParams(const GlobalUBO& ubo, const TerrainConfig& config, uint32_t frameIndex);

private:
    rhi::RHIDevice& m_device;
    bool m_supported = false;
    uint32_t m_halfW = 1;
    uint32_t m_halfH = 1;
    uint32_t m_quarterW = 1;
    uint32_t m_quarterH = 1;
    bool m_hasValidTLAS = false;

    std::unique_ptr<rhi::RHIBuffer> m_paramsBuffer;
    std::unique_ptr<rhi::RHISampler> m_pointSampler;
    std::unique_ptr<rhi::RHISampler> m_linearSampler;

    std::vector<std::unique_ptr<rhi::RHIBottomLevelAS>> m_foliageBLASes;
    std::vector<std::unique_ptr<rhi::RHIBottomLevelAS>> m_structureBLASes;
    std::unique_ptr<rhi::RHITopLevelAS> m_tlas;

    std::unique_ptr<rhi::RHIPipeline> m_rtShadowsPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_rtWaterReflPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_rtGIPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_denoisePipeline;

    std::unique_ptr<rhi::RHITexture> m_rtShadowRaw;
    std::unique_ptr<rhi::RHITexture> m_rtShadowDenoised;
    std::unique_ptr<rhi::RHITexture> m_rtWaterRefl;
    std::unique_ptr<rhi::RHITexture> m_rtGIRaw;
    std::unique_ptr<rhi::RHITexture> m_rtGIDenoised;
};

