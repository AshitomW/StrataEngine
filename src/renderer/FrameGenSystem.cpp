#include "renderer/FrameGenSystem.hpp"
#include <algorithm>
#include <glm/glm.hpp>

FrameGenSystem::FrameGenSystem(rhi::RHIDevice& device, uint32_t width, uint32_t height)
    : m_device(device),
      m_width(std::max(1u, width)),
      m_height(std::max(1u, height)) {
    rhi::SamplerDesc lDesc{};
    lDesc.minFilter = rhi::Filter::Linear;
    lDesc.magFilter = rhi::Filter::Linear;
    lDesc.addressU = rhi::AddressMode::ClampToEdge;
    lDesc.addressV = rhi::AddressMode::ClampToEdge;
    lDesc.addressW = rhi::AddressMode::ClampToEdge;
    m_linearSampler = device.createSampler(lDesc);

    rhi::SamplerDesc pDesc{};
    pDesc.minFilter = rhi::Filter::Nearest;
    pDesc.magFilter = rhi::Filter::Nearest;
    pDesc.addressU = rhi::AddressMode::ClampToEdge;
    pDesc.addressV = rhi::AddressMode::ClampToEdge;
    pDesc.addressW = rhi::AddressMode::ClampToEdge;
    m_pointSampler = device.createSampler(pDesc);

    rhi::ComputePipelineDesc lpDesc{};
    lpDesc.computeShader = "fg_luma_pyramid.comp";
    lpDesc.numStorageBuffers = 0;
    lpDesc.numSampledTextures = 1;
    lpDesc.numStorageTextures = 1;
    lpDesc.pushConstantSize = sizeof(glm::vec4);
    lpDesc.localSizeX = 8;
    lpDesc.localSizeY = 8;
    m_lumaPipeline = device.createComputePipeline(lpDesc);

    rhi::ComputePipelineDesc flDesc{};
    flDesc.computeShader = "fg_optical_flow.comp";
    flDesc.numStorageBuffers = 0;
    flDesc.numSampledTextures = 4;
    flDesc.numStorageTextures = 1;
    flDesc.pushConstantSize = sizeof(glm::vec4);
    flDesc.localSizeX = 8;
    flDesc.localSizeY = 8;
    m_flowPipeline = device.createComputePipeline(flDesc);

    rhi::ComputePipelineDesc ipDesc{};
    ipDesc.computeShader = "fg_interpolate.comp";
    ipDesc.numStorageBuffers = 0;
    ipDesc.numSampledTextures = 6;
    ipDesc.numStorageTextures = 1;
    ipDesc.pushConstantSize = sizeof(glm::vec4);
    ipDesc.localSizeX = 8;
    ipDesc.localSizeY = 8;
    m_interpPipeline = device.createComputePipeline(ipDesc);

    createResources();
}

