#include "renderer/Renderer.hpp"
#ifdef TERRAIN_ENABLE_METALFX
#include "rhi/metal/MetalFXPlugin.hpp"
#endif
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace {

struct BloomDownPC {
    glm::vec4 params;
};

struct BloomUpPC {
    glm::vec4 params;
};

struct TAAPC {
    glm::vec4 params; // x: enabled, y: sharpness, z: sceneCut, w: unused
};

float halton(uint32_t index, uint32_t base) {
    float f = 1.0f;
    float r = 0.0f;
    uint32_t i = index;
    while (i > 0) {
        f /= static_cast<float>(base);
        r += f * static_cast<float>(i % base);
        i /= base;
    }
    return r;
}

} // namespace

Renderer::Renderer(rhi::RHIDevice& device, GLFWwindow* window, const std::string& extraPluginDir)
    : m_device(device) {
    rhi::SamplerDesc sampDesc{};
    sampDesc.minFilter = rhi::Filter::Linear;
    sampDesc.magFilter = rhi::Filter::Linear;
    sampDesc.addressU = rhi::AddressMode::ClampToEdge;
    sampDesc.addressV = rhi::AddressMode::ClampToEdge;
    sampDesc.addressW = rhi::AddressMode::ClampToEdge;
    m_linearSampler = device.createSampler(sampDesc);

    rhi::SamplerDesc pointDesc = sampDesc;
    pointDesc.minFilter = rhi::Filter::Nearest;
    pointDesc.magFilter = rhi::Filter::Nearest;
    m_pointSampler = device.createSampler(pointDesc);

    createUBOBuffers();
    createPipelines();

    m_atmosphereRenderer = std::make_unique<AtmosphereRenderer>(device);
    m_shadowRenderer = std::make_unique<ShadowRenderer>(device);
    m_materialLibrary = std::make_unique<MaterialLibrary>(device);
    m_gtaoRenderer = std::make_unique<GTAORenderer>(device);
    m_foliageRenderer = std::make_unique<FoliageRenderer>(device);
    m_structureRenderer = std::make_unique<StructureRenderer>(device);
    m_precipitationRenderer = std::make_unique<PrecipitationRenderer>(device);
    m_weatherSystem = std::make_unique<WeatherSystem>();
    m_skyRenderer = std::make_unique<SkyRenderer>(device);
    m_volumetricRenderer = std::make_unique<VolumetricRenderer>(device, device.getSwapchainWidth(), device.getSwapchainHeight());
    m_waterRenderer = std::make_unique<WaterRenderer>(device);
    m_rayTracingManager = std::make_unique<RayTracingManager>(device, device.getSwapchainWidth(), device.getSwapchainHeight(), *m_foliageRenderer, m_structureRenderer.get());

    rhi::TextureDesc fallbackDesc{};
    fallbackDesc.width = 1;
    fallbackDesc.height = 1;
    fallbackDesc.format = rhi::Format::RGBA8_UNORM;
    fallbackDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    m_blackFallbackTex = device.createTexture(fallbackDesc);
    m_whiteFallbackTex = device.createTexture(fallbackDesc);

    const uint8_t blackPx[4] = {0, 0, 0, 0};
    const uint8_t whitePx[4] = {255, 255, 255, 255};
    device.uploadTexture(*m_blackFallbackTex, blackPx, sizeof(blackPx), 0, 0);
    device.uploadTexture(*m_whiteFallbackTex, whitePx, sizeof(whitePx), 0, 0);

    createScreenResources(device.getSwapchainWidth(), device.getSwapchainHeight());
    m_device.initImGui(window);

    m_pluginManager = std::make_unique<PluginManager>(device);
    m_pluginManager->scanAndLoad(extraPluginDir);

    m_frameGenSystem = std::make_unique<FrameGenSystem>(device, device.getSwapchainWidth(), device.getSwapchainHeight());
    m_pluginManager->registerInternalFrameGen("strata.internal.optical_flow", m_frameGenSystem->getVTable(), m_frameGenSystem.get());

    m_contentPackManager = std::make_unique<ContentPackManager>();
    m_contentPackManager->scanDefaultDirectories(extraPluginDir);
}

Renderer::~Renderer() {
    m_device.waitIdle();
    m_frameGenSystem.reset();
    m_pluginManager.reset();
    m_contentPackManager.reset();
    m_device.shutdownImGui();
}

void Renderer::createUBOBuffers() {
    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_uboBuffers[i] = m_device.createBuffer(
            sizeof(GlobalUBO),
            rhi::BufferUsage::Uniform,
            rhi::MemoryUsage::CpuToGpu
        );
    }
}

void Renderer::createPipelines() {
    rhi::GraphicsPipelineDesc solidDesc{};
    solidDesc.vertexShader = "terrain.vert";
    solidDesc.fragmentShader = "terrain.frag";
    solidDesc.cullMode = rhi::CullMode::None;
    solidDesc.polygonMode = rhi::PolygonMode::Fill;
    solidDesc.depthTestEnable = true;
    solidDesc.depthWriteEnable = true;
    solidDesc.depthCompareOp = rhi::CompareOp::LessOrEqual;
    solidDesc.blendEnable = false;
    solidDesc.colorFormat = rhi::Format::RGBA16F;
    solidDesc.colorAttachmentCount = 3;
    solidDesc.colorFormats = {
        rhi::Format::RGBA16F,
        rhi::Format::RG16F,
        rhi::Format::R8_UNORM,
        rhi::Format::RGBA16F
    };
    solidDesc.depthFormat = rhi::Format::D32F;
    solidDesc.hasDepth = true;
    solidDesc.usesUniformBuffer = true;
    solidDesc.usesStorageBuffer = true;
    solidDesc.numSampledTextures = 4; // ShadowAtlas, MaterialAlbedo, MaterialNormalORM, SkyViewLUT
    solidDesc.pushConstantSize = sizeof(ChunkPushConstants);
    solidDesc.pushConstantStages = rhi::ShaderStage::Vertex;

    m_solidPipeline = m_device.createGraphicsPipeline(solidDesc);

    rhi::GraphicsPipelineDesc wireDesc = solidDesc;
    wireDesc.polygonMode = rhi::PolygonMode::Line;
    m_wireframePipeline = m_device.createGraphicsPipeline(wireDesc);

    rhi::ComputePipelineDesc taaDesc{};
    taaDesc.computeShader = "taa.comp";
    taaDesc.numStorageBuffers = 0;
    taaDesc.numSampledTextures = 5;
    taaDesc.numStorageTextures = 1;
    taaDesc.pushConstantSize = sizeof(TAAPC);
    taaDesc.localSizeX = 8;
    taaDesc.localSizeY = 8;
    m_taaPipeline = m_device.createComputePipeline(taaDesc);

    rhi::ComputePipelineDesc bdDesc{};
    bdDesc.computeShader = "bloom_downsample.comp";
    bdDesc.numStorageBuffers = 0;
    bdDesc.numSampledTextures = 1;
    bdDesc.numStorageTextures = 1;
    bdDesc.pushConstantSize = sizeof(BloomDownPC);
    bdDesc.localSizeX = 8;
    bdDesc.localSizeY = 8;
    m_bloomDownPipeline = m_device.createComputePipeline(bdDesc);

    rhi::ComputePipelineDesc buDesc{};
    buDesc.computeShader = "bloom_upsample.comp";
    buDesc.numStorageBuffers = 0;
    buDesc.numSampledTextures = 2;
    buDesc.numStorageTextures = 1;
    buDesc.pushConstantSize = sizeof(BloomUpPC);
    buDesc.localSizeX = 8;
    buDesc.localSizeY = 8;
    m_bloomUpPipeline = m_device.createComputePipeline(buDesc);

    rhi::GraphicsPipelineDesc ppDesc{};
    ppDesc.vertexShader = "postprocess.vert";
    ppDesc.fragmentShader = "postprocess.frag";
    ppDesc.cullMode = rhi::CullMode::None;
    ppDesc.depthTestEnable = false;
    ppDesc.depthWriteEnable = false;
    ppDesc.depthCompareOp = rhi::CompareOp::Always;
    ppDesc.blendEnable = false;
    ppDesc.colorFormat = rhi::Format::RGBA16F;
    ppDesc.colorAttachmentCount = 1;
    ppDesc.colorFormats[0] = rhi::Format::RGBA16F;
    ppDesc.hasDepth = false;
    ppDesc.usesUniformBuffer = true;
    ppDesc.usesStorageBuffer = false;
    ppDesc.numSampledTextures = 7; // HdrColor, Bloom, AO, SceneDepth, GodRays, RTShadow, RTGI
    m_postProcessPipeline = m_device.createGraphicsPipeline(ppDesc);

    rhi::GraphicsPipelineDesc blitDesc{};
    blitDesc.vertexShader = "present_blit.vert";
    blitDesc.fragmentShader = "present_blit.frag";
    blitDesc.cullMode = rhi::CullMode::None;
    blitDesc.depthTestEnable = false;
    blitDesc.depthWriteEnable = false;
    blitDesc.depthCompareOp = rhi::CompareOp::Always;
    blitDesc.blendEnable = false;
    blitDesc.colorFormat = rhi::Format::BGRA8_SRGB;
    blitDesc.hasDepth = false;
    blitDesc.usesUniformBuffer = false;
    blitDesc.usesStorageBuffer = false;
    blitDesc.numSampledTextures = 1;
    m_presentBlitPipeline = m_device.createGraphicsPipeline(blitDesc);
}

