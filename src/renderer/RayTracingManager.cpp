#include "renderer/RayTracingManager.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>

RayTracingManager::RayTracingManager(rhi::RHIDevice& device, uint32_t width, uint32_t height, FoliageRenderer& foliage, const StructureRenderer* structures)
    : m_device(device), m_supported(device.supportsHardwareRayTracing()) {
    rhi::SamplerDesc pDesc{};
    pDesc.minFilter = rhi::Filter::Nearest;
    pDesc.magFilter = rhi::Filter::Nearest;
    pDesc.addressU = rhi::AddressMode::ClampToEdge;
    pDesc.addressV = rhi::AddressMode::ClampToEdge;
    pDesc.addressW = rhi::AddressMode::ClampToEdge;
    m_pointSampler = device.createSampler(pDesc);

    rhi::SamplerDesc lDesc{};
    lDesc.minFilter = rhi::Filter::Linear;
    lDesc.magFilter = rhi::Filter::Linear;
    lDesc.addressU = rhi::AddressMode::ClampToEdge;
    lDesc.addressV = rhi::AddressMode::ClampToEdge;
    lDesc.addressW = rhi::AddressMode::ClampToEdge;
    m_linearSampler = device.createSampler(lDesc);

    m_halfW = std::max(1u, width / 2u);
    m_halfH = std::max(1u, height / 2u);
    m_quarterW = std::max(1u, width / 4u);
    m_quarterH = std::max(1u, height / 4u);

    if (!m_supported) {
        return;
    }

    m_paramsBuffer = device.createBuffer(
        sizeof(RTParamsData),
        rhi::BufferUsage::Storage | rhi::BufferUsage::TransferDst,
        rhi::MemoryUsage::CpuToGpu
    );

    m_tlas = device.createTLAS(MAX_TLAS_INSTANCES);

    // Build static BLASes for all 8 foliage models
    const auto& meshes = foliage.getModelMeshes();
    std::vector<rhi::BLASDesc> foliageDescs;
    m_foliageBLASes.resize(meshes.size());
    foliageDescs.resize(meshes.size());
    for (size_t i = 0; i < meshes.size(); ++i) {
        rhi::BLASDesc bd{};
        bd.vertexBuffer = &foliage.getVertexBuffer();
        bd.vertexCount = foliage.getVertexCount();
        bd.vertexStride = sizeof(FoliageVertex);
        bd.vertexOffset = 0;
        bd.indexBuffer = &foliage.getIndexBuffer();
        bd.indexCount = meshes[i].indexCount;
        bd.firstIndex = meshes[i].firstIndex;
        bd.allowUpdate = false;
        foliageDescs[i] = bd;
        m_foliageBLASes[i] = device.createBLAS(bd);
    }

    device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
        for (size_t i = 0; i < meshes.size(); ++i) {
            if (m_foliageBLASes[i]) {
                cmd.buildBLAS(*m_foliageBLASes[i], foliageDescs[i]);
            }
        }
    });

    if (structures) {
        const auto& sMeshes = structures->getModelMeshes();
        std::vector<rhi::BLASDesc> sDescs(sMeshes.size());
        m_structureBLASes.resize(sMeshes.size());
        for (size_t i = 0; i < sMeshes.size(); ++i) {
            rhi::BLASDesc bd{};
            bd.vertexBuffer = &structures->getVertexBuffer();
            bd.vertexCount = structures->getVertexCount();
            bd.vertexStride = sizeof(StructureVertex);
            bd.vertexOffset = 0;
            bd.indexBuffer = &structures->getIndexBuffer();
            bd.indexCount = sMeshes[i].indexCount;
            bd.firstIndex = sMeshes[i].firstIndex;
            bd.allowUpdate = false;
            sDescs[i] = bd;
            m_structureBLASes[i] = device.createBLAS(bd);
        }
        device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
            for (size_t i = 0; i < sMeshes.size(); ++i) {
                if (m_structureBLASes[i]) {
                    cmd.buildBLAS(*m_structureBLASes[i], sDescs[i]);
                }
            }
        });
    }

    rhi::ComputePipelineDesc shDesc{};
    shDesc.computeShader = "rt_shadows.comp";
    shDesc.numStorageBuffers = 1;
    shDesc.numSampledTextures = 1;
    shDesc.numStorageTextures = 1;
    shDesc.usesAccelerationStructure = true;
    shDesc.localSizeX = 8;
    shDesc.localSizeY = 8;
    m_rtShadowsPipeline = device.createComputePipeline(shDesc);

    rhi::ComputePipelineDesc wrDesc{};
    wrDesc.computeShader = "rt_water_refl.comp";
    wrDesc.numStorageBuffers = 1;
    wrDesc.numSampledTextures = 2;
    wrDesc.numStorageTextures = 1;
    wrDesc.usesAccelerationStructure = true;
    wrDesc.localSizeX = 8;
    wrDesc.localSizeY = 8;
    m_rtWaterReflPipeline = device.createComputePipeline(wrDesc);

    rhi::ComputePipelineDesc giDesc{};
    giDesc.computeShader = "rt_gi.comp";
    giDesc.numStorageBuffers = 1;
    giDesc.numSampledTextures = 2;
    giDesc.numStorageTextures = 1;
    giDesc.usesAccelerationStructure = true;
    giDesc.localSizeX = 8;
    giDesc.localSizeY = 8;
    m_rtGIPipeline = device.createComputePipeline(giDesc);

    rhi::ComputePipelineDesc dnDesc{};
    dnDesc.computeShader = "rt_denoise.comp";
    dnDesc.numStorageBuffers = 0;
    dnDesc.numSampledTextures = 2;
    dnDesc.numStorageTextures = 1;
    dnDesc.pushConstantSize = sizeof(glm::vec4);
    dnDesc.localSizeX = 8;
    dnDesc.localSizeY = 8;
    m_denoisePipeline = device.createComputePipeline(dnDesc);

    createScreenImages();
    std::cout << "[RayTracing] Initialized hardware ray tracing (foliage BLASes=" << m_foliageBLASes.size() << ")" << std::endl;
}

