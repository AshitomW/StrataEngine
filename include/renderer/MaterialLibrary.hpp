#pragma once

#include "rhi/RHIDevice.hpp"
#include <filesystem>
#include <memory>

class MaterialLibrary {
public:
    static constexpr uint32_t DEFAULT_TEXTURE_RES = 1024;
    static constexpr uint32_t LAYER_COUNT = 16;

    explicit MaterialLibrary(rhi::RHIDevice& device, uint32_t resolution = DEFAULT_TEXTURE_RES);
    ~MaterialLibrary() = default;

    MaterialLibrary(const MaterialLibrary&) = delete;
    MaterialLibrary& operator=(const MaterialLibrary&) = delete;

    void rebuild(rhi::RHIDevice& device, uint32_t resolution);
    bool loadLayerFromFolder(rhi::RHIDevice& device, uint32_t layerIndex, const std::filesystem::path& folder);
    void regenerateMipmaps(rhi::RHIDevice& device);

    uint32_t getResolution() const { return m_resolution; }
    uint32_t getMipLevels() const { return m_mipLevels; }
    const rhi::RHITexture& getAlbedoHeightArray() const { return *m_albedoHeightArray; }
    const rhi::RHITexture& getNormalORMArray() const { return *m_normalORMArray; }
    const rhi::RHISampler& getMaterialSampler() const { return *m_materialSampler; }

private:
    void createTextures(rhi::RHIDevice& device, uint32_t resolution);
    void bakeProcedural(rhi::RHIDevice& device);
    void runToksvigMipgen(rhi::RHICommandList& cmd);

private:
    uint32_t m_resolution = DEFAULT_TEXTURE_RES;
    uint32_t m_mipLevels = 1;
    std::unique_ptr<rhi::RHITexture> m_albedoHeightArray;
    std::unique_ptr<rhi::RHITexture> m_normalORMArray;
    std::unique_ptr<rhi::RHISampler> m_materialSampler;
    std::unique_ptr<rhi::RHIPipeline> m_bakePipeline;
    std::unique_ptr<rhi::RHIPipeline> m_mipgenPipeline;
};
