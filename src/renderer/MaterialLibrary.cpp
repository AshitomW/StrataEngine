#include "renderer/MaterialLibrary.hpp"
#include "renderer/TextureLoader.hpp"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <iostream>
#include <vector>

MaterialLibrary::MaterialLibrary(rhi::RHIDevice& device, uint32_t resolution) {
    rhi::SamplerDesc sampDesc{};
    sampDesc.minFilter = rhi::Filter::Linear;
    sampDesc.magFilter = rhi::Filter::Linear;
    sampDesc.addressU = rhi::AddressMode::Repeat;
    sampDesc.addressV = rhi::AddressMode::Repeat;
    sampDesc.addressW = rhi::AddressMode::ClampToEdge;
    sampDesc.maxAnisotropy = 16.0f;
    m_materialSampler = device.createSampler(sampDesc);

    rhi::ComputePipelineDesc pipeDesc{};
    pipeDesc.computeShader = "material_bake.comp";
    pipeDesc.numStorageBuffers = 0;
    pipeDesc.numSampledTextures = 0;
    pipeDesc.numStorageTextures = 2;
    pipeDesc.pushConstantSize = sizeof(glm::ivec4);
    pipeDesc.localSizeX = 8;
    pipeDesc.localSizeY = 8;
    pipeDesc.localSizeZ = 1;
    m_bakePipeline = device.createComputePipeline(pipeDesc);

    rhi::ComputePipelineDesc mipDesc{};
    mipDesc.computeShader = "material_mipgen.comp";
    mipDesc.numStorageBuffers = 0;
    mipDesc.numSampledTextures = 2;
    mipDesc.numStorageTextures = 2;
    mipDesc.pushConstantSize = sizeof(glm::ivec4);
    mipDesc.localSizeX = 8;
    mipDesc.localSizeY = 8;
    mipDesc.localSizeZ = 1;
    m_mipgenPipeline = device.createComputePipeline(mipDesc);

    rebuild(device, resolution);
}

void MaterialLibrary::createTextures(rhi::RHIDevice& device, uint32_t resolution) {
    m_albedoHeightArray.reset();
    m_normalORMArray.reset();

    m_resolution = std::clamp(resolution, 256u, 2048u);
    m_mipLevels = static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(m_resolution)))) + 1u;

    rhi::TextureDesc desc{};
    desc.width = m_resolution;
    desc.height = m_resolution;
    desc.mipLevels = m_mipLevels;
    desc.arrayLayers = LAYER_COUNT;
    desc.format = rhi::Format::RGBA8_UNORM;
    desc.type = rhi::TextureType::Tex2DArray;
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage |
                 rhi::TextureUsage::TransferDst | rhi::TextureUsage::TransferSrc;

    m_albedoHeightArray = device.createTexture(desc);
    m_normalORMArray = device.createTexture(desc);
}

void MaterialLibrary::runToksvigMipgen(rhi::RHICommandList& cmd) {
    if (m_mipLevels <= 1) return;
    cmd.bindComputePipeline(*m_mipgenPipeline);
    for (uint32_t mip = 0; mip + 1 < m_mipLevels; ++mip) {
        uint32_t srcRes = std::max(1u, m_resolution >> mip);
        uint32_t dstRes = std::max(1u, m_resolution >> (mip + 1));
        uint32_t groups = std::max(1u, (dstRes + 7u) / 8u);
        cmd.bindTextureMip(0, *m_albedoHeightArray, *m_materialSampler, mip);
        cmd.bindTextureMip(1, *m_normalORMArray, *m_materialSampler, mip);
        cmd.bindStorageTextureMip(2, *m_albedoHeightArray, mip + 1);
        cmd.bindStorageTextureMip(3, *m_normalORMArray, mip + 1);
        glm::ivec4 pc(static_cast<int32_t>(dstRes), static_cast<int32_t>(dstRes), static_cast<int32_t>(LAYER_COUNT), static_cast<int32_t>(srcRes));
        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(glm::ivec4));
        cmd.dispatch(groups, groups, LAYER_COUNT);
        cmd.textureBarrier(*m_albedoHeightArray, rhi::TextureLayout::General, rhi::TextureLayout::General);
        cmd.textureBarrier(*m_normalORMArray, rhi::TextureLayout::General, rhi::TextureLayout::General);
    }
}

void MaterialLibrary::bakeProcedural(rhi::RHIDevice& device) {
    // Chunk into 4-layer batches to avoid macOS Metal / GPU watchdog timeouts at 2048x2048x16
    constexpr uint32_t BATCH_SIZE = 4u;
    for (uint32_t layerOffset = 0; layerOffset < LAYER_COUNT; layerOffset += BATCH_SIZE) {
        uint32_t batchLayers = std::min(BATCH_SIZE, LAYER_COUNT - layerOffset);
        device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
            if (layerOffset == 0) {
                cmd.textureBarrier(*m_albedoHeightArray, rhi::TextureLayout::Undefined, rhi::TextureLayout::General);
                cmd.textureBarrier(*m_normalORMArray, rhi::TextureLayout::Undefined, rhi::TextureLayout::General);
            }
            cmd.bindComputePipeline(*m_bakePipeline);
            cmd.bindStorageTextureMip(0, *m_albedoHeightArray, 0);
            cmd.bindStorageTextureMip(1, *m_normalORMArray, 0);
            glm::ivec4 pc(static_cast<int32_t>(layerOffset), static_cast<int32_t>(m_resolution), static_cast<int32_t>(m_resolution), static_cast<int32_t>(LAYER_COUNT));
            cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(glm::ivec4));
            cmd.dispatch(m_resolution / 8, m_resolution / 8, batchLayers);
        });
    }

    device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
        cmd.textureBarrier(*m_albedoHeightArray, rhi::TextureLayout::General, rhi::TextureLayout::General);
        cmd.textureBarrier(*m_normalORMArray, rhi::TextureLayout::General, rhi::TextureLayout::General);

        runToksvigMipgen(cmd);

        cmd.textureBarrier(*m_albedoHeightArray, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_normalORMArray, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    });
}