void RayTracingManager::createScreenImages() {
    if (!m_supported) return;
    rhi::TextureDesc halfDesc{};
    halfDesc.width = m_halfW;
    halfDesc.height = m_halfH;
    halfDesc.format = rhi::Format::RGBA16F;
    halfDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;

    m_rtShadowRaw = m_device.createTexture(halfDesc);
    m_rtShadowDenoised = m_device.createTexture(halfDesc);
    m_rtWaterRefl = m_device.createTexture(halfDesc);

    rhi::TextureDesc qDesc = halfDesc;
    qDesc.width = m_quarterW;
    qDesc.height = m_quarterH;
    m_rtGIRaw = m_device.createTexture(qDesc);
    m_rtGIDenoised = m_device.createTexture(qDesc);

    m_device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
        cmd.textureBarrier(*m_rtShadowRaw, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_rtShadowDenoised, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_rtWaterRefl, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_rtGIRaw, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_rtGIDenoised, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
    });
}

void RayTracingManager::resize(uint32_t width, uint32_t height) {
    if (!m_supported) return;
    uint32_t hw = std::max(1u, width / 2u);
    uint32_t hh = std::max(1u, height / 2u);
    if (hw == m_halfW && hh == m_halfH && m_rtShadowDenoised) return;

    m_halfW = hw;
    m_halfH = hh;
    m_quarterW = std::max(1u, width / 4u);
    m_quarterH = std::max(1u, height / 4u);
    createScreenImages();
}