void Renderer::createScreenResources(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return;
    if (width == m_screenWidth && height == m_screenHeight) return;

    m_device.waitIdle();
    m_screenWidth = width;
    m_screenHeight = height;

    rhi::TextureDesc hdrDesc{};
    hdrDesc.width = width;
    hdrDesc.height = height;
    hdrDesc.format = rhi::Format::RGBA16F;
    hdrDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc;
    m_hdrColor = m_device.createTexture(hdrDesc);

    rhi::TextureDesc motionDesc{};
    motionDesc.width = width;
    motionDesc.height = height;
    motionDesc.format = rhi::Format::RG16F;
    motionDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    m_motionVectors = m_device.createTexture(motionDesc);

    rhi::TextureDesc reactiveDesc{};
    reactiveDesc.width = width;
    reactiveDesc.height = height;
    reactiveDesc.format = rhi::Format::R8_UNORM;
    reactiveDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    m_reactiveMask = m_device.createTexture(reactiveDesc);

    rhi::TextureDesc taaDesc{};
    taaDesc.width = width;
    taaDesc.height = height;
    taaDesc.format = rhi::Format::RGBA16F;
    taaDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    for (uint32_t i = 0; i < 2; ++i) {
        m_taaHistory[i] = m_device.createTexture(taaDesc);
    }

    rhi::TextureDesc ldrDesc{};
    ldrDesc.width = width;
    ldrDesc.height = height;
    ldrDesc.format = rhi::Format::RGBA16F;
    ldrDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    for (uint32_t i = 0; i < 2; ++i) {
        m_sceneLDR[i] = m_device.createTexture(ldrDesc);
    }

    rhi::TextureDesc depthDesc{};
    depthDesc.width = width;
    depthDesc.height = height;
    depthDesc.format = rhi::Format::D32F;
    depthDesc.usage = rhi::TextureUsage::DepthAttachment | rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc;
    m_sceneDepth = m_device.createTexture(depthDesc);

    rhi::TextureDesc copyColorDesc = hdrDesc;
    copyColorDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    m_opaqueColorCopy = m_device.createTexture(copyColorDesc);

    rhi::TextureDesc copyDepthDesc = depthDesc;
    copyDepthDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    m_opaqueDepthCopy = m_device.createTexture(copyDepthDesc);
    m_prevSceneDepth = m_device.createTexture(copyDepthDesc);

    uint32_t mw = std::max(1u, width / 2);
    uint32_t mh = std::max(1u, height / 2);
    for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
        rhi::TextureDesc mipDesc{};
        mipDesc.width = mw;
        mipDesc.height = mh;
        mipDesc.format = rhi::Format::RGBA16F;
        mipDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
        m_bloomDownMips[i] = m_device.createTexture(mipDesc);
        if (i < BLOOM_MIP_COUNT - 1) {
            m_bloomUpMips[i] = m_device.createTexture(mipDesc);
        }
        mw = std::max(1u, mw / 2);
        mh = std::max(1u, mh / 2);
    }

    m_device.executeImmediateCompute([&](rhi::RHICommandList& cmd) {
        cmd.textureBarrier(*m_hdrColor, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_motionVectors, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_reactiveMask, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        for (uint32_t i = 0; i < 2; ++i) {
            cmd.textureBarrier(*m_taaHistory[i], rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
            cmd.textureBarrier(*m_sceneLDR[i], rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        }
        cmd.textureBarrier(*m_sceneDepth, rhi::TextureLayout::Undefined, rhi::TextureLayout::DepthAttachment);
        cmd.textureBarrier(*m_prevSceneDepth, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_opaqueColorCopy, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        cmd.textureBarrier(*m_opaqueDepthCopy, rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
        for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
            cmd.textureBarrier(*m_bloomDownMips[i], rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
            if (i < BLOOM_MIP_COUNT - 1) {
                cmd.textureBarrier(*m_bloomUpMips[i], rhi::TextureLayout::Undefined, rhi::TextureLayout::ShaderReadOnly);
            }
        }
    });

    m_gtaoRenderer->resize(m_device, width, height);
    if (m_volumetricRenderer) {
        m_volumetricRenderer->resize(width, height);
    }
    if (m_rayTracingManager) {
        m_rayTracingManager->resize(width, height);
    }
    if (m_frameGenSystem) {
        m_frameGenSystem->resize(width, height);
    }
    m_hasTemporalHistory = false;
    m_sceneCut = true;
}

float Renderer::getAspectRatio() const {
    return m_device.getAspectRatio();
}

void Renderer::updateUBO(uint32_t frameIndex, const Camera& camera, const TerrainConfig& config, float time) {
    GlobalUBO ubo{};
    glm::mat4 view = camera.getViewMatrix();
    glm::mat4 unjitteredProj = camera.getProjMatrix();
    glm::mat4 unjitteredViewProj = unjitteredProj * view;

    float jx = 0.0f;
    float jy = 0.0f;
    if (config.taaEnabled && !config.wireframe && m_screenWidth > 0 && m_screenHeight > 0) {
        uint32_t jIdx = (m_frameNumber % 16u) + 1u;
        jx = (halton(jIdx, 2u) - 0.5f) * 2.0f / static_cast<float>(m_screenWidth);
        jy = (halton(jIdx, 3u) - 0.5f) * 2.0f / static_cast<float>(m_screenHeight);
    }

    glm::mat4 jitterMat(1.0f);
    jitterMat[3][0] = jx;
    jitterMat[3][1] = jy;
    glm::mat4 proj = jitterMat * unjitteredProj;

    ubo.view = view;
    ubo.proj = proj;
    ubo.viewProj = proj * view;
    ubo.invViewProj = glm::inverse(ubo.viewProj);
    ubo.invProj = glm::inverse(ubo.proj);
    ubo.cameraPos = glm::vec4(camera.getPosition(), config.timeOfDay);

    Atmosphere::State sky = Atmosphere::compute(config.timeOfDay);
    m_shadowRenderer->updateCascades(camera, sky.activeLightDir);

    ubo.sunDir = glm::vec4(sky.activeLightDir, sky.sinElevation);
    ubo.sunColor = glm::vec4(sky.sunColor, sky.dayFactor);
    ubo.skyColorZenith = glm::vec4(sky.skyZenith, sky.ambientIntensity);
    ubo.skyColorHorizon = glm::vec4(sky.skyHorizon, sky.starFactor);

    float maxFogDist = static_cast<float>(config.viewRadius) * CHUNK_SIZE * 0.95f;
    ubo.terrainParams = glm::vec4(config.waterHeight, config.fogDensity, time, config.debugMode);
    ubo.biomeParams = glm::vec4(config.amplitude, static_cast<float>(config.presetType), static_cast<float>(config.seed), maxFogDist);
    ubo.postParams = glm::vec4(
        config.exposure,
        config.bloomEnabled ? config.bloomIntensity : 0.0f,
        config.bloomThreshold,
        static_cast<float>(config.toneMapper)
    );
    ubo.atmosphereParams = glm::vec4(config.turbidity, config.mieAnisotropy, config.sunIntensity, config.iblStrength);

    const auto& lsms = m_shadowRenderer->getLightSpaceMatrices();
    for (uint32_t c = 0; c < ShadowRenderer::CASCADE_COUNT; ++c) {
        ubo.lightSpaceMatrices[c] = lsms[c];
    }
    ubo.cascadeSplits = m_shadowRenderer->getCascadeSplits();
    ubo.shadowParams = glm::vec4(
        config.shadowsEnabled ? config.shadowStrength : 0.0f,
        config.shadowBias,
        config.gtaoEnabled ? config.gtaoStrength : 0.0f,
        config.usePBRTextures ? 1.0f : 0.0f
    );
    ubo.weatherParams = glm::vec4(
        config.cloudCoverage,
        config.wetness,
        config.snowAccumulation,
        config.precipitationIntensity
    );
    ubo.weatherParams2 = glm::vec4(
        config.windSpeed,
        config.fogMultiplier,
        config.lightningFlash,
        config.precipitationType
    );
    ubo.tracingParams = glm::vec4(
        config.ssrEnabled ? 1.0f : 0.0f,
        config.godRaysEnabled ? config.godRaysIntensity : 0.0f,
        config.cdlodMorph ? 1.0f : 0.0f,
        config.sharpenEnabled ? 1.0f : 0.0f
    );
    ubo.materialParams = glm::vec4(
        config.pomEnabled ? config.pomScale : 0.0f,
        config.heightLerpSharpness,
        config.hexTilingEnabled ? 1.0f : 0.0f,
        1.18f
    );

    float camJump = glm::length(camera.getPosition() - m_prevCamPos);
    m_sceneCut = !m_hasTemporalHistory ||
                 (camJump > 25.0f) ||
                 (config.presetType != m_prevPresetType) ||
                 (config.seed != m_prevSeed);

    if (!m_hasTemporalHistory) {
        ubo.prevViewProj = ubo.viewProj;
        ubo.prevUnjitteredViewProj = unjitteredViewProj;
        m_prevJitter = glm::vec2(jx, jy);
    } else {
        ubo.prevViewProj = m_prevViewProj;
        ubo.prevUnjitteredViewProj = m_prevUnjitteredViewProj;
    }
    ubo.unjitteredViewProj = unjitteredViewProj;
    ubo.jitterParams = glm::vec4(jx, jy, m_prevJitter.x, m_prevJitter.y);

    m_prevViewProj = ubo.viewProj;
    m_prevUnjitteredViewProj = unjitteredViewProj;
    m_prevJitter = glm::vec2(jx, jy);
    m_prevCamPos = camera.getPosition();
    m_prevPresetType = config.presetType;
    m_prevSeed = config.seed;

    m_currentUBO = ubo;
    m_uboBuffers[frameIndex]->copyFromHost(&ubo, sizeof(GlobalUBO));
}

void Renderer::runBloomPasses(rhi::RHICommandList& cmd, const rhi::RHITexture& srcHDR, const TerrainConfig& config) {
    if (!config.bloomEnabled || config.bloomIntensity <= 0.001f) {
        return;
    }

    cmd.bindComputePipeline(*m_bloomDownPipeline);
    for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
        const rhi::RHITexture& srcTex = (i == 0) ? srcHDR : *m_bloomDownMips[i - 1];
        rhi::RHITexture& dstTex = *m_bloomDownMips[i];

        cmd.textureBarrier(dstTex, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindTexture(0, srcTex, *m_linearSampler);
        cmd.bindStorageTexture(1, dstTex);

        BloomDownPC pc{};
        pc.params = glm::vec4(config.bloomThreshold, config.bloomThreshold * 0.5f, (i == 0) ? 1.0f : 0.0f, 0.0f);
        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(BloomDownPC));

        cmd.dispatch((dstTex.getWidth() + 7) / 8, (dstTex.getHeight() + 7) / 8, 1);
        cmd.textureBarrier(dstTex, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    }

    cmd.bindComputePipeline(*m_bloomUpPipeline);
    for (int i = static_cast<int>(BLOOM_MIP_COUNT) - 2; i >= 0; --i) {
        const rhi::RHITexture& baseTex = *m_bloomDownMips[i];
        const rhi::RHITexture& smallTex = (i == static_cast<int>(BLOOM_MIP_COUNT) - 2)
            ? *m_bloomDownMips[i + 1]
            : *m_bloomUpMips[i + 1];
        rhi::RHITexture& outTex = *m_bloomUpMips[i];

        cmd.textureBarrier(outTex, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
        cmd.bindTexture(0, baseTex, *m_linearSampler);
        cmd.bindTexture(1, smallTex, *m_linearSampler);
        cmd.bindStorageTexture(2, outTex);

        BloomUpPC pc{};
        pc.params = glm::vec4(1.0f, 0.65f, 1.0f, 0.0f);
        cmd.pushConstants(rhi::ShaderStage::Compute, &pc, sizeof(BloomUpPC));

        cmd.dispatch((outTex.getWidth() + 7) / 8, (outTex.getHeight() + 7) / 8, 1);
        cmd.textureBarrier(outTex, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    }
}

void Renderer::drawImGui(const Camera& camera, ChunkManager& chunkManager, TerrainConfig& config, HUDInfo& hudInfo) {
    if (!hudInfo.showHUD) {
        ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.75f);
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
        if (ImGui::Begin("##MinimalHUD", nullptr, flags)) {
            ImGui::Text("[H] Show HUD | [Tab] Unlock | [Y] %s | %s | %.0f FPS (%.2f ms GPU)",
                        config.playerMode ? "Player" : "FreeFly",
                        m_device.getBackendName(), hudInfo.fps, m_device.getLastGpuFrameTimeMs());
        }
        ImGui::End();
        return;
    }

    ImGui::SetNextWindowPos(ImVec2(14.0f, 14.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(410.0f, 680.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.86f);

    if (ImGui::Begin("StrataEngine Control Panel", &hudInfo.showHUD)) {
        if (ImGui::CollapsingHeader("Engine & Stats", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Text("Backend: %s", m_device.getBackendName());
            ImGui::Text("GPU: %s", m_device.getDeviceName().c_str());
            ImGui::Text("Hardware RT: %s", m_device.supportsHardwareRayTracing() ? "Supported" : "Software Fallback");
            float presentedFps = config.frameGenEnabled ? (hudInfo.fps * 2.0f) : hudInfo.fps;
            ImGui::Text("FPS: %.1f (Presented: %.1f) | GPU: %.2f ms | Chunks: %zu",
                        hudInfo.fps, presentedFps, m_device.getLastGpuFrameTimeMs(), hudInfo.activeChunks);
            glm::vec3 pos = camera.getPosition();
            ImGui::Text("Camera: (%.1f, %.1f, %.1f)", pos.x, pos.y, pos.z);
            ImGui::Text("Mouse: %s ([Tab] to toggle)", hudInfo.mouseCaptured ? "CAPTURED" : "UNLOCKED");

            ImGui::Separator();
            ImGui::Checkbox("Player Walk Mode [Y]", &config.playerMode);
            if (config.playerMode) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Snap to Ground")) {
                    hudInfo.snapRequested = true;
                }
                ImGui::Checkbox("Head-Bob", &config.playerHeadBob);
                const char* stateLabel = hudInfo.playerState.swimming
                    ? "Swimming"
                    : (hudInfo.playerState.onStructure
                        ? "On Structure"
                        : (hudInfo.playerState.grounded ? "Grounded" : "Airborne"));
                ImGui::Text("State: %s | Speed: %.1f m/s | Ground Y: %.1f m",
                            stateLabel, hudInfo.playerState.speed, hudInfo.playerState.groundHeight);
            }

            auto passTimings = m_device.getLastPassTimings();
            if (!passTimings.empty() && ImGui::TreeNode("Pass Breakdown")) {
                for (const auto& pt : passTimings) {
                    ImGui::Text("%-18s: %.3f ms", pt.name.c_str(), pt.ms);
                }
                ImGui::TreePop();
            }
        }

        bool needsRegen = false;

        if (ImGui::CollapsingHeader("Terrain & LOD", ImGuiTreeNodeFlags_DefaultOpen)) {
            const char* presetItems[] = {
                "Mountains", "Rolling Hills", "Deep Canyons", "Tropical Islands",
                "Multi-Biome World", "Alpine Emerald Valley", "Arctic Tundra",
                "Autumn Highlands", "Karst Peaks & Bamboo"
            };
            int presetIdx = static_cast<int>(std::min(config.presetType, 8u));
            if (ImGui::Combo("Preset [1-9]", &presetIdx, presetItems, IM_ARRAYSIZE(presetItems))) {
                switch (presetIdx) {
                    case 0: config.applyMountains(); hudInfo.presetName = "Mountains"; break;
                    case 1: config.applyHills(); hudInfo.presetName = "Rolling Hills"; break;
                    case 2: config.applyCanyons(); hudInfo.presetName = "Deep Canyons"; break;
                    case 3: config.applyIslands(); hudInfo.presetName = "Tropical Islands"; break;
                    case 4: config.applyMultiBiome(); hudInfo.presetName = "Multi-Biome World"; break;
                    case 5: config.applyAlpineValley(); hudInfo.presetName = "Alpine Emerald Valley"; break;
                    case 6: config.applyTundra(); hudInfo.presetName = "Arctic Tundra"; break;
                    case 7: config.applyAutumnHighlands(); hudInfo.presetName = "Autumn Highlands"; break;
                    case 8: config.applyKarstPeaks(); hudInfo.presetName = "Karst Peaks & Bamboo"; break;
                }
                needsRegen = true;
            }

            ImGui::Text("Seed: %u", config.seed);
            ImGui::SameLine();
            if (ImGui::Button("Randomize [R]")) {
                static std::mt19937 gen(std::random_device{}());
                config.seed = std::uniform_int_distribution<uint32_t>(1, 999999)(gen);
                hudInfo.presetName = "Custom (Random)";
                needsRegen = true;
            }

            if (ImGui::SliderFloat("Amplitude [Z/X]", &config.amplitude, 10.0f, 220.0f, "%.1f m")) {
                hudInfo.presetName = "Custom";
                needsRegen = true;
            }
            if (ImGui::SliderFloat("Frequency [C/V]", &config.frequency, 0.2f, 3.0f, "%.2f")) {
                hudInfo.presetName = "Custom";
                needsRegen = true;
            }

            int viewRadius = config.viewRadius;
            if (ImGui::SliderInt("View Radius [-/=]", &viewRadius, EngineConstants::Terrain::MIN_VIEW_RADIUS, EngineConstants::Terrain::MAX_VIEW_RADIUS)) {
                config.viewRadius = viewRadius;
                config.updateFog();
                chunkManager.setRadius(m_device, config.viewRadius, config);
            }

            const char* lodItems[] = {"Auto Distance (0..3)", "Forced LOD 0 (65x65)", "Forced LOD 1 (33x33)", "Forced LOD 2 (17x17)", "Forced LOD 3 (9x9)"};
            int lodCombo = config.lodMode + 1;
            if (ImGui::Combo("LOD Mode [L]", &lodCombo, lodItems, IM_ARRAYSIZE(lodItems))) {
                config.lodMode = lodCombo - 1;
            }

            const char* debugItems[] = {
                "Realistic Biomes", "LOD Level Colors", "Surface Normals", "Slope Steepness",
                "Material Albedo", "PBR World Normals", "Roughness / AO / POM"
            };
            int debugIdx = static_cast<int>(config.debugMode);
            if (ImGui::Combo("Shading Mode [M]", &debugIdx, debugItems, IM_ARRAYSIZE(debugItems))) {
                config.debugMode = static_cast<float>(debugIdx);
            }

            ImGui::Checkbox("Wireframe [F]", &config.wireframe);
        }

        if (ImGui::CollapsingHeader("Shadows, AO & PBR Materials", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("4-Cascade CSM Shadows", &config.shadowsEnabled);
            if (config.shadowsEnabled) {
                ImGui::SliderFloat("Shadow Strength", &config.shadowStrength, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Shadow Bias", &config.shadowBias, 0.0002f, 0.005f, "%.4f");
            }
            ImGui::Checkbox("Half-Res GTAO", &config.gtaoEnabled);
            if (config.gtaoEnabled) {
                ImGui::SliderFloat("GTAO Strength", &config.gtaoStrength, 0.0f, 1.5f, "%.2f");
            }
            ImGui::Checkbox("Baked PBR Material Arrays", &config.usePBRTextures);
            if (config.usePBRTextures) {
                const char* resItems[] = {"1024x1024 (16 Layers + Mips)", "2048x2048 (16 Layers + Mips)"};
                int resIdx = (config.materialResolution >= 2048) ? 1 : 0;
                if (ImGui::Combo("Material Resolution", &resIdx, resItems, IM_ARRAYSIZE(resItems))) {
                    config.materialResolution = (resIdx == 1) ? 2048 : 1024;
                    m_pendingMaterialRes = static_cast<uint32_t>(config.materialResolution);
                }
                ImGui::Checkbox("Hex-Lattice Stochastic Tiling", &config.hexTilingEnabled);
                ImGui::Checkbox("Parallax Occlusion Mapping (POM)", &config.pomEnabled);
                if (config.pomEnabled) {
                    ImGui::SliderFloat("POM Height Scale", &config.pomScale, 0.01f, 0.10f, "%.3f");
                }
                ImGui::SliderFloat("Height-Lerp Blend Depth", &config.heightLerpSharpness, 0.05f, 0.45f, "%.2f");
            }
        }

        if (ImGui::CollapsingHeader("Lighting, Atmosphere & Post-FX")) {
            ImGui::SliderFloat("Time of Day [[ / ]]", &config.timeOfDay, 0.0f, 24.0f, "%.2f h");
            ImGui::Checkbox("Run Day/Night Cycle [T]", &config.timeCycleRunning);
            ImGui::SliderFloat("Cycle Speed", &config.timeCycleSpeed, 0.0f, 2.0f, "%.2f x");

            ImGui::Separator();
            const char* tmItems[] = {"AgX (Punchy)", "ACES Filmic", "Reinhard Extended"};
            ImGui::Combo("Tone Mapper", &config.toneMapper, tmItems, IM_ARRAYSIZE(tmItems));
            ImGui::SliderFloat("Exposure", &config.exposure, 0.2f, 3.0f, "%.2f");
            ImGui::Checkbox("HDR Bloom", &config.bloomEnabled);
            if (config.bloomEnabled) {
                ImGui::SliderFloat("Bloom Intensity", &config.bloomIntensity, 0.0f, 1.5f, "%.2f");
                ImGui::SliderFloat("Bloom Threshold", &config.bloomThreshold, 0.5f, 3.0f, "%.2f");
            }

            ImGui::Separator();
            ImGui::SliderFloat("Sun Intensity", &config.sunIntensity, 0.5f, 6.0f, "%.2f");
            ImGui::SliderFloat("Sky IBL Strength", &config.iblStrength, 0.2f, 2.5f, "%.2f");
            ImGui::SliderFloat("Atmo Turbidity", &config.turbidity, 0.3f, 4.0f, "%.2f");
            ImGui::SliderFloat("Mie Anisotropy", &config.mieAnisotropy, 0.2f, 0.92f, "%.2f");
        }

        if (ImGui::CollapsingHeader("Weather & Volumetric Clouds", ImGuiTreeNodeFlags_DefaultOpen)) {
            const char* weatherItems[] = {"Clear", "Partly Cloudy", "Overcast", "Rain", "Thunderstorm", "Snow", "Foggy"};
            ImGui::Combo("Weather Preset", &config.weatherType, weatherItems, IM_ARRAYSIZE(weatherItems));
            ImGui::Checkbox("Auto Weather Transition", &config.weatherAutoTransition);
            ImGui::SliderFloat("Cloud Coverage", &config.cloudCoverage, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Surface Wetness", &config.wetness, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Snow Accumulation", &config.snowAccumulation, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Precipitation Intensity", &config.precipitationIntensity, 0.0f, 1.0f, "%.2f");
            const char* precipItems[] = {"None", "Rain", "Snow"};
            int pType = static_cast<int>(config.precipitationType + 0.5f);
            if (ImGui::Combo("Precipitation Type", &pType, precipItems, IM_ARRAYSIZE(precipItems))) {
                config.precipitationType = static_cast<float>(pType);
            }
            ImGui::SliderFloat("Fog Multiplier", &config.fogMultiplier, 0.5f, 4.0f, "%.2f");
        }

        if (ImGui::CollapsingHeader("Water, Foliage & Structures")) {
            ImGui::Checkbox("Show Water [G]", &config.showWater);
            if (ImGui::SliderFloat("Water Elevation [O/P]", &config.waterHeight, -40.0f, 60.0f, "%.1f m")) {
                needsRegen = true;
            }
            ImGui::SliderFloat("Wave Amplitude [B/N]", &config.waveAmplitude, 0.0f, 2.5f, "%.2f m");
            ImGui::SliderFloat("Wave Speed", &config.waveSpeed, 0.0f, 3.0f, "%.2f x");
            ImGui::SliderFloat("Water Clarity", &config.waterClarity, 0.05f, 1.5f, "%.2f");
            ImGui::SliderFloat("Wind Speed", &config.windSpeed, 1.0f, 25.0f, "%.1f m/s");
            ImGui::SliderFloat("Wave Choppiness", &config.waveChoppiness, 0.0f, 1.5f, "%.2f");
            ImGui::Checkbox("Interactive Ripples", &config.interactiveRipples);

            ImGui::Separator();
            ImGui::Checkbox("Show Foliage [E]", &config.showFoliage);
            ImGui::SliderFloat("Foliage Density [U/I]", &config.foliageDensity, 0.0f, EngineConstants::Environment::MAX_FOLIAGE_DENSITY, "%.2f");

            ImGui::Separator();
            ImGui::Checkbox("Show Procedural Structures", &config.showStructures);
            if (config.showStructures) {
                ImGui::SliderFloat("Structure Density", &config.structureDensity, 0.0f, 2.0f, "%.2f");
                if (ImGui::TreeNode("Structure Categories (10)")) {
                    static const char* catNames[STRUCT_CAT_COUNT] = {
                        "1. Forests & Shrines",
                        "2. Water Bodies (Docks/Waterfalls)",
                        "3. Mountains (Towers/Beacons)",
                        "4. Caves & Mine Tunnels",
                        "5. Human Settlements (Villages/Towns)",
                        "6. Infrastructure (Roads/Bridges/Rail/Pylons)",
                        "7. Agriculture (Farms/Windmills/Paddies)",
                        "8. Rock & Desert Arches/Hoodoos",
                        "9. Wetlands (Stilt Shacks/Marshes)",
                        "10. Ruins & Ancient Temples"
                    };
                    for (uint32_t c = 0; c < STRUCT_CAT_COUNT; ++c) {
                        bool enabled = (config.structureCategoryMask & (1u << c)) != 0u;
                        if (ImGui::Checkbox(catNames[c], &enabled)) {
                            if (enabled) config.structureCategoryMask |= (1u << c);
                            else config.structureCategoryMask &= ~(1u << c);
                        }
                    }
                    ImGui::TreePop();
                }
            }
        }

        if (ImGui::CollapsingHeader("Tracing, Volumetrics & Optimization", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Screen-Space Water Reflections (SSR)", &config.ssrEnabled);
            ImGui::Separator();
            bool hwRT = m_device.supportsHardwareRayTracing();
            ImGui::Text("Hardware Ray Tracing: %s", hwRT ? "Available (Inline Ray Query)" : "Unsupported (Software Fallback)");
            if (!hwRT) ImGui::BeginDisabled();
            ImGui::Checkbox("RT Soft Sun Shadows", &config.rtShadowsEnabled);
            ImGui::Checkbox("Hybrid RT Water Reflections", &config.rtWaterReflectionsEnabled);
            ImGui::Checkbox("RT 1-Bounce Terrain GI", &config.rtGIEnabled);
            if (config.rtGIEnabled) {
                ImGui::SliderFloat("RT GI Intensity", &config.rtGIIntensity, 0.0f, 2.0f, "%.2f");
            }
            if (!hwRT) ImGui::EndDisabled();

            ImGui::Separator();
            ImGui::Checkbox("Volumetric God-Rays", &config.godRaysEnabled);
            if (config.godRaysEnabled) {
                ImGui::SliderFloat("God-Rays Intensity", &config.godRaysIntensity, 0.0f, 1.5f, "%.2f");
            }
            ImGui::Checkbox("CDLOD Vertex Morphing", &config.cdlodMorph);
            ImGui::Checkbox("Contrast-Adaptive Sharpening", &config.sharpenEnabled);
            ImGui::SliderInt("Chunk Stream Budget / Frame", &config.chunkBudgetPerFrame, 1, 32);
        }

        if (ImGui::CollapsingHeader("Temporal & Frame Generation")) {
            ImGui::Checkbox("Temporal Anti-Aliasing (TAA)", &config.taaEnabled);
            if (config.taaEnabled) {
                ImGui::SliderFloat("TAA Sharpness", &config.taaSharpness, 0.0f, 1.0f, "%.2f");
            }
            ImGui::Separator();
            ImGui::Checkbox("2x Frame Generation (Optical Flow)", &config.frameGenEnabled);
            const char* fgModes[] = {"Native Optical Flow (RHI)", "MetalFX Frame Interpolator Hook"};
            ImGui::Combo("Frame Gen Backend", &config.frameGenMode, fgModes, IM_ARRAYSIZE(fgModes));
#ifdef TERRAIN_ENABLE_METALFX
            ImGui::Text("MetalFX SDK: %s", strataMetalFXCapabilities(m_device));
#else
            ImGui::Text("MetalFX SDK: Not Linked");
#endif
            const char* tempDebugItems[] = {"Off", "Motion Vectors", "Reactive Mask", "Optical Flow", "Disocclusion"};
            ImGui::Combo("Temporal Debug View", &config.temporalDebugMode, tempDebugItems, IM_ARRAYSIZE(tempDebugItems));
        }

        if (ImGui::CollapsingHeader("Plugins & Content Packs")) {
            auto& plugins = m_pluginManager->getPlugins();
            ImGui::Text("Native Plugins (%zu)", plugins.size());
            for (auto& p : plugins) {
                std::string label = p.name + " v" + p.version + "##" + p.id;
                ImGui::Checkbox(label.c_str(), &p.enabled);
            }
            m_pluginManager->drawPluginImGuiPanels();

            ImGui::Separator();
            const auto& packs = m_contentPackManager->getPacks();
            ImGui::Text("Content Packs (%zu)", packs.size());
            for (size_t i = 0; i < packs.size(); ++i) {
                const auto& pk = packs[i];
                ImGui::Text("%s (%s)", pk.name.c_str(), pk.type.c_str());
                ImGui::SameLine();
                std::string btn = (pk.applied ? "Reapply##" : "Apply##") + pk.id;
                if (ImGui::SmallButton(btn.c_str())) {
                    if (m_contentPackManager->applyPack(i, m_device, *m_materialLibrary, config, hudInfo.presetName)) {
                        needsRegen = true;
                    }
                }
            }

            auto packBiomes = m_contentPackManager->getAllBiomes();
            if (!packBiomes.empty() && ImGui::TreeNode("Pack Biome Presets")) {
                for (size_t i = 0; i < packBiomes.size(); ++i) {
                    const auto& b = packBiomes[i];
                    if (ImGui::Button((b.name + "##packbiome" + std::to_string(i)).c_str())) {
                        m_contentPackManager->applyBiomePreset(b, config, hudInfo.presetName);
                        needsRegen = true;
                    }
                }
                ImGui::TreePop();
            }
        }

        if (needsRegen) {
            chunkManager.regenerateAll(m_device, config);
        }
    }
    ImGui::End();
}

bool Renderer::renderFrame(
    GLFWwindow* window,
    const Camera& camera,
    ChunkManager& chunkManager,
    TerrainConfig& config,
    HUDInfo& hudInfo,
    float time
) {
    if (m_pendingMaterialRes > 0) {
        m_materialLibrary->rebuild(m_device, m_pendingMaterialRes);
        m_pendingMaterialRes = 0;
    }

    uint32_t frameIndex = 0;
    rhi::RHICommandList* cmd = m_device.beginFrame(window, frameIndex);
    if (!cmd) {
        return false;
    }

    uint32_t swW = m_device.getSwapchainWidth();
    uint32_t swH = m_device.getSwapchainHeight();
    if (swW != m_screenWidth || swH != m_screenHeight) {
        createScreenResources(swW, swH);
    }

    float dt = (m_lastTime > 0.0f) ? std::max(0.001f, time - m_lastTime) : 0.016f;
    m_lastTime = time;
    m_lastDeltaTime = dt;
    m_weatherSystem->update(config, time, dt);

    updateUBO(frameIndex, camera, config, time);

    FoliageKey key;
    key.seed = config.seed;
    key.centerChunkX = chunkManager.getCenterChunkX();
    key.centerChunkZ = chunkManager.getCenterChunkZ();
    key.radius = chunkManager.getRadius();
    key.showFoliage = config.showFoliage;
    key.showStructures = config.showStructures;
    key.presetType = config.presetType;
    key.waterHeight = config.waterHeight;
    key.foliageDensity = config.foliageDensity;
    key.structureDensity = config.structureDensity;
    key.structureCategoryMask = config.structureCategoryMask;
    key.amplitude = config.amplitude;
    key.frequency = config.frequency;
    key.warpStrength = config.warpStrength;
    key.mountainPower = config.mountainPower;

    if (!(key == m_lastFoliageKey)) {
        m_lastFoliageKey = key;
        const auto& origins = chunkManager.getChunkOrigins();
        m_structureRenderer->updateInstances(origins, config);
        StructureHintFn hintFn = [&](glm::vec2 xz) -> FoliageSiteHint {
            return m_structureRenderer->queryFoliageHint(xz);
        };
        m_foliageRenderer->updateInstances(origins, config, hintFn);
    }
    m_structureRenderer->ensureFrameBuffersUploaded(m_device, frameIndex);
    m_foliageRenderer->ensureFrameBuffersUploaded(m_device, frameIndex);

    m_device.beginImGuiFrame();
    drawImGui(camera, chunkManager, config, hudInfo);

    Atmosphere::State sky = Atmosphere::compute(config.timeOfDay);

    StrataFrameInfo pluginFrame{};
    pluginFrame.frameIndex = frameIndex;
    pluginFrame.width = swW;
    pluginFrame.height = swH;
    pluginFrame.deltaTime = dt;
    pluginFrame.elapsedTime = time;
    glm::vec3 camPos = camera.getPosition();
    pluginFrame.cameraPos[0] = camPos.x;
    pluginFrame.cameraPos[1] = camPos.y;
    pluginFrame.cameraPos[2] = camPos.z;
    std::memcpy(pluginFrame.viewProj, &m_currentUBO.viewProj[0][0], sizeof(float) * 16);
    std::memcpy(pluginFrame.prevViewProj, &m_currentUBO.viewProj[0][0], sizeof(float) * 16);
    pluginFrame.cmdList = cmd;
    pluginFrame.hdrColor = m_hdrColor.get();
    pluginFrame.sceneDepth = m_sceneDepth.get();

    m_pluginManager->dispatchHooks(STRATA_HOOK_PRE_COMPUTE, pluginFrame);

    cmd->beginPassTimer("TerrainCompute");
    chunkManager.recordDirtyChunkCompute(*cmd, config, static_cast<uint32_t>(std::max(1, config.chunkBudgetPerFrame)));
    if (m_rayTracingManager && m_rayTracingManager->isSupported() &&
        (config.rtShadowsEnabled || config.rtWaterReflectionsEnabled || config.rtGIEnabled)) {
        m_rayTracingManager->updateAccelerationStructures(*cmd, chunkManager, *m_foliageRenderer, camera.getPosition(), m_structureRenderer.get());
    }
    cmd->endPassTimer();

    cmd->beginPassTimer("AtmosphereLUT");
    m_atmosphereRenderer->updateSkyView(
        *cmd,
        sky.sunDir,
        glm::vec3(1.0f, 0.96f, 0.90f),
        config.turbidity,
        config.mieAnisotropy,
        config.sunIntensity
    );
    cmd->endPassTimer();

    cmd->beginPassTimer("WaterSim");
    m_waterRenderer->updateSimulation(*cmd, camera, config, time);
    cmd->endPassTimer();

    cmd->beginPassTimer("ShadowsCSM");
    m_shadowRenderer->renderShadows(*cmd, *m_uboBuffers[frameIndex], chunkManager, *m_foliageRenderer, m_structureRenderer.get(), frameIndex, config);
    cmd->endPassTimer();

    cmd->beginPassTimer("OpaquePass");
    rhi::RenderPassDesc hdrPass{};
    hdrPass.colorTargets[0] = m_hdrColor.get();
    hdrPass.colorTargets[1] = m_motionVectors.get();
    hdrPass.colorTargets[2] = m_reactiveMask.get();
    hdrPass.colorTargetCount = 3;
    hdrPass.depthTarget = m_sceneDepth.get();
    hdrPass.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    hdrPass.clearDepth = 1.0f;
    hdrPass.clearColorEnable = true;
    hdrPass.clearDepthEnable = true;

    cmd->beginRenderPass(hdrPass);

    float w = static_cast<float>(swW);
    float h = static_cast<float>(swH);
    cmd->setViewport(0.0f, 0.0f, w, h);
    cmd->setScissor(0, 0, swW, swH);

    FrameContext frame;
    frame.cmd = cmd;
    frame.frameIndex = frameIndex;
    frame.globalUBO = m_uboBuffers[frameIndex].get();
    frame.atmosphere = m_atmosphereRenderer.get();
    frame.shadows = m_shadowRenderer.get();
    frame.materials = m_materialLibrary.get();
    frame.opaqueColor = m_opaqueColorCopy.get();
    frame.opaqueDepth = m_opaqueDepthCopy.get();
    frame.camera = &camera;
    frame.config = &config;
    frame.time = time;
    frame.screenSize = glm::vec2(w, h);

    const rhi::RHIPipeline& activePipeline = (config.wireframe && m_wireframePipeline && m_wireframePipeline->isValid())
        ? *m_wireframePipeline
        : *m_solidPipeline;
    cmd->bindGraphicsPipeline(activePipeline);
    cmd->bindUniformBuffer(0, *m_uboBuffers[frameIndex]);
    cmd->bindTexture(0, m_shadowRenderer->getShadowAtlas(), m_shadowRenderer->getShadowSampler());
    cmd->bindTexture(1, m_materialLibrary->getAlbedoHeightArray(), m_materialLibrary->getMaterialSampler());
    cmd->bindTexture(2, m_materialLibrary->getNormalORMArray(), m_materialLibrary->getMaterialSampler());
    cmd->bindTexture(3, m_atmosphereRenderer->getSkyViewLUT(), m_atmosphereRenderer->getLinearSampler());

    Frustum frustum = Frustum::fromViewProj(camera.getViewProjMatrix());
    chunkManager.recordRenderCommands(*cmd, frustum, config);

    if (config.showFoliage && !config.wireframe) {
        m_foliageRenderer->recordRenderCommands(frame);
    }
    if (config.showStructures && !config.wireframe) {
        m_structureRenderer->recordRenderCommands(frame);
    }

    // Draw sky last in opaque pass so hardware early-Z skips obscured terrain/foliage pixels
    m_skyRenderer->recordRenderCommands(frame, *m_atmosphereRenderer);

    cmd->endRenderPass();
    cmd->endPassTimer();

    m_pluginManager->dispatchHooks(STRATA_HOOK_POST_OPAQUE, pluginFrame);

    bool hasWaterPass = (config.showWater && !config.wireframe);
    bool hasPrecipPass = (config.precipitationIntensity > 0.01f && config.precipitationType >= 0.5f && !config.wireframe);

    if (hasWaterPass) {
        cmd->textureBarrier(*m_hdrColor, rhi::TextureLayout::ColorAttachment, rhi::TextureLayout::TransferSrc);
        cmd->textureBarrier(*m_opaqueColorCopy, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::TransferDst);
        cmd->copyTexture(*m_hdrColor, *m_opaqueColorCopy);
        cmd->textureBarrier(*m_opaqueColorCopy, rhi::TextureLayout::TransferDst, rhi::TextureLayout::ShaderReadOnly);
        cmd->textureBarrier(*m_hdrColor, rhi::TextureLayout::TransferSrc, rhi::TextureLayout::ColorAttachment);

        cmd->textureBarrier(*m_sceneDepth, rhi::TextureLayout::DepthAttachment, rhi::TextureLayout::TransferSrc);
        cmd->textureBarrier(*m_opaqueDepthCopy, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::TransferDst);
        cmd->copyTexture(*m_sceneDepth, *m_opaqueDepthCopy);
        cmd->textureBarrier(*m_opaqueDepthCopy, rhi::TextureLayout::TransferDst, rhi::TextureLayout::ShaderReadOnly);
        cmd->textureBarrier(*m_sceneDepth, rhi::TextureLayout::TransferSrc, rhi::TextureLayout::DepthAttachment);

        if (m_rayTracingManager && m_rayTracingManager->isSupported() && config.rtWaterReflectionsEnabled) {
            cmd->beginPassTimer("RTWaterRefl");
            m_rayTracingManager->dispatchWaterReflection(
                *cmd, *m_opaqueDepthCopy, m_atmosphereRenderer->getSkyViewLUT(), m_currentUBO, config, frameIndex
            );
            cmd->endPassTimer();
        }
    }

    frame.rtWaterRefl = (m_rayTracingManager && m_rayTracingManager->isSupported() && config.rtWaterReflectionsEnabled)
        ? m_rayTracingManager->getWaterReflTexture()
        : m_blackFallbackTex.get();

    if (hasWaterPass || hasPrecipPass) {
        cmd->beginPassTimer("Water&Precip");
        rhi::RenderPassDesc waterPass{};
        waterPass.colorTargets[0] = m_hdrColor.get();
        waterPass.colorTargets[1] = m_motionVectors.get();
        waterPass.colorTargets[2] = m_reactiveMask.get();
        waterPass.colorTargetCount = 3;
        waterPass.depthTarget = m_sceneDepth.get();
        waterPass.clearColorEnable = false;
        waterPass.clearDepthEnable = false;
        cmd->beginRenderPass(waterPass);
        cmd->setViewport(0.0f, 0.0f, w, h);
        cmd->setScissor(0, 0, swW, swH);

        if (hasWaterPass) {
            m_waterRenderer->recordRenderCommands(frame);
        }
        if (hasPrecipPass) {
            m_precipitationRenderer->recordRenderCommands(frame);
        }

        cmd->endRenderPass();
        cmd->endPassTimer();
    }

    m_pluginManager->dispatchHooks(STRATA_HOOK_POST_WATER, pluginFrame);

    // 4. Barriers + Half-Res GTAO + Quarter-Res Volumetric God-Rays + TAA + Bloom Pyramid
    cmd->textureBarrier(*m_hdrColor, rhi::TextureLayout::ColorAttachment, rhi::TextureLayout::ShaderReadOnly);
    cmd->textureBarrier(*m_motionVectors, rhi::TextureLayout::ColorAttachment, rhi::TextureLayout::ShaderReadOnly);
    cmd->textureBarrier(*m_reactiveMask, rhi::TextureLayout::ColorAttachment, rhi::TextureLayout::ShaderReadOnly);
    cmd->textureBarrier(*m_sceneDepth, rhi::TextureLayout::DepthAttachment, rhi::TextureLayout::ShaderReadOnly);

    cmd->beginPassTimer("GTAO");
    m_gtaoRenderer->compute(*cmd, *m_sceneDepth, camera, frameIndex, config);
    cmd->endPassTimer();

    cmd->beginPassTimer("GodRays");
    m_volumetricRenderer->compute(*cmd, *m_sceneDepth, m_shadowRenderer->getShadowAtlas(), m_currentUBO, config, frameIndex);
    cmd->endPassTimer();

    if (m_rayTracingManager && m_rayTracingManager->isSupported() && (config.rtShadowsEnabled || config.rtGIEnabled)) {
        cmd->beginPassTimer("RayTracing");
        m_rayTracingManager->dispatchShadowsAndGI(
            *cmd, *m_sceneDepth, m_atmosphereRenderer->getSkyViewLUT(), m_currentUBO, config, frameIndex
        );
        cmd->endPassTimer();
    }

    const uint32_t currSlot = m_temporalParity;
    const uint32_t prevSlot = 1u - m_temporalParity;

    cmd->beginPassTimer("TAA");
    const rhi::RHITexture& taaPrevTex = m_hasTemporalHistory ? *m_taaHistory[prevSlot] : *m_hdrColor;
    rhi::RHITexture& taaOutTex = *m_taaHistory[currSlot];
    cmd->textureBarrier(taaOutTex, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::General);
    cmd->bindComputePipeline(*m_taaPipeline);
    cmd->bindTexture(0, *m_hdrColor, *m_linearSampler);
    cmd->bindTexture(1, taaPrevTex, *m_linearSampler);
    cmd->bindTexture(2, *m_motionVectors, *m_pointSampler);
    cmd->bindTexture(3, *m_reactiveMask, *m_pointSampler);
    cmd->bindTexture(4, *m_sceneDepth, *m_pointSampler);
    cmd->bindStorageTexture(5, taaOutTex);
    TAAPC taaPC{};
    taaPC.params = glm::vec4(
        (config.taaEnabled && !config.wireframe) ? 1.0f : 0.0f,
        config.taaSharpness,
        m_sceneCut ? 1.0f : 0.0f,
        0.0f
    );
    cmd->pushConstants(rhi::ShaderStage::Compute, &taaPC, sizeof(TAAPC));
    cmd->dispatch((swW + 7) / 8, (swH + 7) / 8, 1);
    cmd->textureBarrier(taaOutTex, rhi::TextureLayout::General, rhi::TextureLayout::ShaderReadOnly);
    cmd->endPassTimer();

    cmd->beginPassTimer("Bloom");
    runBloomPasses(*cmd, taaOutTex, config);
    cmd->endPassTimer();

    m_pluginManager->dispatchHooks(STRATA_HOOK_PRE_POSTPROCESS, pluginFrame);

    // 5a. Scene Tone-Map Pass into Decoupled LDR Buffer (keeps UI crisp & unwarped)
    cmd->beginPassTimer("ToneMapScene");
    rhi::RenderPassDesc ldrPass{};
    ldrPass.colorTarget = m_sceneLDR[currSlot].get();
    ldrPass.depthTarget = nullptr;
    ldrPass.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    ldrPass.clearColorEnable = true;
    ldrPass.clearDepthEnable = false;
    cmd->beginRenderPass(ldrPass);

    cmd->setViewport(0.0f, 0.0f, w, h);
    cmd->setScissor(0, 0, swW, swH);

    cmd->bindGraphicsPipeline(*m_postProcessPipeline);
    cmd->bindUniformBuffer(0, *m_uboBuffers[frameIndex]);
    cmd->bindTexture(0, taaOutTex, *m_linearSampler);
    const rhi::RHITexture& bloomSrc = (config.bloomEnabled && config.bloomIntensity > 0.001f)
        ? *m_bloomUpMips[0]
        : *m_blackFallbackTex;
    cmd->bindTexture(1, bloomSrc, *m_linearSampler);
    const rhi::RHITexture& aoSrc = (config.gtaoEnabled && config.gtaoStrength > 0.001f)
        ? m_gtaoRenderer->getAOTexture()
        : *m_whiteFallbackTex;
    cmd->bindTexture(2, aoSrc, *m_linearSampler);
    cmd->bindTexture(3, *m_sceneDepth, *m_linearSampler);
    const rhi::RHITexture& godRaySrc = config.godRaysEnabled
        ? m_volumetricRenderer->getGodRaysTexture()
        : *m_blackFallbackTex;
    cmd->bindTexture(4, godRaySrc, m_volumetricRenderer->getLinearSampler());
    const rhi::RHITexture& rtShadowSrc = (m_rayTracingManager && m_rayTracingManager->isSupported() && config.rtShadowsEnabled)
        ? *m_rayTracingManager->getShadowTexture()
        : *m_whiteFallbackTex;
    cmd->bindTexture(5, rtShadowSrc, *m_linearSampler);
    const rhi::RHITexture& rtGISrc = (m_rayTracingManager && m_rayTracingManager->isSupported() && config.rtGIEnabled)
        ? *m_rayTracingManager->getGITexture()
        : *m_blackFallbackTex;
    cmd->bindTexture(6, rtGISrc, *m_linearSampler);
    cmd->draw(3, 1, 0);

    m_pluginManager->dispatchHooks(STRATA_HOOK_POST_TONEMAP, pluginFrame);
    cmd->endRenderPass();
    cmd->endPassTimer();

    cmd->textureBarrier(*m_sceneLDR[currSlot], rhi::TextureLayout::ColorAttachment, rhi::TextureLayout::ShaderReadOnly);

    // 5b. Optical-Flow Frame Generation Pass (produces interpolated frame between prev & curr)
    bool fgActive = config.frameGenEnabled && m_hasTemporalHistory && !config.wireframe;
    bool runFG = fgActive || (config.temporalDebugMode > 0);
    const rhi::RHITexture* primaryDisplayTex = m_sceneLDR[currSlot].get();
    if (runFG && m_frameGenSystem) {
        cmd->beginPassTimer("FrameGen");
        const rhi::RHITexture& prevLdrTex = m_hasTemporalHistory ? *m_sceneLDR[prevSlot] : *m_sceneLDR[currSlot];
        const rhi::RHITexture& prevDepthTex = m_hasTemporalHistory ? *m_prevSceneDepth : *m_sceneDepth;
        bool okFG = m_frameGenSystem->generate(
            *cmd, prevLdrTex, *m_sceneLDR[currSlot], prevDepthTex, *m_sceneDepth,
            *m_motionVectors, *m_reactiveMask, m_sceneCut, config.temporalDebugMode
        );
        cmd->endPassTimer();
        if (okFG) {
            primaryDisplayTex = &m_frameGenSystem->getOutputTexture();
        }
    }

    // 5c. Primary Swapchain Blit + Crisp UI Overlay
    cmd->beginPassTimer("PresentUI");
    rhi::RenderPassDesc swapPass{};
    swapPass.colorTarget = nullptr;
    swapPass.depthTarget = nullptr;
    swapPass.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    swapPass.clearDepth = 1.0f;
    cmd->beginRenderPass(swapPass);

    cmd->setViewport(0.0f, 0.0f, w, h);
    cmd->setScissor(0, 0, swW, swH);

    cmd->bindGraphicsPipeline(*m_presentBlitPipeline);
    cmd->bindTexture(0, *primaryDisplayTex, *m_linearSampler);
    cmd->draw(3, 1, 0);

    m_pluginManager->dispatchHooks(STRATA_HOOK_OVERLAY_UI, pluginFrame);
    m_device.renderImGui(*cmd);
    cmd->endRenderPass();
    cmd->endPassTimer();

    cmd->textureBarrier(*m_sceneDepth, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::TransferSrc);
    cmd->textureBarrier(*m_prevSceneDepth, rhi::TextureLayout::ShaderReadOnly, rhi::TextureLayout::TransferDst);
    cmd->copyTexture(*m_sceneDepth, *m_prevSceneDepth);
    cmd->textureBarrier(*m_prevSceneDepth, rhi::TextureLayout::TransferDst, rhi::TextureLayout::ShaderReadOnly);
    cmd->textureBarrier(*m_sceneDepth, rhi::TextureLayout::TransferSrc, rhi::TextureLayout::DepthAttachment);

    m_device.endFrame(window);

    // 5d. Auxiliary Swapchain Present for Real 2x Display Rate (True Current Frame + UI)
    if (fgActive) {
        rhi::RHICommandList* auxCmd = m_device.beginAuxiliaryPresent(window);
        if (auxCmd) {
            rhi::RenderPassDesc auxPass{};
            auxPass.colorTarget = nullptr;
            auxPass.depthTarget = nullptr;
            auxPass.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
            auxPass.clearDepth = 1.0f;
            auxCmd->beginRenderPass(auxPass);
            auxCmd->setViewport(0.0f, 0.0f, w, h);
            auxCmd->setScissor(0, 0, swW, swH);

            auxCmd->bindGraphicsPipeline(*m_presentBlitPipeline);
            auxCmd->bindTexture(0, *m_sceneLDR[currSlot], *m_linearSampler);
            auxCmd->draw(3, 1, 0);

            m_device.renderImGui(*auxCmd);
            auxCmd->endRenderPass();

            double halfDelay = m_isSmokeTest ? 0.0 : std::clamp(0.5 * static_cast<double>(m_lastDeltaTime), 0.0, 0.020);
            m_device.endAuxiliaryPresent(window, halfDelay);
        }
    }

    m_temporalParity = prevSlot;
    m_hasTemporalHistory = true;
    m_frameNumber++;
    return true;
}
