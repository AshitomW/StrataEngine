#include "terrain/ComputeTerrainGenerator.hpp"

ComputeTerrainGenerator::ComputeTerrainGenerator(rhi::RHIDevice& device)
    : m_rtEnabled(device.supportsHardwareRayTracing()) {
    rhi::ComputePipelineDesc desc{};
    desc.computeShader = "terrain.comp";
    desc.numStorageBuffers = 1;
    desc.numUniformBuffers = 0;
    desc.pushConstantSize = sizeof(ComputePushConstants);
    desc.localSizeX = 16;
    desc.localSizeY = 16;
    desc.localSizeZ = 1;

    m_pipeline = device.createComputePipeline(desc);

    if (m_rtEnabled) {
        rhi::ComputePipelineDesc rtDesc{};
        rtDesc.computeShader = "terrain_rt_verts.comp";
        rtDesc.numStorageBuffers = 2;
        rtDesc.numUniformBuffers = 0;
        rtDesc.pushConstantSize = sizeof(glm::vec4);
        rtDesc.localSizeX = 16;
        rtDesc.localSizeY = 16;
        rtDesc.localSizeZ = 1;
        m_rtVertsPipeline = device.createComputePipeline(rtDesc);
    }
}

void ComputeTerrainGenerator::recordGenerateChunks(rhi::RHICommandList& cmd, const std::vector<TerrainChunk*>& chunks, const TerrainConfig& config) {
    if (chunks.empty()) return;

    cmd.bindComputePipeline(*m_pipeline);

    for (TerrainChunk* chunk : chunks) {
        cmd.bindStorageBuffer(0, chunk->getSSBOBuffer());

        ComputePushConstants pc{};
        pc.chunkOffset = glm::vec4(chunk->getWorldPos().x, chunk->getWorldPos().y, CHUNK_CELL_SIZE, static_cast<float>(CHUNK_GRID_RES));
        pc.noiseParams1 = glm::vec4(config.frequency, config.amplitude, config.warpStrength, config.mountainPower);
        pc.noiseParams2 = glm::vec4(config.octaves, config.lacunarity, config.persistence, config.waterHeight);
        pc.config = glm::uvec4(config.seed, CHUNK_GRID_RES, config.presetType, 0);

        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(ComputePushConstants));

        uint32_t groupCount = (CHUNK_GRID_RES + 15) / 16;
        cmd.dispatch(groupCount, groupCount, 1);
        cmd.bufferBarrier(chunk->getSSBOBuffer());

        chunk->setRegenerated();
    }

    if (m_rtEnabled && m_rtVertsPipeline) {
        cmd.bindComputePipeline(*m_rtVertsPipeline);
        for (TerrainChunk* chunk : chunks) {
            const rhi::RHIBuffer* rtBuf = chunk->getRTVertexBuffer();
            if (!rtBuf) continue;
            cmd.bindStorageBuffer(0, chunk->getSSBOBuffer());
            cmd.bindStorageBuffer(1, *rtBuf);
            glm::vec4 chunkOffset(chunk->getWorldPos().x, chunk->getWorldPos().y, CHUNK_CELL_SIZE, static_cast<float>(CHUNK_GRID_RES));
            cmd.pushConstants(rhi::ShaderStage::Compute, &chunkOffset, sizeof(glm::vec4));
            uint32_t groupCount = (CHUNK_GRID_RES + 15) / 16;
            cmd.dispatch(groupCount, groupCount, 1);
            cmd.bufferBarrier(*rtBuf);
        }
    }
}

void ComputeTerrainGenerator::generateChunks(rhi::RHIDevice& device, const std::vector<TerrainChunk*>& chunks, const TerrainConfig& config) {
    if (chunks.empty()) return;

    device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
        recordGenerateChunks(cmd, chunks, config);
    });
}
