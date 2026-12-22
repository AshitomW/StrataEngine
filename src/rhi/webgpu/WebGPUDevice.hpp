#pragma once

#include "rhi/RHIDevice.hpp"
#include <memory>
#include <string>
#include <vector>

namespace rhi {

class WebGPUDevice final : public RHIDevice {
public:
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;

    explicit WebGPUDevice(GLFWwindow* window);
    ~WebGPUDevice() override;

    BackendType getBackendType() const override { return BackendType::WebGPU; }
    const char* getBackendName() const override { return "WebGPU"; }
    std::string getDeviceName() const override;
    bool supportsHardwareRayTracing() const override { return false; }

    uint32_t getSwapchainWidth() const override { return m_width; }
    uint32_t getSwapchainHeight() const override { return m_height; }
    float getAspectRatio() const override;
    double getLastGpuFrameTimeMs() const override { return m_lastCpuSubmitMs; }
    std::vector<GpuPassTiming> getLastPassTimings() const override;

    void onResize(GLFWwindow* window) override;
    void waitIdle() override;

    std::unique_ptr<RHIBuffer> createBuffer(size_t size, BufferUsage usage, MemoryUsage memoryUsage) override;
    void uploadBuffer(RHIBuffer& dst, const void* data, size_t size) override;

    std::unique_ptr<RHITexture> createTexture(const TextureDesc& desc) override;
    void uploadTexture(RHITexture& dst, const void* data, size_t size, uint32_t mipLevel = 0, uint32_t arrayLayer = 0) override;
    std::unique_ptr<RHISampler> createSampler(const SamplerDesc& desc) override;

    std::unique_ptr<RHIPipeline> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override;
    std::unique_ptr<RHIPipeline> createComputePipeline(const ComputePipelineDesc& desc) override;

    RHICommandList* beginFrame(GLFWwindow* window, uint32_t& outFrameIndex) override;
    void endFrame(GLFWwindow* window) override;
    RHICommandList* beginAuxiliaryPresent(GLFWwindow* window) override { (void)window; return nullptr; }
    void endAuxiliaryPresent(GLFWwindow* window, double afterMinDurationSec = 0.0) override {
        (void)window; (void)afterMinDurationSec;
    }

    void executeImmediateCompute(const std::function<void(RHICommandList&)>& fn) override;

    void initImGui(GLFWwindow* window) override;
    void beginImGuiFrame() override;
    void renderImGui(RHICommandList& cmd) override;
    void shutdownImGui() override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    double m_lastCpuSubmitMs = 0.0;
};

} // namespace rhi