void RayTracingManager::updateAccelerationStructures(
    rhi::RHICommandList& cmd,
    ChunkManager& chunkManager,
    const FoliageRenderer& foliage,
    const glm::vec3& cameraPos,
    const StructureRenderer* structures
) {
    if (!m_supported || !m_tlas) return;

    const rhi::RHIBuffer& idxBuf = chunkManager.getLODIndexBuffer(0);
    uint32_t idxCount = chunkManager.getLODIndexCount(0);
    uint32_t vtxCount = CHUNK_GRID_RES * CHUNK_GRID_RES;

    std::vector<rhi::TLASInstance> instances;
    instances.reserve(512);

    for (auto& chunk : chunkManager.getChunks()) {
        if (chunk.needsRegeneration()) continue;
        const rhi::RHIBuffer* rtVerts = chunk.getRTVertexBuffer();
        if (!rtVerts) continue;

        rhi::BLASDesc bd{};
        bd.vertexBuffer = rtVerts;
        bd.vertexCount = vtxCount;
        bd.vertexStride = sizeof(glm::vec4);
        bd.indexBuffer = &idxBuf;
        bd.indexCount = idxCount;
        bd.allowUpdate = true;

        if (!chunk.getBLAS()) {
            chunk.setBLAS(m_device.createBLAS(bd));
        }
        if (chunk.isRTDirty() && chunk.getBLAS()) {
            cmd.buildBLAS(*chunk.getBLAS(), bd);
            chunk.setRTBuilt();
        }
        if (chunk.getBLAS() && instances.size() < MAX_TLAS_INSTANCES) {
            rhi::TLASInstance inst{};
            inst.blas = chunk.getBLAS();
            inst.customIndex = 0;
            inst.mask = 0xFF;
            instances.push_back(inst);
        }
    }

    // Add nearby foliage instances within 180 m
    const auto& byType = foliage.getInstancesByType();
    for (size_t type = 0; type < byType.size() && type < m_foliageBLASes.size(); ++type) {
        if (!m_foliageBLASes[type]) continue;
        for (const auto& fi : byType[type]) {
            if (instances.size() >= MAX_TLAS_INSTANCES) break;
            float dx = fi.posScale.x - cameraPos.x;
            float dz = fi.posScale.z - cameraPos.z;
            if (dx * dx + dz * dz > 180.0f * 180.0f) continue;

            float s = fi.posScale.w;
            float rot = fi.params.x;
            float c = std::cos(rot) * s;
            float sn = std::sin(rot) * s;

            rhi::TLASInstance inst{};
            inst.blas = m_foliageBLASes[type].get();
            inst.transform3x4[0] = c;    inst.transform3x4[1] = 0.0f; inst.transform3x4[2] = -sn; inst.transform3x4[3] = fi.posScale.x;
            inst.transform3x4[4] = 0.0f; inst.transform3x4[5] = s;    inst.transform3x4[6] = 0.0f; inst.transform3x4[7] = fi.posScale.y;
            inst.transform3x4[8] = sn;   inst.transform3x4[9] = 0.0f; inst.transform3x4[10] = c;   inst.transform3x4[11] = fi.posScale.z;
            inst.customIndex = static_cast<uint32_t>(type + 1);
            inst.mask = 0xFF;
            instances.push_back(inst);
        }
    }

    if (structures && !m_structureBLASes.empty()) {
        const auto& sByType = structures->getInstancesByType();
        for (size_t type = 0; type < sByType.size() && type < m_structureBLASes.size(); ++type) {
            if (!m_structureBLASes[type]) continue;
            for (const auto& si : sByType[type]) {
                if (instances.size() >= MAX_TLAS_INSTANCES) break;
                float dx = si.posScale.x - cameraPos.x;
                float dz = si.posScale.z - cameraPos.z;
                if (dx * dx + dz * dz > 220.0f * 220.0f) continue;

                float s = si.posScale.w;
                float rot = si.params.x;
                float c = std::cos(rot) * s;
                float sn = std::sin(rot) * s;

                rhi::TLASInstance inst{};
                inst.blas = m_structureBLASes[type].get();
                inst.transform3x4[0] = c;    inst.transform3x4[1] = 0.0f; inst.transform3x4[2] = -sn; inst.transform3x4[3] = si.posScale.x;
                inst.transform3x4[4] = 0.0f; inst.transform3x4[5] = s;    inst.transform3x4[6] = 0.0f; inst.transform3x4[7] = si.posScale.y;
                inst.transform3x4[8] = sn;   inst.transform3x4[9] = 0.0f; inst.transform3x4[10] = c;   inst.transform3x4[11] = si.posScale.z;
                inst.customIndex = static_cast<uint32_t>(type + 32);
                inst.mask = 0xFF;
                instances.push_back(inst);
            }
        }
    }

    m_hasValidTLAS = !instances.empty();
    if (m_hasValidTLAS) {
        cmd.buildTLAS(*m_tlas, instances);
    }
}

void RayTracingManager::updateParams(const GlobalUBO& ubo, const TerrainConfig& config, uint32_t frameIndex) {
    RTParamsData data{};
    data.invViewProj = ubo.invViewProj;
    data.cameraPos = glm::vec4(glm::vec3(ubo.cameraPos), config.waterHeight);
    data.sunDir = glm::vec4(glm::vec3(ubo.sunDir), static_cast<float>(frameIndex % 64u));
    data.sunColor = glm::vec4(glm::vec3(ubo.sunColor), ubo.atmosphereParams.z);
    data.params0 = glm::vec4(
        (m_hasValidTLAS && config.rtShadowsEnabled) ? 1.0f : 0.0f,
        (m_hasValidTLAS && config.rtWaterReflectionsEnabled) ? 1.0f : 0.0f,
        (m_hasValidTLAS && config.rtGIEnabled) ? 1.0f : 0.0f,
        config.rtGIIntensity
    );
    m_paramsBuffer->copyFromHost(&data, sizeof(RTParamsData));
}