void FrameGenSystem::createResources() {
    for (uint32_t i = 0; i < 3; ++i) {
        uint32_t div = 1u << (i + 1u); // 2, 4, 8
        rhi::TextureDesc ld{};
        ld.width = std::max(1u, m_width / div);
        ld.height = std::max(1u, m_height / div);
        ld.format = rhi::Format::RGBA16F;
        ld.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
        m_lumaPrev[i] = m_device.createTexture(ld);
        m_lumaCurr[i] = m_device.createTexture(ld);

        uint32_t flowDiv = 1u << (3u - i); // [0]=8, [1]=4, [2]=2
        rhi::TextureDesc fd{};
        fd.width = std::max(1u, m_width / flowDiv);
        fd.height = std::max(1u, m_height / flowDiv);
        fd.format = rhi::Format::RGBA16F;
        fd.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
        m_flowLevels[i] = m_device.createTexture(fd);
    }

    rhi::TextureDesc outDesc{};
    outDesc.width = m_width;
    outDesc.height = m_height;
    outDesc.format = rhi::Format::RGBA16F;
    outDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    m_fgOutput = m_device.createTexture(outDesc);

    m_device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
        for (uint32_t i = 0; i < 3; ++i) {
            cmd.textureBarrier(*m_lumaPrev[i], rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
            cmd.textureBarrier(*m_lumaCurr[i], rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
            cmd.textureBarrier(*m_flowLevels[i], rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        }
        cmd.textureBarrier(*m_fgOutput, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
    });
}

void FrameGenSystem::resize(uint32_t width, uint32_t height) {
    uint32_t w = std::max(1u, width);
    uint32_t h = std::max(1u, height);
    if (w == m_width && h == m_height && m_fgOutput) return;
    m_width = w;
    m_height = h;
    createResources();
}

void FrameGenSystem::buildLumaPyramid(
    rhi::RHICommandList& cmd,
    const rhi::RHITexture& srcLDR,
    std::array<std::unique_ptr<rhi::RHITexture>, 3>& dstPyramid
) {
    cmd.bindComputePipeline(*m_lumaPipeline);
    for (uint32_t i = 0; i < 3; ++i) {
        const rhi::RHITexture& src = (i == 0) ? srcLDR : *dstPyramid[i - 1];
        rhi::RHITexture& dst = *dstPyramid[i];
        cmd.textureBarrier(dst, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindTexture(0, src, *m_linearSampler);
        cmd.bindStorageTexture(1, dst);
        glm::vec4 pc((i == 0) ? 0.0f : 1.0f, 0.0f, 0.0f, 0.0f);
        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(glm::vec4));
        cmd.dispatch((dst.getWidth() + 7) / 8, (dst.getHeight() + 7) / 8, 1);
        cmd.textureBarrier(dst, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    }
}

bool FrameGenSystem::generate(
    rhi::RHICommandList& cmd,
    const rhi::RHITexture& prevLDR,
    const rhi::RHITexture& currLDR,
    const rhi::RHITexture& prevDepth,
    const rhi::RHITexture& currDepth,
    const rhi::RHITexture& motionVectors,
    const rhi::RHITexture& reactiveMask,
    bool sceneCut,
    int debugMode
) {
    buildLumaPyramid(cmd, prevLDR, m_lumaPrev);
    buildLumaPyramid(cmd, currLDR, m_lumaCurr);

    cmd.bindComputePipeline(*m_flowPipeline);
    for (uint32_t lvl = 0; lvl < 3; ++lvl) {
        uint32_t lumaIdx = 2u - lvl; // 2 (1/8) -> 1 (1/4) -> 0 (1/2)
        const rhi::RHITexture& prevFlowTex = (lvl == 0) ? motionVectors : *m_flowLevels[lvl - 1];
        rhi::RHITexture& outFlow = *m_flowLevels[lvl];

        cmd.textureBarrier(outFlow, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindTexture(0, *m_lumaPrev[lumaIdx], *m_linearSampler);
        cmd.bindTexture(1, *m_lumaCurr[lumaIdx], *m_linearSampler);
        cmd.bindTexture(2, motionVectors, *m_linearSampler);
        cmd.bindTexture(3, prevFlowTex, *m_linearSampler);
        cmd.bindStorageTexture(4, outFlow);

        glm::vec4 pc(static_cast<float>(lvl), (lvl == 0) ? 2.0f : 1.25f, 0.0f, 0.0f);
        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(glm::vec4));
        cmd.dispatch((outFlow.getWidth() + 7) / 8, (outFlow.getHeight() + 7) / 8, 1);
        cmd.textureBarrier(outFlow, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    }

    cmd.textureBarrier(*m_fgOutput, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
    cmd.bindComputePipeline(*m_interpPipeline);
    cmd.bindTexture(0, prevLDR, *m_linearSampler);
    cmd.bindTexture(1, currLDR, *m_linearSampler);
    cmd.bindTexture(2, prevDepth, *m_pointSampler);
    cmd.bindTexture(3, currDepth, *m_pointSampler);
    cmd.bindTexture(4, *m_flowLevels[2], *m_linearSampler);
    cmd.bindTexture(5, reactiveMask, *m_linearSampler);
    cmd.bindStorageTexture(6, *m_fgOutput);

    glm::vec4 ipPC(sceneCut ? 1.0f : 0.0f, static_cast<float>(debugMode), 0.5f, 0.0f);
    cmd.pushConstants(rhi::ShaderStage::Compute, &ipPC, sizeof(glm::vec4));
    cmd.dispatch((m_width + 7) / 8, (m_height + 7) / 8, 1);
    cmd.textureBarrier(*m_fgOutput, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    return true;
}

StrataFrameGenVTable FrameGenSystem::getVTable() {
    StrataFrameGenVTable vt{};
    vt.name = "Strata Native Optical-Flow FG (2x)";
    vt.isSupported = [](void*) -> bool { return true; };
    vt.resize = [](uint32_t w, uint32_t h, void* userData) {
        static_cast<FrameGenSystem*>(userData)->resize(w, h);
    };
    vt.generateInterpolatedFrame = [](
        void* cmdList, void* prevLDR, void* currLDR, void* prevDepth, void* currDepth,
        void* motionVectors, void* reactiveMask, void* /*outInterp*/, bool sceneCut, void* userData
    ) -> bool {
        auto* self = static_cast<FrameGenSystem*>(userData);
        return self->generate(
            *static_cast<rhi::RHICommandList*>(cmdList),
            *static_cast<const rhi::RHITexture*>(prevLDR),
            *static_cast<const rhi::RHITexture*>(currLDR),
            *static_cast<const rhi::RHITexture*>(prevDepth),
            *static_cast<const rhi::RHITexture*>(currDepth),
            *static_cast<const rhi::RHITexture*>(motionVectors),
            *static_cast<const rhi::RHITexture*>(reactiveMask),
            sceneCut,
            0
        );
    };
    return vt;
}