void MaterialLibrary::rebuild(rhi::RHIDevice& device, uint32_t resolution) {
    device.waitIdle();
    createTextures(device, resolution);
    bakeProcedural(device);
}

void MaterialLibrary::regenerateMipmaps(rhi::RHIDevice& device) {
    device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
        cmd.textureBarrier(*m_albedoHeightArray, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.textureBarrier(*m_normalORMArray, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        runToksvigMipgen(cmd);
        cmd.textureBarrier(*m_albedoHeightArray, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_normalORMArray, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    });
}

bool MaterialLibrary::loadLayerFromFolder(rhi::RHIDevice& device, uint32_t layerIndex, const std::filesystem::path& folder) {
    if (layerIndex >= LAYER_COUNT || !std::filesystem::exists(folder)) return false;

    auto findFirst = [&](std::initializer_list<const char*> stems) -> LoadedImage {
        static const char* exts[] = {".png", ".jpg", ".jpeg", ".tga", ".ppm", ".pgm"};
        for (const char* stem : stems) {
            for (const char* ext : exts) {
                std::filesystem::path p = folder / (std::string(stem) + ext);
                if (std::filesystem::exists(p)) {
                    LoadedImage img = TextureLoader::loadImage(p);
                    if (img.isValid()) return img;
                }
            }
        }
        return {};
    };

    LoadedImage albedoImg = findFirst({"albedo", "basecolor", "diffuse", "color"});
    if (!albedoImg.isValid()) return false;

    LoadedImage normalImg = findFirst({"normal", "norm", "nrm"});
    LoadedImage ormImg = findFirst({"orm", "arm"});
    LoadedImage roughImg = findFirst({"roughness", "rough"});
    LoadedImage aoImg = findFirst({"ao", "ambient_occlusion"});
    LoadedImage heightImg = findFirst({"height", "disp", "displacement"});

    std::vector<uint8_t> albedoBuf, normalBuf, ormBuf, roughBuf, aoBuf, heightBuf;
    TextureLoader::resizeNearestOrBilinearRGBA8(albedoImg, m_resolution, m_resolution, albedoBuf);
    if (normalImg.isValid()) TextureLoader::resizeNearestOrBilinearRGBA8(normalImg, m_resolution, m_resolution, normalBuf);
    if (ormImg.isValid()) TextureLoader::resizeNearestOrBilinearRGBA8(ormImg, m_resolution, m_resolution, ormBuf);
    if (roughImg.isValid()) TextureLoader::resizeNearestOrBilinearRGBA8(roughImg, m_resolution, m_resolution, roughBuf);
    if (aoImg.isValid()) TextureLoader::resizeNearestOrBilinearRGBA8(aoImg, m_resolution, m_resolution, aoBuf);
    if (heightImg.isValid()) TextureLoader::resizeNearestOrBilinearRGBA8(heightImg, m_resolution, m_resolution, heightBuf);

    size_t pxCount = static_cast<size_t>(m_resolution) * m_resolution;
    std::vector<uint8_t> packedAlbedoH(pxCount * 4u);
    std::vector<uint8_t> packedNormalORM(pxCount * 4u);

    for (size_t i = 0; i < pxCount; ++i) {
        size_t idx = i * 4u;
        packedAlbedoH[idx + 0] = albedoBuf[idx + 0];
        packedAlbedoH[idx + 1] = albedoBuf[idx + 1];
        packedAlbedoH[idx + 2] = albedoBuf[idx + 2];
        packedAlbedoH[idx + 3] = !heightBuf.empty() ? heightBuf[idx + 0] : 128;

        packedNormalORM[idx + 0] = !normalBuf.empty() ? normalBuf[idx + 0] : 128;
        packedNormalORM[idx + 1] = !normalBuf.empty() ? normalBuf[idx + 1] : 128;
        uint8_t rVal = !ormBuf.empty() ? ormBuf[idx + 1] : (!roughBuf.empty() ? roughBuf[idx + 0] : 200);
        uint8_t aoVal = !ormBuf.empty() ? ormBuf[idx + 0] : (!aoBuf.empty() ? aoBuf[idx + 0] : 255);
        packedNormalORM[idx + 2] = rVal;
        packedNormalORM[idx + 3] = aoVal;
    }

    device.uploadTexture(*m_albedoHeightArray, packedAlbedoH.data(), packedAlbedoH.size(), 0, layerIndex);
    device.uploadTexture(*m_normalORMArray, packedNormalORM.data(), packedNormalORM.size(), 0, layerIndex);
    regenerateMipmaps(device);

    std::cout << "[Materials] Loaded external PBR layer " << layerIndex << " from " << folder << std::endl;
    return true;
}
