#pragma once

#include "plugin/StrataPluginAPI.h"
#include "rhi/RHIDevice.hpp"
#include <array>
#include <memory>

class FrameGenSystem {
public:
    FrameGenSystem(rhi::RHIDevice& device, uint32_t width, uint32_t height);
    ~FrameGenSystem() = default;

    FrameGenSystem(const FrameGenSystem&) = delete;
    FrameGenSystem& operator=(const FrameGenSystem&) = delete;

    void resize(uint32_t width, uint32_t height);

    bool generate(
        rhi::RHICommandList& cmd,
        const rhi::RHITexture& prevLDR,
        const rhi::RHITexture& currLDR,
        const rhi::RHITexture& prevDepth,
        const rhi::RHITexture& currDepth,
        const rhi::RHITexture& motionVectors,
        const rhi::RHITexture& reactiveMask,
        bool sceneCut,
        int debugMode
    );

    const rhi::RHITexture& getOutputTexture() const { return *m_fgOutput; }
    const rhi::RHISampler& getLinearSampler() const { return *m_linearSampler; }
    StrataFrameGenVTable getVTable();

private:
    void createResources();
    void buildLumaPyramid(rhi::RHICommandList& cmd, const rhi::RHITexture& srcLDR, std::array<std::unique_ptr<rhi::RHITexture>, 3>& dstPyramid);

private:
    rhi::RHIDevice& m_device;
    uint32_t m_width = 1;
    uint32_t m_height = 1;

    std::unique_ptr<rhi::RHISampler> m_linearSampler;
    std::unique_ptr<rhi::RHISampler> m_pointSampler;

    std::unique_ptr<rhi::RHIPipeline> m_lumaPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_flowPipeline;
    std::unique_ptr<rhi::RHIPipeline> m_interpPipeline;

    std::array<std::unique_ptr<rhi::RHITexture>, 3> m_lumaPrev; // 1/2, 1/4, 1/8
    std::array<std::unique_ptr<rhi::RHITexture>, 3> m_lumaCurr; // 1/2, 1/4, 1/8
    std::array<std::unique_ptr<rhi::RHITexture>, 3> m_flowLevels; // [0]=1/8, [1]=1/4, [2]=1/2
    std::unique_ptr<rhi::RHITexture> m_fgOutput;
};