void RayTracingManager::dispatchWaterReflection(
    rhi::RHICommandList& cmd,
    const rhi::RHITexture& opaqueDepth,
    const rhi::RHITexture& skyViewLUT,
    const GlobalUBO& ubo,
    const TerrainConfig& config,
    uint32_t frameIndex
) {
    if (!m_supported || !m_hasValidTLAS) return;
    updateParams(ubo, config, frameIndex);

    cmd.textureBarrier(*m_rtWaterRefl, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
    cmd.bindComputePipeline(*m_rtWaterReflPipeline);
    cmd.bindStorageBuffer(0, *m_paramsBuffer);
    cmd.bindTexture(1, opaqueDepth, *m_pointSampler);
    cmd.bindTexture(2, skyViewLUT, *m_linearSampler);
    cmd.bindStorageTexture(3, *m_rtWaterRefl);
    cmd.bindAccelerationStructure(4, *m_tlas);
    cmd.dispatch((m_halfW + 7) / 8, (m_halfH + 7) / 8, 1);
    cmd.textureBarrier(*m_rtWaterRefl, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
}

void RayTracingManager::dispatchShadowsAndGI(
    rhi::RHICommandList& cmd,
    const rhi::RHITexture& sceneDepth,
    const rhi::RHITexture& skyViewLUT,
    const GlobalUBO& ubo,
    const TerrainConfig& config,
    uint32_t frameIndex
) {
    if (!m_supported || !m_hasValidTLAS) return;
    updateParams(ubo, config, frameIndex);

    if (config.rtShadowsEnabled) {
        cmd.textureBarrier(*m_rtShadowRaw, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindComputePipeline(*m_rtShadowsPipeline);
        cmd.bindStorageBuffer(0, *m_paramsBuffer);
        cmd.bindTexture(1, sceneDepth, *m_pointSampler);
        cmd.bindStorageTexture(2, *m_rtShadowRaw);
        cmd.bindAccelerationStructure(3, *m_tlas);
        cmd.dispatch((m_halfW + 7) / 8, (m_halfH + 7) / 8, 1);
        cmd.textureBarrier(*m_rtShadowRaw, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);

        cmd.textureBarrier(*m_rtShadowDenoised, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindComputePipeline(*m_denoisePipeline);
        cmd.bindTexture(0, *m_rtShadowRaw, *m_linearSampler);
        cmd.bindTexture(1, sceneDepth, *m_pointSampler);
        cmd.bindStorageTexture(2, *m_rtShadowDenoised);
        glm::vec4 pc(1.5f, 0.06f, 1.0f, 0.0f);
        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(glm::vec4));
        cmd.dispatch((m_halfW + 7) / 8, (m_halfH + 7) / 8, 1);
        cmd.textureBarrier(*m_rtShadowDenoised, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    }

    if (config.rtGIEnabled) {
        cmd.textureBarrier(*m_rtGIRaw, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindComputePipeline(*m_rtGIPipeline);
        cmd.bindStorageBuffer(0, *m_paramsBuffer);
        cmd.bindTexture(1, sceneDepth, *m_pointSampler);
        cmd.bindTexture(2, skyViewLUT, *m_linearSampler);
        cmd.bindStorageTexture(3, *m_rtGIRaw);
        cmd.bindAccelerationStructure(4, *m_tlas);
        cmd.dispatch((m_quarterW + 7) / 8, (m_quarterH + 7) / 8, 1);
        cmd.textureBarrier(*m_rtGIRaw, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);

        cmd.textureBarrier(*m_rtGIDenoised, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindComputePipeline(*m_denoisePipeline);
        cmd.bindTexture(0, *m_rtGIRaw, *m_linearSampler);
        cmd.bindTexture(1, sceneDepth, *m_pointSampler);
        cmd.bindStorageTexture(2, *m_rtGIDenoised);
        glm::vec4 pc(1.5f, 0.08f, 1.0f, 0.0f);
        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(glm::vec4));
        cmd.dispatch((m_quarterW + 7) / 8, (m_quarterH + 7) / 8, 1);
        cmd.textureBarrier(*m_rtGIDenoised, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    }
}

