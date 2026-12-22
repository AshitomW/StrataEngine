#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <Cocoa/Cocoa.h>
#import <CoreFoundation/CoreFoundation.h>

#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include "rhi/metal/MetalDevice.hpp"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_metal.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace rhi {

namespace {

std::string readMetalShaderSource(const std::string& baseName) {
    const std::string filename = "shaders/" + baseName + ".metal";
    const std::vector<std::filesystem::path> searchPaths = {
        filename,
        std::filesystem::path("build") / filename,
        std::filesystem::path("..") / filename,
        std::filesystem::path("../build") / filename,
        baseName + ".metal",
        std::filesystem::path("build/shaders") / (baseName + ".metal")
    };

    for (const auto& path : searchPaths) {
        std::ifstream file(path, std::ios::ate | std::ios::binary);
        if (file.is_open()) {
            size_t size = static_cast<size_t>(file.tellg());
            std::string buffer(size, '\0');
            file.seekg(0);
            file.read(buffer.data(), static_cast<std::streamsize>(size));
            return buffer;
        }
    }

    throw std::runtime_error("Failed to open Metal shader file: " + filename);
}

struct MetalBindingMap {
    std::unordered_map<std::string, uint32_t> tex;
    std::unordered_map<std::string, uint32_t> ssbo;
    std::unordered_map<std::string, uint32_t> ubo;
    std::unordered_map<std::string, uint32_t> as;
};

MetalBindingMap readMetalBindingMap(const std::string& baseName) {
    if (baseName.empty()) return {};
    const std::string filename = "shaders/" + baseName + ".metal.map";
    const std::vector<std::filesystem::path> searchPaths = {
        filename,
        std::filesystem::path("build") / filename,
        std::filesystem::path("..") / filename,
        std::filesystem::path("../build") / filename,
        baseName + ".metal.map",
        std::filesystem::path("build/shaders") / (baseName + ".metal.map")
    };

    for (const auto& path : searchPaths) {
        std::ifstream file(path);
        if (file.is_open()) {
            MetalBindingMap result;
            std::string line;
            while (std::getline(file, line)) {
                if (line.empty()) continue;
                std::istringstream iss(line);
                std::string tok1, tok2;
                uint32_t binding = 0;
                if (!(iss >> tok1 >> tok2)) continue;
                if (iss >> binding) {
                    if (tok1 == "tex") result.tex[tok2] = binding;
                    else if (tok1 == "ssbo") result.ssbo[tok2] = binding;
                    else if (tok1 == "ubo") result.ubo[tok2] = binding;
                    else if (tok1 == "as") result.as[tok2] = binding;
                } else {
                    result.tex[tok1] = static_cast<uint32_t>(std::stoul(tok2));
                }
            }
            return result;
        }
    }

    throw std::runtime_error("Failed to open Metal binding map: " + filename);
}

MTLPixelFormat toMTLPixelFormat(Format fmt) {
    switch (fmt) {
        case Format::RGBA8_UNORM:    return MTLPixelFormatRGBA8Unorm;
        case Format::RGBA8_SRGB:     return MTLPixelFormatRGBA8Unorm_sRGB;
        case Format::BGRA8_SRGB:     return MTLPixelFormatBGRA8Unorm_sRGB;
        case Format::RGB10A2_UNORM:  return MTLPixelFormatRGB10A2Unorm;
        case Format::RGBA16F:        return MTLPixelFormatRGBA16Float;
        case Format::R16F:           return MTLPixelFormatR16Float;
        case Format::RG16F:          return MTLPixelFormatRG16Float;
        case Format::R8_UNORM:       return MTLPixelFormatR8Unorm;
        case Format::D32F:           return MTLPixelFormatDepth32Float;
        case Format::R32F:           return MTLPixelFormatR32Float;
        case Format::RG32F:          return MTLPixelFormatRG32Float;
        case Format::RGBA32F:        return MTLPixelFormatRGBA32Float;
        case Format::BC7_UNORM:      return MTLPixelFormatBC7_RGBAUnorm;
        case Format::BC7_SRGB:       return MTLPixelFormatBC7_RGBAUnorm_sRGB;
        case Format::BC5_UNORM:      return MTLPixelFormatBC5_RGUnorm;
        case Format::ASTC_4x4_UNORM: return MTLPixelFormatASTC_4x4_LDR;
        case Format::ASTC_4x4_SRGB:  return MTLPixelFormatASTC_4x4_sRGB;
        default:                     return MTLPixelFormatRGBA16Float;
    }
}

uint32_t getFormatBytesPerRow(Format fmt, uint32_t width) {
    switch (fmt) {
        case Format::R8_UNORM:      return width * 1;
        case Format::R16F:          return width * 2;
        case Format::RG16F:         return width * 4;
        case Format::RGBA8_UNORM:
        case Format::RGBA8_SRGB:
        case Format::BGRA8_SRGB:
        case Format::RGB10A2_UNORM:
        case Format::R32F:
        case Format::D32F:          return width * 4;
        case Format::RGBA16F:
        case Format::RG32F:         return width * 8;
        case Format::RGB32F:        return width * 12;
        case Format::RGBA32F:       return width * 16;
        case Format::BC7_UNORM:
        case Format::BC7_SRGB:
        case Format::BC5_UNORM:
        case Format::ASTC_4x4_UNORM:
        case Format::ASTC_4x4_SRGB: return std::max(1u, (width + 3u) / 4u) * 16u;
    }
    return width * 4;
}

MTLSamplerMinMagFilter toMTLFilter(Filter f) {
    return (f == Filter::Nearest) ? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
}

MTLSamplerAddressMode toMTLAddressMode(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:      return MTLSamplerAddressModeRepeat;
        case AddressMode::ClampToEdge: return MTLSamplerAddressModeClampToEdge;
    }
    return MTLSamplerAddressModeClampToEdge;
}

MTLVertexFormat toMTLVertexFormat(Format fmt) {
    switch (fmt) {
        case Format::R32F:    return MTLVertexFormatFloat;
        case Format::RG32F:   return MTLVertexFormatFloat2;
        case Format::RGB32F:  return MTLVertexFormatFloat3;
        case Format::RGBA32F: return MTLVertexFormatFloat4;
        case Format::RGBA8_UNORM: return MTLVertexFormatUChar4Normalized;
        default: return MTLVertexFormatFloat4;
    }
}

MTLCullMode toMTLCullMode(CullMode mode) {
    switch (mode) {
        case CullMode::None:  return MTLCullModeNone;
        case CullMode::Back:  return MTLCullModeBack;
        case CullMode::Front: return MTLCullModeFront;
    }
    return MTLCullModeNone;
}

MTLTriangleFillMode toMTLFillMode(PolygonMode mode) {
    return (mode == PolygonMode::Line) ? MTLTriangleFillModeLines : MTLTriangleFillModeFill;
}

MTLCompareFunction toMTLCompareOp(CompareOp op) {
    switch (op) {
        case CompareOp::Less:        return MTLCompareFunctionLess;
        case CompareOp::LessOrEqual: return MTLCompareFunctionLessEqual;
        case CompareOp::Greater:     return MTLCompareFunctionGreater;
        case CompareOp::Always:      return MTLCompareFunctionAlways;
    }
    return MTLCompareFunctionLessEqual;
}

class MetalRHIBuffer final : public RHIBuffer {
public:
    MetalRHIBuffer(id<MTLDevice> device, size_t size, MemoryUsage memUsage)
        : m_size(size) {
        MTLResourceOptions opts = (memUsage == MemoryUsage::GpuOnly)
            ? MTLResourceStorageModePrivate
            : MTLResourceStorageModeShared;
        m_buffer = [device newBufferWithLength:static_cast<NSUInteger>(size) options:opts];
        if (!m_buffer) {
            throw std::runtime_error("Failed to allocate Metal buffer");
        }
    }

    void* map() override {
        if (m_buffer.storageMode == MTLStorageModePrivate) {
            return nullptr;
        }
        return [m_buffer contents];
    }

    void unmap() override {}

    void copyFromHost(const void* data, size_t size) override {
        if (size > m_size) {
            throw std::runtime_error("MetalRHIBuffer::copyFromHost: size exceeds capacity");
        }
        void* dst = map();
        if (!dst) {
            throw std::runtime_error("MetalRHIBuffer::copyFromHost called on GpuOnly buffer");
        }
        std::memcpy(dst, data, size);
    }

    size_t getSize() const override { return m_size; }
    id<MTLBuffer> getMTLBuffer() const { return m_buffer; }

private:
    id<MTLBuffer> m_buffer = nil;
    size_t m_size = 0;
};

class MetalRHITexture final : public RHITexture {
public:
    MetalRHITexture(id<MTLDevice> device, const TextureDesc& desc)
        : m_desc(desc) {
        MTLTextureDescriptor* td = [[MTLTextureDescriptor alloc] init];
        td.pixelFormat = toMTLPixelFormat(desc.format);
        td.width = desc.width;
        td.height = desc.height;
        td.depth = desc.depth;
        td.mipmapLevelCount = desc.mipLevels;
        td.arrayLength = desc.arrayLayers;
        if (desc.type == TextureType::Tex2DArray) {
            td.textureType = MTLTextureType2DArray;
        } else if (desc.type == TextureType::Tex3D) {
            td.textureType = MTLTextureType3D;
        } else if (desc.type == TextureType::Cube) {
            td.textureType = MTLTextureTypeCube;
        } else {
            td.textureType = MTLTextureType2D;
        }
        td.storageMode = MTLStorageModePrivate;

        MTLTextureUsage u = 0;
        if (hasFlag(desc.usage, TextureUsage::Sampled)) u |= MTLTextureUsageShaderRead;
        if (hasFlag(desc.usage, TextureUsage::Storage)) u |= MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
        if (hasFlag(desc.usage, TextureUsage::ColorAttachment) || hasFlag(desc.usage, TextureUsage::DepthAttachment)) {
            u |= MTLTextureUsageRenderTarget;
        }
        td.usage = u;

        m_texture = [device newTextureWithDescriptor:td];
        if (!m_texture) {
            throw std::runtime_error("Failed to create Metal texture");
        }
        m_mipViews.resize(std::max(1u, desc.mipLevels), nil);
    }

    uint32_t getWidth() const override { return m_desc.width; }
    uint32_t getHeight() const override { return m_desc.height; }
    uint32_t getMipLevels() const override { return m_desc.mipLevels; }
    uint32_t getArrayLayers() const override { return m_desc.arrayLayers; }
    Format getFormat() const override { return m_desc.format; }
    id<MTLTexture> getMTLTexture() const { return m_texture; }

    id<MTLTexture> getMipView(uint32_t mipLevel) const {
        if (m_desc.mipLevels <= 1) return m_texture;
        uint32_t clamped = std::min(mipLevel, m_desc.mipLevels - 1u);
        if (m_mipViews[clamped] != nil) return m_mipViews[clamped];
        NSUInteger slices = (m_desc.type == TextureType::Cube) ? 6 : m_desc.arrayLayers;
        id<MTLTexture> view = [m_texture newTextureViewWithPixelFormat:m_texture.pixelFormat
                                                          textureType:m_texture.textureType
                                                               levels:NSMakeRange(clamped, 1)
                                                               slices:NSMakeRange(0, slices)];
        m_mipViews[clamped] = view;
        return view;
    }

private:
    TextureDesc m_desc;
    id<MTLTexture> m_texture = nil;
    mutable std::vector<id<MTLTexture>> m_mipViews;
};

class MetalRHISampler final : public RHISampler {
public:
    MetalRHISampler(id<MTLDevice> device, const SamplerDesc& desc) {
        MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
        sd.minFilter = toMTLFilter(desc.minFilter);
        sd.magFilter = toMTLFilter(desc.magFilter);
        sd.mipFilter = (desc.minFilter == Filter::Nearest) ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
        sd.sAddressMode = toMTLAddressMode(desc.addressU);
        sd.tAddressMode = toMTLAddressMode(desc.addressV);
        sd.rAddressMode = toMTLAddressMode(desc.addressW);
        sd.maxAnisotropy = static_cast<NSUInteger>(std::max(1.0f, desc.maxAnisotropy));
        if (desc.compareEnable) {
            sd.compareFunction = MTLCompareFunctionLessEqual;
        }
        m_sampler = [device newSamplerStateWithDescriptor:sd];
    }

    id<MTLSamplerState> getMTLSampler() const { return m_sampler; }

private:
    id<MTLSamplerState> m_sampler = nil;
};

class MetalRHIPipeline final : public RHIPipeline {
public:
    static constexpr size_t MAX_TEX_SLOTS = 12;
    static constexpr size_t MAX_SSBO_SLOTS = 8;

    MetalRHIPipeline() {
        vertSsboSlots.fill(-1);
        fragSsboSlots.fill(-1);
        compSsboSlots.fill(-1);
        vertTexSlot.fill(-1);
        vertSampSlot.fill(-1);
        fragTexSlot.fill(-1);
        fragSampSlot.fill(-1);
        compTexSlot.fill(-1);
        compSampSlot.fill(-1);
    }

    bool isValid() const override {
        return isCompute ? (computeState != nil) : (renderState != nil);
    }

    bool isCompute = false;
    id<MTLRenderPipelineState> renderState = nil;
    id<MTLDepthStencilState> depthState = nil;
    MTLCullMode cullMode = MTLCullModeNone;
    MTLTriangleFillMode fillMode = MTLTriangleFillModeFill;
    float depthBiasConstant = 0.0f;
    float depthBiasSlope = 0.0f;

    int32_t vertUboSlot = -1;
    int32_t fragUboSlot = -1;
    std::array<int32_t, MAX_SSBO_SLOTS> vertSsboSlots{};
    std::array<int32_t, MAX_SSBO_SLOTS> fragSsboSlots{};
    int32_t vertPcSlot = -1;
    int32_t fragPcSlot = -1;
    int32_t fragAsSlot = -1;
    std::array<int32_t, MAX_TEX_SLOTS> vertTexSlot{};
    std::array<int32_t, MAX_TEX_SLOTS> vertSampSlot{};
    std::array<int32_t, MAX_TEX_SLOTS> fragTexSlot{};
    std::array<int32_t, MAX_TEX_SLOTS> fragSampSlot{};

    id<MTLComputePipelineState> computeState = nil;
    uint32_t localSizeX = 16;
    uint32_t localSizeY = 16;
    uint32_t localSizeZ = 1;
    int32_t compUboSlot = -1;
    std::array<int32_t, MAX_SSBO_SLOTS> compSsboSlots{};
    int32_t compPcSlot = -1;
    int32_t compAsSlot = -1;
    std::array<int32_t, MAX_TEX_SLOTS> compTexSlot{};
    std::array<int32_t, MAX_TEX_SLOTS> compSampSlot{};
};

class MetalRHIBottomLevelAS final : public RHIBottomLevelAS {
public:
    id<MTLAccelerationStructure> as = nil;
    id<MTLBuffer> scratch = nil;
    MTLPrimitiveAccelerationStructureDescriptor* desc = nil;
};

class MetalRHITopLevelAS final : public RHITopLevelAS {
public:
    id<MTLAccelerationStructure> as = nil;
    id<MTLBuffer> scratch = nil;
    id<MTLBuffer> instanceBuffer = nil;
    uint32_t maxInstances = 0;
    std::vector<id<MTLAccelerationStructure>> referencedBLASes;
};

class MetalRHICommandList final : public RHICommandList {
public:
    MetalRHICommandList(id<MTLCommandBuffer> cmdBuf, MTLRenderPassDescriptor* rpDesc, std::vector<GpuPassTiming>* passTimingsOut = nullptr)
        : m_cmdBuf(cmdBuf), m_rpDesc(rpDesc), m_passTimingsOut(passTimingsOut) {}

    ~MetalRHICommandList() override {
        endPassTimer();
        endActiveEncoders();
    }

    void beginRenderPass(const RenderPassDesc& desc) override {
        endActiveEncoders();
        MTLRenderPassDescriptor* rpd = m_rpDesc;
        bool hasOffscreenTargets = (desc.colorTargetCount > 0 || desc.colorTarget != nullptr || desc.depthTarget != nullptr);
        if (hasOffscreenTargets) {
            rpd = [MTLRenderPassDescriptor renderPassDescriptor];
            uint32_t colorCount = (desc.colorTargetCount > 0)
                ? std::min(desc.colorTargetCount, 4u)
                : ((desc.colorTarget != nullptr) ? 1u : 0u);
            for (uint32_t i = 0; i < colorCount; ++i) {
                RHITexture* target = (desc.colorTargetCount > 0) ? desc.colorTargets[i] : desc.colorTarget;
                if (!target) continue;
                const auto& mtlColor = static_cast<const MetalRHITexture&>(*target);
                rpd.colorAttachments[i].texture = mtlColor.getMTLTexture();
                rpd.colorAttachments[i].clearColor = (i == 0)
                    ? MTLClearColorMake(desc.clearColor.r, desc.clearColor.g, desc.clearColor.b, desc.clearColor.a)
                    : MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
                rpd.colorAttachments[i].loadAction = desc.clearColorEnable ? MTLLoadActionClear : MTLLoadActionLoad;
                rpd.colorAttachments[i].storeAction = MTLStoreActionStore;
            }

            if (desc.depthTarget != nullptr) {
                const auto& mtlDepth = static_cast<const MetalRHITexture&>(*desc.depthTarget);
                rpd.depthAttachment.texture = mtlDepth.getMTLTexture();
                rpd.depthAttachment.clearDepth = static_cast<double>(desc.clearDepth);
                rpd.depthAttachment.loadAction = desc.clearDepthEnable ? MTLLoadActionClear : MTLLoadActionLoad;
                rpd.depthAttachment.storeAction = MTLStoreActionStore;
            }
        } else {
            rpd.colorAttachments[0].clearColor = MTLClearColorMake(desc.clearColor.r, desc.clearColor.g, desc.clearColor.b, desc.clearColor.a);
            rpd.colorAttachments[0].loadAction = desc.clearColorEnable ? MTLLoadActionClear : MTLLoadActionLoad;
            rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
            rpd.depthAttachment.clearDepth = static_cast<double>(desc.clearDepth);
            rpd.depthAttachment.loadAction = desc.clearDepthEnable ? MTLLoadActionClear : MTLLoadActionLoad;
            rpd.depthAttachment.storeAction = MTLStoreActionDontCare;
        }

        m_renderEncoder = [m_cmdBuf renderCommandEncoderWithDescriptor:rpd];
        m_currentPipeline = nullptr;
    }

    void endRenderPass() override {
        if (m_renderEncoder) {
            [m_renderEncoder endEncoding];
            m_renderEncoder = nil;
        }
        m_currentPipeline = nullptr;
    }

    void setViewport(float x, float y, float width, float height) override {
        if (!m_renderEncoder) return;
        MTLViewport vp{
            static_cast<double>(x),
            static_cast<double>(y),
            static_cast<double>(width),
            static_cast<double>(height),
            0.0,
            1.0
        };
        [m_renderEncoder setViewport:vp];
    }

    void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) override {
        if (!m_renderEncoder) return;
        MTLScissorRect rect{
            static_cast<NSUInteger>(std::max(0, x)),
            static_cast<NSUInteger>(std::max(0, y)),
            static_cast<NSUInteger>(width),
            static_cast<NSUInteger>(height)
        };
        [m_renderEncoder setScissorRect:rect];
    }

    void bindGraphicsPipeline(const RHIPipeline& pipeline) override {
        if (!m_renderEncoder) return;
        const auto& mtlPipe = static_cast<const MetalRHIPipeline&>(pipeline);
        m_currentPipeline = &mtlPipe;
        [m_renderEncoder setRenderPipelineState:mtlPipe.renderState];
        [m_renderEncoder setDepthStencilState:mtlPipe.depthState];
        [m_renderEncoder setCullMode:mtlPipe.cullMode];
        [m_renderEncoder setTriangleFillMode:mtlPipe.fillMode];
        [m_renderEncoder setDepthBias:mtlPipe.depthBiasConstant slopeScale:mtlPipe.depthBiasSlope clamp:0.0f];
    }

    void bindComputePipeline(const RHIPipeline& pipeline) override {
        if (m_renderEncoder) {
            [m_renderEncoder endEncoding];
            m_renderEncoder = nil;
        }
        if (m_accelEncoder) {
            [m_accelEncoder endEncoding];
            m_accelEncoder = nil;
        }
        if (!m_computeEncoder) {
            m_computeEncoder = [m_cmdBuf computeCommandEncoder];
        }
        const auto& mtlPipe = static_cast<const MetalRHIPipeline&>(pipeline);
        m_currentPipeline = &mtlPipe;
        [m_computeEncoder setComputePipelineState:mtlPipe.computeState];
    }

    void bindUniformBuffer(uint32_t slot, const RHIBuffer& buffer) override {
        (void)slot;
        if (!m_currentPipeline) return;
        const auto& mtlBuf = static_cast<const MetalRHIBuffer&>(buffer);
        id<MTLBuffer> buf = mtlBuf.getMTLBuffer();
        if (m_currentPipeline->isCompute) {
            if (m_computeEncoder && m_currentPipeline->compUboSlot >= 0) {
                [m_computeEncoder setBuffer:buf offset:0 atIndex:static_cast<NSUInteger>(m_currentPipeline->compUboSlot)];
            }
        } else if (m_renderEncoder) {
            if (m_currentPipeline->vertUboSlot >= 0) {
                [m_renderEncoder setVertexBuffer:buf offset:0 atIndex:static_cast<NSUInteger>(m_currentPipeline->vertUboSlot)];
            }
            if (m_currentPipeline->fragUboSlot >= 0) {
                [m_renderEncoder setFragmentBuffer:buf offset:0 atIndex:static_cast<NSUInteger>(m_currentPipeline->fragUboSlot)];
            }
        }
    }

    void bindStorageBuffer(uint32_t slot, const RHIBuffer& buffer) override {
        if (!m_currentPipeline || slot >= MetalRHIPipeline::MAX_SSBO_SLOTS) return;
        const auto& mtlBuf = static_cast<const MetalRHIBuffer&>(buffer);
        id<MTLBuffer> buf = mtlBuf.getMTLBuffer();
        if (m_currentPipeline->isCompute) {
            if (m_computeEncoder) {
                int32_t bs = m_currentPipeline->compSsboSlots[slot];
                if (bs < 0 && slot == 0) bs = m_currentPipeline->compSsboSlots[0];
                if (bs >= 0) {
                    [m_computeEncoder setBuffer:buf offset:0 atIndex:static_cast<NSUInteger>(bs)];
                }
            }
        } else if (m_renderEncoder) {
            int32_t vs = m_currentPipeline->vertSsboSlots[slot];
            int32_t fs = m_currentPipeline->fragSsboSlots[slot];
            if (vs >= 0) {
                [m_renderEncoder setVertexBuffer:buf offset:0 atIndex:static_cast<NSUInteger>(vs)];
            }
            if (fs >= 0) {
                [m_renderEncoder setFragmentBuffer:buf offset:0 atIndex:static_cast<NSUInteger>(fs)];
            }
        }
    }

    void bindTexture(uint32_t slot, const RHITexture& texture, const RHISampler& sampler) override {
        if (!m_currentPipeline || slot >= MetalRHIPipeline::MAX_TEX_SLOTS) return;
        const auto& mtlTex = static_cast<const MetalRHITexture&>(texture);
        const auto& mtlSamp = static_cast<const MetalRHISampler&>(sampler);
        bindTextureRaw(slot, mtlTex.getMTLTexture(), mtlSamp.getMTLSampler());
    }

    void bindTextureMip(uint32_t slot, const RHITexture& texture, const RHISampler& sampler, uint32_t mipLevel) override {
        if (!m_currentPipeline || slot >= MetalRHIPipeline::MAX_TEX_SLOTS) return;
        const auto& mtlTex = static_cast<const MetalRHITexture&>(texture);
        const auto& mtlSamp = static_cast<const MetalRHISampler&>(sampler);
        bindTextureRaw(slot, mtlTex.getMipView(mipLevel), mtlSamp.getMTLSampler());
    }

    void bindStorageTexture(uint32_t slot, const RHITexture& texture) override {
        if (!m_computeEncoder || !m_currentPipeline || slot >= MetalRHIPipeline::MAX_TEX_SLOTS) return;
        const auto& mtlTex = static_cast<const MetalRHITexture&>(texture);
        int32_t ts = m_currentPipeline->compTexSlot[slot];
        if (ts >= 0) {
            [m_computeEncoder setTexture:mtlTex.getMTLTexture() atIndex:static_cast<NSUInteger>(ts)];
        }
    }

    void bindStorageTextureMip(uint32_t slot, const RHITexture& texture, uint32_t mipLevel) override {
        if (!m_computeEncoder || !m_currentPipeline || slot >= MetalRHIPipeline::MAX_TEX_SLOTS) return;
        const auto& mtlTex = static_cast<const MetalRHITexture&>(texture);
        int32_t ts = m_currentPipeline->compTexSlot[slot];
        if (ts >= 0) {
            [m_computeEncoder setTexture:mtlTex.getMipView(mipLevel) atIndex:static_cast<NSUInteger>(ts)];
        }
    }

    void bindAccelerationStructure(uint32_t slot, const RHITopLevelAS& tlas) override {
        (void)slot;
        if (!m_computeEncoder || !m_currentPipeline || m_currentPipeline->compAsSlot < 0) return;
        const auto& mtlTlas = static_cast<const MetalRHITopLevelAS&>(tlas);
        if (!mtlTlas.as) return;
        [m_computeEncoder setAccelerationStructure:mtlTlas.as
                                     atBufferIndex:static_cast<NSUInteger>(m_currentPipeline->compAsSlot)];
        for (id<MTLAccelerationStructure> blas : mtlTlas.referencedBLASes) {
            if (blas) {
                [m_computeEncoder useResource:blas usage:MTLResourceUsageRead];
            }
        }
    }

    void buildBLAS(RHIBottomLevelAS& blas, const BLASDesc& desc) override {
        if (!desc.vertexBuffer || !desc.indexBuffer) return;
        auto& mtlBlas = static_cast<MetalRHIBottomLevelAS&>(blas);
        const auto& vBuf = static_cast<const MetalRHIBuffer&>(*desc.vertexBuffer);
        const auto& iBuf = static_cast<const MetalRHIBuffer&>(*desc.indexBuffer);

        if (m_renderEncoder) { [m_renderEncoder endEncoding]; m_renderEncoder = nil; }
        if (m_computeEncoder) { [m_computeEncoder endEncoding]; m_computeEncoder = nil; }
        if (!m_accelEncoder) {
            m_accelEncoder = [m_cmdBuf accelerationStructureCommandEncoder];
        }

        auto* geom = static_cast<MTLAccelerationStructureTriangleGeometryDescriptor*>(mtlBlas.desc.geometryDescriptors[0]);
        geom.vertexBuffer = vBuf.getMTLBuffer();
        geom.vertexBufferOffset = desc.vertexOffset;
        geom.vertexStride = desc.vertexStride;
        geom.indexBuffer = iBuf.getMTLBuffer();
        geom.indexBufferOffset = desc.firstIndex * sizeof(uint32_t);
        geom.indexType = MTLIndexTypeUInt32;
        geom.triangleCount = desc.indexCount / 3;

        [m_accelEncoder buildAccelerationStructure:mtlBlas.as
                                        descriptor:mtlBlas.desc
                                     scratchBuffer:mtlBlas.scratch
                               scratchBufferOffset:0];
    }

    void buildTLAS(RHITopLevelAS& tlas, const std::vector<TLASInstance>& instances) override {
        auto& mtlTlas = static_cast<MetalRHITopLevelAS&>(tlas);
        uint32_t count = std::min(static_cast<uint32_t>(instances.size()), mtlTlas.maxInstances);
        if (count == 0) return;

        if (m_renderEncoder) { [m_renderEncoder endEncoding]; m_renderEncoder = nil; }
        if (m_computeEncoder) { [m_computeEncoder endEncoding]; m_computeEncoder = nil; }
        if (!m_accelEncoder) {
            m_accelEncoder = [m_cmdBuf accelerationStructureCommandEncoder];
        }

        auto* dst = static_cast<MTLAccelerationStructureInstanceDescriptor*>([mtlTlas.instanceBuffer contents]);
        mtlTlas.referencedBLASes.clear();
        NSMutableArray<id<MTLAccelerationStructure>>* uniqueBLASes = [NSMutableArray array];
        std::unordered_map<const void*, uint32_t> blasToIdx;

        for (uint32_t i = 0; i < count; ++i) {
            const auto& src = instances[i];
            const auto& mtlBlas = static_cast<const MetalRHIBottomLevelAS&>(*src.blas);
            const void* key = (__bridge const void*)mtlBlas.as;
            uint32_t blasIdx = 0;
            auto it = blasToIdx.find(key);
            if (it == blasToIdx.end()) {
                blasIdx = static_cast<uint32_t>(mtlTlas.referencedBLASes.size());
                blasToIdx[key] = blasIdx;
                mtlTlas.referencedBLASes.push_back(mtlBlas.as);
                [uniqueBLASes addObject:mtlBlas.as];
            } else {
                blasIdx = it->second;
            }

            MTLAccelerationStructureInstanceDescriptor d{};
            const float* m = src.transform3x4;
            d.transformationMatrix.columns[0] = MTLPackedFloat3Make(m[0], m[4], m[8]);
            d.transformationMatrix.columns[1] = MTLPackedFloat3Make(m[1], m[5], m[9]);
            d.transformationMatrix.columns[2] = MTLPackedFloat3Make(m[2], m[6], m[10]);
            d.transformationMatrix.columns[3] = MTLPackedFloat3Make(m[3], m[7], m[11]);
            d.options = MTLAccelerationStructureInstanceOptionOpaque | MTLAccelerationStructureInstanceOptionDisableTriangleCulling;
            d.mask = src.mask;
            d.intersectionFunctionTableOffset = 0;
            d.accelerationStructureIndex = blasIdx;
            dst[i] = d;
        }

        MTLInstanceAccelerationStructureDescriptor* tlasDesc = [MTLInstanceAccelerationStructureDescriptor descriptor];
        tlasDesc.instancedAccelerationStructures = uniqueBLASes;
        tlasDesc.instanceDescriptorBuffer = mtlTlas.instanceBuffer;
        tlasDesc.instanceDescriptorStride = sizeof(MTLAccelerationStructureInstanceDescriptor);
        tlasDesc.instanceCount = count;

        [m_accelEncoder buildAccelerationStructure:mtlTlas.as
                                        descriptor:tlasDesc
                                     scratchBuffer:mtlTlas.scratch
                               scratchBufferOffset:0];
    }

    void pushConstants(ShaderStage stages, const void* data, size_t size) override {
        if (!m_currentPipeline) return;
        if (m_currentPipeline->isCompute) {
            if (m_computeEncoder && m_currentPipeline->compPcSlot >= 0) {
                [m_computeEncoder setBytes:data length:static_cast<NSUInteger>(size)
                                   atIndex:static_cast<NSUInteger>(m_currentPipeline->compPcSlot)];
            }
        } else if (m_renderEncoder) {
            if (hasFlag(stages, ShaderStage::Vertex) && m_currentPipeline->vertPcSlot >= 0) {
                [m_renderEncoder setVertexBytes:data length:static_cast<NSUInteger>(size)
                                        atIndex:static_cast<NSUInteger>(m_currentPipeline->vertPcSlot)];
            }
            if (hasFlag(stages, ShaderStage::Fragment) && m_currentPipeline->fragPcSlot >= 0) {
                [m_renderEncoder setFragmentBytes:data length:static_cast<NSUInteger>(size)
                                          atIndex:static_cast<NSUInteger>(m_currentPipeline->fragPcSlot)];
            }
        }
    }

    void bindVertexBuffer(uint32_t binding, const RHIBuffer& buffer) override {
        if (!m_renderEncoder) return;
        const auto& mtlBuf = static_cast<const MetalRHIBuffer&>(buffer);
        [m_renderEncoder setVertexBuffer:mtlBuf.getMTLBuffer()
                                  offset:0
                                 atIndex:static_cast<NSUInteger>(16 + binding)];
    }

    void bindIndexBuffer(const RHIBuffer& buffer) override {
        const auto& mtlBuf = static_cast<const MetalRHIBuffer&>(buffer);
        m_boundIndexBuffer = mtlBuf.getMTLBuffer();
    }

    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex) override {
        if (!m_renderEncoder) return;
        [m_renderEncoder drawPrimitives:MTLPrimitiveTypeTriangle
                            vertexStart:static_cast<NSUInteger>(firstVertex)
                            vertexCount:static_cast<NSUInteger>(vertexCount)
                          instanceCount:static_cast<NSUInteger>(instanceCount)];
    }

    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex) override {
        if (!m_renderEncoder || !m_boundIndexBuffer) return;
        [m_renderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                    indexCount:static_cast<NSUInteger>(indexCount)
                                     indexType:MTLIndexTypeUInt32
                                   indexBuffer:m_boundIndexBuffer
                             indexBufferOffset:static_cast<NSUInteger>(firstIndex) * sizeof(uint32_t)
                                 instanceCount:static_cast<NSUInteger>(instanceCount)];
    }

    void drawIndexedIndirect(const RHIBuffer& argBuffer, size_t offset, uint32_t drawCount) override {
        if (!m_renderEncoder || !m_boundIndexBuffer) return;
        const auto& mtlArg = static_cast<const MetalRHIBuffer&>(argBuffer);
        for (uint32_t i = 0; i < drawCount; ++i) {
            [m_renderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                         indexType:MTLIndexTypeUInt32
                                       indexBuffer:m_boundIndexBuffer
                                 indexBufferOffset:0
                                    indirectBuffer:mtlArg.getMTLBuffer()
                              indirectBufferOffset:static_cast<NSUInteger>(offset + i * 20u)];
        }
    }

    void dispatch(uint32_t groupX, uint32_t groupY, uint32_t groupZ) override {
        if (!m_computeEncoder || !m_currentPipeline) return;
        MTLSize groups = MTLSizeMake(groupX, groupY, groupZ);
        MTLSize threads = MTLSizeMake(m_currentPipeline->localSizeX, m_currentPipeline->localSizeY, m_currentPipeline->localSizeZ);
        [m_computeEncoder dispatchThreadgroups:groups threadsPerThreadgroup:threads];
    }

    void dispatchIndirect(const RHIBuffer& argBuffer, size_t offset) override {
        if (!m_computeEncoder || !m_currentPipeline) return;
        const auto& mtlArg = static_cast<const MetalRHIBuffer&>(argBuffer);
        MTLSize threads = MTLSizeMake(m_currentPipeline->localSizeX, m_currentPipeline->localSizeY, m_currentPipeline->localSizeZ);
        [m_computeEncoder dispatchThreadgroupsWithIndirectBuffer:mtlArg.getMTLBuffer()
                                            indirectBufferOffset:static_cast<NSUInteger>(offset)
                                           threadsPerThreadgroup:threads];
    }

    void bufferBarrier(const RHIBuffer& buffer) override {
        (void)buffer;
        // Metal tracks resource hazards automatically across encoders/dispatches on the same command buffer.
    }

    void textureBarrier(const RHITexture& texture, TextureLayout oldLayout, TextureLayout newLayout) override {
        (void)texture; (void)oldLayout; (void)newLayout;
        if (m_computeEncoder) {
            [m_computeEncoder memoryBarrierWithScope:MTLBarrierScopeTextures];
        }
    }

    void copyTexture(const RHITexture& src, const RHITexture& dst) override {
        endActiveEncoders();
        const auto& mtlSrc = static_cast<const MetalRHITexture&>(src);
        const auto& mtlDst = static_cast<const MetalRHITexture&>(dst);
        id<MTLBlitCommandEncoder> blit = [m_cmdBuf blitCommandEncoder];
        MTLSize copySize = MTLSizeMake(
            std::min(mtlSrc.getWidth(), mtlDst.getWidth()),
            std::min(mtlSrc.getHeight(), mtlDst.getHeight()),
            1
        );
        [blit copyFromTexture:mtlSrc.getMTLTexture()
                  sourceSlice:0
                  sourceLevel:0
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:copySize
                    toTexture:mtlDst.getMTLTexture()
             destinationSlice:0
             destinationLevel:0
            destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
    }

    void generateMipmaps(RHITexture& texture) override {
        auto& mtlTex = static_cast<MetalRHITexture&>(texture);
        if (mtlTex.getMipLevels() <= 1) return;
        endActiveEncoders();
        id<MTLBlitCommandEncoder> blit = [m_cmdBuf blitCommandEncoder];
        [blit generateMipmapsForTexture:mtlTex.getMTLTexture()];
        [blit endEncoding];
    }

    void beginPassTimer(const char* name) override {
        if (!m_passTimingsOut) return;
        m_activePassName = name ? name : "Pass";
        m_passStartTime = std::chrono::steady_clock::now();
        m_passTimerActive = true;
    }

    void endPassTimer() override {
        if (!m_passTimerActive || !m_passTimingsOut) return;
        auto end = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(end - m_passStartTime).count();
        m_passTimingsOut->push_back({m_activePassName, ms});
        m_passTimerActive = false;
    }

    void endActiveEncoders() {
        if (m_renderEncoder) {
            [m_renderEncoder endEncoding];
            m_renderEncoder = nil;
        }
        if (m_computeEncoder) {
            [m_computeEncoder endEncoding];
            m_computeEncoder = nil;
        }
        if (m_accelEncoder) {
            [m_accelEncoder endEncoding];
            m_accelEncoder = nil;
        }
    }

    id<MTLCommandBuffer> getCommandBuffer() const { return m_cmdBuf; }
    id<MTLRenderCommandEncoder> getRenderEncoder() const { return m_renderEncoder; }

private:
    void bindTextureRaw(uint32_t slot, id<MTLTexture> tex, id<MTLSamplerState> samp) {
        if (m_currentPipeline->isCompute) {
            if (m_computeEncoder) {
                int32_t ts = m_currentPipeline->compTexSlot[slot];
                int32_t ss = m_currentPipeline->compSampSlot[slot];
                if (ts >= 0) [m_computeEncoder setTexture:tex atIndex:static_cast<NSUInteger>(ts)];
                if (ss >= 0) [m_computeEncoder setSamplerState:samp atIndex:static_cast<NSUInteger>(ss)];
            }
        } else if (m_renderEncoder) {
            int32_t vts = m_currentPipeline->vertTexSlot[slot];
            int32_t vss = m_currentPipeline->vertSampSlot[slot];
            if (vts >= 0) [m_renderEncoder setVertexTexture:tex atIndex:static_cast<NSUInteger>(vts)];
            if (vss >= 0) [m_renderEncoder setVertexSamplerState:samp atIndex:static_cast<NSUInteger>(vss)];
            int32_t fts = m_currentPipeline->fragTexSlot[slot];
            int32_t fss = m_currentPipeline->fragSampSlot[slot];
            if (fts >= 0) [m_renderEncoder setFragmentTexture:tex atIndex:static_cast<NSUInteger>(fts)];
            if (fss >= 0) [m_renderEncoder setFragmentSamplerState:samp atIndex:static_cast<NSUInteger>(fss)];
        }
    }

    id<MTLCommandBuffer> m_cmdBuf = nil;
    MTLRenderPassDescriptor* m_rpDesc = nil;
    id<MTLRenderCommandEncoder> m_renderEncoder = nil;
    id<MTLComputeCommandEncoder> m_computeEncoder = nil;
    id<MTLAccelerationStructureCommandEncoder> m_accelEncoder = nil;
    id<MTLBuffer> m_boundIndexBuffer = nil;
    const MetalRHIPipeline* m_currentPipeline = nullptr;
    std::vector<GpuPassTiming>* m_passTimingsOut = nullptr;
    std::string m_activePassName;
    std::chrono::steady_clock::time_point m_passStartTime{};
    bool m_passTimerActive = false;
};

} // namespace

struct MetalDevice::Impl {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> commandQueue = nil;
    CAMetalLayer* layer = nil;
    id<MTLTexture> depthTexture = nil;
    id<CAMetalDrawable> currentDrawable = nil;
    MTLRenderPassDescriptor* currentRenderPassDesc = nil;
    id<MTLCommandBuffer> currentCommandBuffer = nil;
    std::unique_ptr<MetalRHICommandList> activeCmdList;

    dispatch_semaphore_t inFlightSemaphore = nullptr;
    dispatch_semaphore_t auxSemaphore = nullptr;
    id<CAMetalDrawable> auxDrawable = nil;
    MTLRenderPassDescriptor* auxRenderPassDesc = nil;
    id<MTLCommandBuffer> auxCommandBuffer = nil;
    std::unique_ptr<MetalRHICommandList> auxCmdList;
    std::unordered_map<std::string, id<MTLLibrary>> libraryCache;

    std::atomic<double> lastGpuFrameTimeMs{0.0};
    std::vector<GpuPassTiming> currentPassTimings;
    std::vector<GpuPassTiming> lastPassTimings;
    uint32_t frameCounter = 0;
    bool framebufferResized = false;
    bool imGuiInitialized = false;

    void createDepthTexture(uint32_t w, uint32_t h) {
        if (w == 0 || h == 0) return;
        MTLTextureDescriptor* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                                                        width:w
                                                                                       height:h
                                                                                    mipmapped:NO];
        desc.usage = MTLTextureUsageRenderTarget;
        desc.storageMode = MTLStorageModePrivate;
        depthTexture = [device newTextureWithDescriptor:desc];
    }

    id<MTLLibrary> getOrCompileLibrary(const std::string& shaderName) {
        auto it = libraryCache.find(shaderName);
        if (it != libraryCache.end()) {
            return it->second;
        }
        std::string source = readMetalShaderSource(shaderName);
        NSString* nsSource = [NSString stringWithUTF8String:source.c_str()];
        MTLCompileOptions* opts = [[MTLCompileOptions alloc] init];
        if (@available(macOS 13.0, *)) {
            opts.languageVersion = MTLLanguageVersion3_0;
        }
        NSError* err = nil;
        id<MTLLibrary> lib = [device newLibraryWithSource:nsSource options:opts error:&err];
        if (!lib) {
            std::string errMsg = err ? [[err localizedDescription] UTF8String] : "Unknown MSL compile error";
            throw std::runtime_error("Failed to compile Metal shader '" + shaderName + "': " + errMsg);
        }
        libraryCache[shaderName] = lib;
        return lib;
    }
};

MetalDevice::MetalDevice(GLFWwindow* window)
    : m_impl(std::make_unique<Impl>()) {
    m_impl->device = MTLCreateSystemDefaultDevice();
    if (!m_impl->device) {
        throw std::runtime_error("Failed to create default Metal device!");
    }
    m_impl->commandQueue = [m_impl->device newCommandQueue];
    m_impl->inFlightSemaphore = dispatch_semaphore_create(MAX_FRAMES_IN_FLIGHT);
    m_impl->auxSemaphore = dispatch_semaphore_create(MAX_FRAMES_IN_FLIGHT);

    NSWindow* nsWindow = glfwGetCocoaWindow(window);
    NSView* contentView = [nsWindow contentView];
    [contentView setWantsLayer:YES];

    m_impl->layer = [CAMetalLayer layer];
    m_impl->layer.device = m_impl->device;
    m_impl->layer.pixelFormat = MTLPixelFormatBGRA8Unorm_sRGB;
    m_impl->layer.framebufferOnly = YES;
    m_impl->layer.displaySyncEnabled = YES;
    m_impl->layer.maximumDrawableCount = 3;

    int fbW = 0, fbH = 0;
    glfwGetFramebufferSize(window, &fbW, &fbH);
    m_width = static_cast<uint32_t>(std::max(1, fbW));
    m_height = static_cast<uint32_t>(std::max(1, fbH));
    m_impl->layer.contentsScale = [nsWindow backingScaleFactor];
    m_impl->layer.drawableSize = CGSizeMake(m_width, m_height);

    [contentView setLayer:m_impl->layer];
    m_impl->createDepthTexture(m_width, m_height);
}

MetalDevice::~MetalDevice() {
    waitIdle();
    shutdownImGui();
}

std::string MetalDevice::getDeviceName() const {
    return [[m_impl->device name] UTF8String];
}

bool MetalDevice::supportsHardwareRayTracing() const {
    return [m_impl->device supportsRaytracing];
}

float MetalDevice::getAspectRatio() const {
    if (m_height == 0) return 1.0f;
    return static_cast<float>(m_width) / static_cast<float>(m_height);
}

double MetalDevice::getLastGpuFrameTimeMs() const {
    return m_impl->lastGpuFrameTimeMs.load(std::memory_order_relaxed);
}

std::vector<GpuPassTiming> MetalDevice::getLastPassTimings() const {
    return m_impl->lastPassTimings;
}

void MetalDevice::onResize(GLFWwindow* window) {
    (void)window;
    m_impl->framebufferResized = true;
}

void MetalDevice::waitIdle() {
    if (!m_impl || !m_impl->commandQueue) return;
    bool frameActive = (m_impl->currentCommandBuffer != nil);
    bool auxActive = (m_impl->auxCommandBuffer != nil);
    uint32_t mainPermits = frameActive ? (MAX_FRAMES_IN_FLIGHT - 1u) : MAX_FRAMES_IN_FLIGHT;
    uint32_t auxPermits = auxActive ? (MAX_FRAMES_IN_FLIGHT - 1u) : MAX_FRAMES_IN_FLIGHT;
    if (m_impl->inFlightSemaphore && mainPermits > 0) {
        for (uint32_t i = 0; i < mainPermits; ++i) {
            dispatch_semaphore_wait(m_impl->inFlightSemaphore, DISPATCH_TIME_FOREVER);
        }
        for (uint32_t i = 0; i < mainPermits; ++i) {
            dispatch_semaphore_signal(m_impl->inFlightSemaphore);
        }
    }
    if (m_impl->auxSemaphore && auxPermits > 0) {
        for (uint32_t i = 0; i < auxPermits; ++i) {
            dispatch_semaphore_wait(m_impl->auxSemaphore, DISPATCH_TIME_FOREVER);
        }
        for (uint32_t i = 0; i < auxPermits; ++i) {
            dispatch_semaphore_signal(m_impl->auxSemaphore);
        }
    }
    id<MTLCommandBuffer> syncCmd = [m_impl->commandQueue commandBuffer];
    [syncCmd commit];
    [syncCmd waitUntilCompleted];
}

std::unique_ptr<RHIBuffer> MetalDevice::createBuffer(size_t size, BufferUsage usage, MemoryUsage memoryUsage) {
    (void)usage;
    return std::make_unique<MetalRHIBuffer>(m_impl->device, size, memoryUsage);
}

void MetalDevice::uploadBuffer(RHIBuffer& dst, const void* data, size_t size) {
    auto& mtlDst = static_cast<MetalRHIBuffer&>(dst);
    if (mtlDst.getMTLBuffer().storageMode != MTLStorageModePrivate) {
        mtlDst.copyFromHost(data, size);
        return;
    }

    id<MTLBuffer> staging = [m_impl->device newBufferWithBytes:data
                                                        length:static_cast<NSUInteger>(size)
                                                       options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cmd = [m_impl->commandQueue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [cmd blitCommandEncoder];
    [blit copyFromBuffer:staging
            sourceOffset:0
                toBuffer:mtlDst.getMTLBuffer()
       destinationOffset:0
                    size:static_cast<NSUInteger>(size)];
    [blit endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
}

std::unique_ptr<RHITexture> MetalDevice::createTexture(const TextureDesc& desc) {
    return std::make_unique<MetalRHITexture>(m_impl->device, desc);
}

void MetalDevice::uploadTexture(RHITexture& dst, const void* data, size_t size, uint32_t mipLevel, uint32_t arrayLayer) {
    auto& mtlDst = static_cast<MetalRHITexture&>(dst);
    uint32_t mw = std::max(1u, mtlDst.getWidth() >> mipLevel);
    uint32_t mh = std::max(1u, mtlDst.getHeight() >> mipLevel);
    uint32_t bytesPerRow = getFormatBytesPerRow(mtlDst.getFormat(), mw);

    id<MTLBuffer> staging = [m_impl->device newBufferWithBytes:data
                                                        length:static_cast<NSUInteger>(size)
                                                       options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cmd = [m_impl->commandQueue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [cmd blitCommandEncoder];
    [blit copyFromBuffer:staging
            sourceOffset:0
       sourceBytesPerRow:static_cast<NSUInteger>(bytesPerRow)
     sourceBytesPerImage:static_cast<NSUInteger>(size)
              sourceSize:MTLSizeMake(mw, mh, 1)
               toTexture:mtlDst.getMTLTexture()
        destinationSlice:static_cast<NSUInteger>(arrayLayer)
        destinationLevel:static_cast<NSUInteger>(mipLevel)
       destinationOrigin:MTLOriginMake(0, 0, 0)];
    [blit endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
}

std::unique_ptr<RHISampler> MetalDevice::createSampler(const SamplerDesc& desc) {
    return std::make_unique<MetalRHISampler>(m_impl->device, desc);
}

std::unique_ptr<RHIPipeline> MetalDevice::createGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    auto pipe = std::make_unique<MetalRHIPipeline>();
    pipe->isCompute = false;
    pipe->cullMode = toMTLCullMode(desc.cullMode);
    pipe->fillMode = toMTLFillMode(desc.polygonMode);
    pipe->depthBiasConstant = desc.depthBiasConstant;
    pipe->depthBiasSlope = desc.depthBiasSlope;

    id<MTLLibrary> vertLib = m_impl->getOrCompileLibrary(desc.vertexShader);
    MTLRenderPipelineDescriptor* rpd = [[MTLRenderPipelineDescriptor alloc] init];
    rpd.vertexFunction = [vertLib newFunctionWithName:@"main0"];
    if (!rpd.vertexFunction) {
        throw std::runtime_error("Failed to find main0 entry point in Metal vertex shader");
    }

    if (!desc.fragmentShader.empty() && desc.hasColor) {
        id<MTLLibrary> fragLib = m_impl->getOrCompileLibrary(desc.fragmentShader);
        rpd.fragmentFunction = [fragLib newFunctionWithName:@"main0"];
        if (!rpd.fragmentFunction) {
            throw std::runtime_error("Failed to find main0 entry point in Metal fragment shader");
        }
    }

    if (!desc.vertexAttributes.empty() || !desc.vertexBindings.empty()) {
        MTLVertexDescriptor* vd = [[MTLVertexDescriptor alloc] init];
        for (const auto& b : desc.vertexBindings) {
            NSUInteger idx = 16 + b.binding;
            vd.layouts[idx].stride = b.stride;
            vd.layouts[idx].stepFunction = (b.inputRate == VertexInputRate::Instance)
                ? MTLVertexStepFunctionPerInstance
                : MTLVertexStepFunctionPerVertex;
            vd.layouts[idx].stepRate = 1;
        }
        for (const auto& a : desc.vertexAttributes) {
            vd.attributes[a.location].format = toMTLVertexFormat(a.format);
            vd.attributes[a.location].offset = a.offset;
            vd.attributes[a.location].bufferIndex = 16 + a.binding;
        }
        rpd.vertexDescriptor = vd;
    }

    if (desc.hasColor) {
        uint32_t colorCount = std::max(1u, std::min(desc.colorAttachmentCount, 4u));
        for (uint32_t i = 0; i < colorCount; ++i) {
            Format fmt = (desc.colorAttachmentCount <= 1 && i == 0) ? desc.colorFormat : desc.colorFormats[i];
            rpd.colorAttachments[i].pixelFormat = toMTLPixelFormat(fmt);
            if (desc.blendEnable && i == 0) {
                rpd.colorAttachments[i].blendingEnabled = YES;
                rpd.colorAttachments[i].rgbBlendOperation = MTLBlendOperationAdd;
                rpd.colorAttachments[i].alphaBlendOperation = MTLBlendOperationAdd;
                rpd.colorAttachments[i].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
                rpd.colorAttachments[i].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
                rpd.colorAttachments[i].sourceAlphaBlendFactor = MTLBlendFactorOne;
                rpd.colorAttachments[i].destinationAlphaBlendFactor = MTLBlendFactorZero;
            }
        }
        Format primaryFmt = (desc.colorAttachmentCount <= 1) ? desc.colorFormat : desc.colorFormats[0];
        if (primaryFmt == Format::BGRA8_SRGB) {
            rpd.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        } else {
            rpd.depthAttachmentPixelFormat = desc.hasDepth ? toMTLPixelFormat(desc.depthFormat) : MTLPixelFormatInvalid;
        }
    } else {
        rpd.colorAttachments[0].pixelFormat = MTLPixelFormatInvalid;
        rpd.depthAttachmentPixelFormat = desc.hasDepth ? toMTLPixelFormat(desc.depthFormat) : MTLPixelFormatDepth32Float;
    }

    MTLRenderPipelineReflection* reflection = nil;
    NSError* err = nil;
    pipe->renderState = [m_impl->device newRenderPipelineStateWithDescriptor:rpd
                                                                    options:MTLPipelineOptionBindingInfo
                                                                 reflection:&reflection
                                                                      error:&err];
    if (!pipe->renderState) {
        std::string errMsg = err ? [[err localizedDescription] UTF8String] : "Unknown error";
        throw std::runtime_error("Failed to create Metal render pipeline: " + errMsg);
    }

    auto vertMap = readMetalBindingMap(desc.vertexShader);
    auto fragMap = (desc.hasColor && !desc.fragmentShader.empty()) ? readMetalBindingMap(desc.fragmentShader) : MetalBindingMap{};

    auto parseBindings = [](NSArray<id<MTLBinding>>* bindings,
                            const MetalBindingMap& bmap,
                            int32_t& uboSlot,
                            std::array<int32_t, MetalRHIPipeline::MAX_SSBO_SLOTS>& ssboSlots,
                            int32_t& pcSlot,
                            int32_t& asSlot,
                            std::array<int32_t, MetalRHIPipeline::MAX_TEX_SLOTS>& texSlots,
                            std::array<int32_t, MetalRHIPipeline::MAX_TEX_SLOTS>& sampSlots) {
        for (id<MTLBinding> b in bindings) {
            std::string name = [b.name UTF8String];
            if (b.type == MTLBindingTypeBuffer && b.index < 16) {
                if (name == "ubo" || bmap.ubo.count(name)) {
                    uboSlot = static_cast<int32_t>(b.index);
                } else if (name == "pc") {
                    pcSlot = static_cast<int32_t>(b.index);
                } else if (bmap.as.count(name)) {
                    asSlot = static_cast<int32_t>(b.index);
                } else {
                    auto sit = bmap.ssbo.find(name);
                    if (sit != bmap.ssbo.end() && sit->second < MetalRHIPipeline::MAX_SSBO_SLOTS) {
                        ssboSlots[sit->second] = static_cast<int32_t>(b.index);
                    } else if (name == "terrainSSBO" || name == "terrainBuffer") {
                        ssboSlots[0] = static_cast<int32_t>(b.index);
                    }
                }
            } else if (b.type == MTLBindingTypeInstanceAccelerationStructure) {
                asSlot = static_cast<int32_t>(b.index);
            } else if (b.type == MTLBindingTypeTexture) {
                auto it = bmap.tex.find(name);
                if (it != bmap.tex.end() && it->second < MetalRHIPipeline::MAX_TEX_SLOTS) {
                    texSlots[it->second] = static_cast<int32_t>(b.index);
                }
            } else if (b.type == MTLBindingTypeSampler) {
                const std::string suffix = "Smplr";
                if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                    name.erase(name.size() - suffix.size());
                }
                auto it = bmap.tex.find(name);
                if (it != bmap.tex.end() && it->second < MetalRHIPipeline::MAX_TEX_SLOTS) {
                    sampSlots[it->second] = static_cast<int32_t>(b.index);
                }
            }
        }
    };

    if (@available(macOS 13.0, *)) {
        parseBindings(reflection.vertexBindings, vertMap, pipe->vertUboSlot, pipe->vertSsboSlots, pipe->vertPcSlot, pipe->fragAsSlot, pipe->vertTexSlot, pipe->vertSampSlot);
        parseBindings(reflection.fragmentBindings, fragMap, pipe->fragUboSlot, pipe->fragSsboSlots, pipe->fragPcSlot, pipe->fragAsSlot, pipe->fragTexSlot, pipe->fragSampSlot);
    }

    MTLDepthStencilDescriptor* dsd = [[MTLDepthStencilDescriptor alloc] init];
    dsd.depthCompareFunction = desc.depthTestEnable ? toMTLCompareOp(desc.depthCompareOp) : MTLCompareFunctionAlways;
    dsd.depthWriteEnabled = desc.depthWriteEnable ? YES : NO;
    pipe->depthState = [m_impl->device newDepthStencilStateWithDescriptor:dsd];

    return pipe;
}

std::unique_ptr<RHIPipeline> MetalDevice::createComputePipeline(const ComputePipelineDesc& desc) {
    auto pipe = std::make_unique<MetalRHIPipeline>();
    pipe->isCompute = true;
    pipe->localSizeX = desc.localSizeX;
    pipe->localSizeY = desc.localSizeY;
    pipe->localSizeZ = desc.localSizeZ;

    id<MTLLibrary> compLib = m_impl->getOrCompileLibrary(desc.computeShader);
    id<MTLFunction> func = [compLib newFunctionWithName:@"main0"];
    if (!func) {
        throw std::runtime_error("Failed to find main0 entry point in Metal compute shader");
    }

    MTLComputePipelineDescriptor* cpd = [[MTLComputePipelineDescriptor alloc] init];
    cpd.computeFunction = func;

    MTLComputePipelineReflection* reflection = nil;
    NSError* err = nil;
    pipe->computeState = [m_impl->device newComputePipelineStateWithDescriptor:cpd
                                                                      options:MTLPipelineOptionBindingInfo
                                                                   reflection:&reflection
                                                                        error:&err];
    if (!pipe->computeState) {
        std::string errMsg = err ? [[err localizedDescription] UTF8String] : "Unknown error";
        throw std::runtime_error("Failed to create Metal compute pipeline: " + errMsg);
    }

    auto compMap = readMetalBindingMap(desc.computeShader);
    if (@available(macOS 13.0, *)) {
        for (id<MTLBinding> b in reflection.bindings) {
            std::string name = [b.name UTF8String];
            if (b.type == MTLBindingTypeBuffer) {
                if (name == "ubo" || compMap.ubo.count(name)) {
                    pipe->compUboSlot = static_cast<int32_t>(b.index);
                } else if (name == "pc") {
                    pipe->compPcSlot = static_cast<int32_t>(b.index);
                } else if (compMap.as.count(name)) {
                    pipe->compAsSlot = static_cast<int32_t>(b.index);
                } else {
                    auto sit = compMap.ssbo.find(name);
                    if (sit != compMap.ssbo.end() && sit->second < MetalRHIPipeline::MAX_SSBO_SLOTS) {
                        pipe->compSsboSlots[sit->second] = static_cast<int32_t>(b.index);
                    } else if (pipe->compSsboSlots[0] < 0) {
                        pipe->compSsboSlots[0] = static_cast<int32_t>(b.index);
                    }
                }
            } else if (b.type == MTLBindingTypeInstanceAccelerationStructure) {
                pipe->compAsSlot = static_cast<int32_t>(b.index);
            } else if (b.type == MTLBindingTypeTexture) {
                auto it = compMap.tex.find(name);
                if (it != compMap.tex.end() && it->second < MetalRHIPipeline::MAX_TEX_SLOTS) {
                    pipe->compTexSlot[it->second] = static_cast<int32_t>(b.index);
                }
            } else if (b.type == MTLBindingTypeSampler) {
                const std::string suffix = "Smplr";
                if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                    name.erase(name.size() - suffix.size());
                }
                auto it = compMap.tex.find(name);
                if (it != compMap.tex.end() && it->second < MetalRHIPipeline::MAX_TEX_SLOTS) {
                    pipe->compSampSlot[it->second] = static_cast<int32_t>(b.index);
                }
            }
        }
    }

    return pipe;
}

std::unique_ptr<RHIBottomLevelAS> MetalDevice::createBLAS(const BLASDesc& desc) {
    if (!supportsHardwareRayTracing() || !desc.vertexBuffer || !desc.indexBuffer) {
        return nullptr;
    }
    const auto& vBuf = static_cast<const MetalRHIBuffer&>(*desc.vertexBuffer);
    const auto& iBuf = static_cast<const MetalRHIBuffer&>(*desc.indexBuffer);

    MTLAccelerationStructureTriangleGeometryDescriptor* geom = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
    geom.vertexBuffer = vBuf.getMTLBuffer();
    geom.vertexBufferOffset = desc.vertexOffset;
    geom.vertexStride = desc.vertexStride;
    geom.vertexFormat = MTLAttributeFormatFloat3;
    geom.indexBuffer = iBuf.getMTLBuffer();
    geom.indexBufferOffset = desc.firstIndex * sizeof(uint32_t);
    geom.indexType = MTLIndexTypeUInt32;
    geom.triangleCount = desc.indexCount / 3;
    geom.opaque = YES;

    MTLPrimitiveAccelerationStructureDescriptor* asDesc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
    asDesc.geometryDescriptors = @[geom];
    if (desc.allowUpdate) {
        asDesc.usage = MTLAccelerationStructureUsageRefit;
    }

    MTLAccelerationStructureSizes sizes = [m_impl->device accelerationStructureSizesWithDescriptor:asDesc];
    auto blas = std::make_unique<MetalRHIBottomLevelAS>();
    blas->desc = asDesc;
    blas->as = [m_impl->device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
    blas->scratch = [m_impl->device newBufferWithLength:std::max<NSUInteger>(256, sizes.buildScratchBufferSize)
                                                options:MTLResourceStorageModePrivate];
    return blas;
}

std::unique_ptr<RHITopLevelAS> MetalDevice::createTLAS(uint32_t maxInstances) {
    if (!supportsHardwareRayTracing() || maxInstances == 0) {
        return nullptr;
    }
    MTLInstanceAccelerationStructureDescriptor* tlasDesc = [MTLInstanceAccelerationStructureDescriptor descriptor];
    tlasDesc.instanceCount = maxInstances;
    tlasDesc.instanceDescriptorStride = sizeof(MTLAccelerationStructureInstanceDescriptor);

    MTLAccelerationStructureSizes sizes = [m_impl->device accelerationStructureSizesWithDescriptor:tlasDesc];
    auto tlas = std::make_unique<MetalRHITopLevelAS>();
    tlas->maxInstances = maxInstances;
    tlas->as = [m_impl->device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
    tlas->scratch = [m_impl->device newBufferWithLength:std::max<NSUInteger>(256, sizes.buildScratchBufferSize)
                                                options:MTLResourceStorageModePrivate];
    tlas->instanceBuffer = [m_impl->device newBufferWithLength:sizeof(MTLAccelerationStructureInstanceDescriptor) * maxInstances
                                                       options:MTLResourceStorageModeShared];
    return tlas;
}

RHICommandList* MetalDevice::beginFrame(GLFWwindow* window, uint32_t& outFrameIndex) {
    int fbW = 0, fbH = 0;
    glfwGetFramebufferSize(window, &fbW, &fbH);
    if (fbW <= 0 || fbH <= 0) {
        return nullptr;
    }

    if (m_impl->framebufferResized || static_cast<uint32_t>(fbW) != m_width || static_cast<uint32_t>(fbH) != m_height) {
        m_impl->framebufferResized = false;
        m_width = static_cast<uint32_t>(fbW);
        m_height = static_cast<uint32_t>(fbH);
        m_impl->layer.contentsScale = [glfwGetCocoaWindow(window) backingScaleFactor];
        m_impl->layer.drawableSize = CGSizeMake(m_width, m_height);
        m_impl->createDepthTexture(m_width, m_height);
    }

    dispatch_semaphore_wait(m_impl->inFlightSemaphore, DISPATCH_TIME_FOREVER);

    @autoreleasepool {
        m_impl->currentDrawable = [m_impl->layer nextDrawable];
    }
    if (!m_impl->currentDrawable) {
        dispatch_semaphore_signal(m_impl->inFlightSemaphore);
        return nullptr;
    }

    m_impl->currentCommandBuffer = [m_impl->commandQueue commandBuffer];

    MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
    rpd.colorAttachments[0].texture = m_impl->currentDrawable.texture;
    rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
    rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
    rpd.depthAttachment.texture = m_impl->depthTexture;
    rpd.depthAttachment.loadAction = MTLLoadActionClear;
    rpd.depthAttachment.storeAction = MTLStoreActionDontCare;
    m_impl->currentRenderPassDesc = rpd;

    outFrameIndex = m_impl->frameCounter % MAX_FRAMES_IN_FLIGHT;
    m_impl->frameCounter++;

    m_impl->currentPassTimings.clear();
    m_impl->activeCmdList = std::make_unique<MetalRHICommandList>(m_impl->currentCommandBuffer, rpd, &m_impl->currentPassTimings);
    return m_impl->activeCmdList.get();
}

void MetalDevice::endFrame(GLFWwindow* window) {
    (void)window;
    if (m_impl->activeCmdList) {
        m_impl->activeCmdList->endPassTimer();
        m_impl->activeCmdList->endActiveEncoders();
        m_impl->activeCmdList.reset();
    }
    m_impl->lastPassTimings = std::move(m_impl->currentPassTimings);

    id<MTLCommandBuffer> cmdBuf = m_impl->currentCommandBuffer;
    id<CAMetalDrawable> drawable = m_impl->currentDrawable;
    dispatch_semaphore_t sem = m_impl->inFlightSemaphore;
    std::atomic<double>* gpuTimePtr = &m_impl->lastGpuFrameTimeMs;

    [cmdBuf addCompletedHandler:^(id<MTLCommandBuffer> completed) {
        double gpuMs = (completed.GPUEndTime - completed.GPUStartTime) * 1000.0;
        if (gpuMs >= 0.0 && gpuMs < 5000.0) {
            gpuTimePtr->store(gpuMs, std::memory_order_relaxed);
        }
        dispatch_semaphore_signal(sem);
    }];

    [cmdBuf presentDrawable:drawable];
    [cmdBuf commit];

    m_impl->currentDrawable = nil;
    m_impl->currentCommandBuffer = nil;
    m_impl->currentRenderPassDesc = nil;
}

RHICommandList* MetalDevice::beginAuxiliaryPresent(GLFWwindow* window) {
    (void)window;
    if (!m_impl || !m_impl->layer) return nullptr;

    dispatch_semaphore_wait(m_impl->auxSemaphore, DISPATCH_TIME_FOREVER);

    @autoreleasepool {
        m_impl->auxDrawable = [m_impl->layer nextDrawable];
    }
    if (!m_impl->auxDrawable) {
        dispatch_semaphore_signal(m_impl->auxSemaphore);
        return nullptr;
    }

    m_impl->auxCommandBuffer = [m_impl->commandQueue commandBuffer];
    MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
    rpd.colorAttachments[0].texture = m_impl->auxDrawable.texture;
    rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
    rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
    rpd.depthAttachment.texture = m_impl->depthTexture;
    rpd.depthAttachment.loadAction = MTLLoadActionClear;
    rpd.depthAttachment.storeAction = MTLStoreActionDontCare;
    m_impl->auxRenderPassDesc = rpd;

    m_impl->auxCmdList = std::make_unique<MetalRHICommandList>(m_impl->auxCommandBuffer, rpd, nullptr);
    return m_impl->auxCmdList.get();
}

void MetalDevice::endAuxiliaryPresent(GLFWwindow* window, double afterMinDurationSec) {
    (void)window;
    if (m_impl->auxCmdList) {
        m_impl->auxCmdList->endActiveEncoders();
        m_impl->auxCmdList.reset();
    }

    id<MTLCommandBuffer> cmdBuf = m_impl->auxCommandBuffer;
    id<CAMetalDrawable> drawable = m_impl->auxDrawable;
    dispatch_semaphore_t sem = m_impl->auxSemaphore;

    [cmdBuf addCompletedHandler:^(id<MTLCommandBuffer>) {
        dispatch_semaphore_signal(sem);
    }];

    if (afterMinDurationSec > 0.001) {
        [cmdBuf presentDrawable:drawable afterMinimumDuration:afterMinDurationSec];
    } else {
        [cmdBuf presentDrawable:drawable];
    }
    [cmdBuf commit];

    m_impl->auxDrawable = nil;
    m_impl->auxCommandBuffer = nil;
    m_impl->auxRenderPassDesc = nil;
}

void MetalDevice::executeImmediateCompute(const std::function<void(RHICommandList&)>& fn) {
    id<MTLCommandBuffer> cmdBuf = [m_impl->commandQueue commandBuffer];
    MetalRHICommandList cmdList(cmdBuf, nil);
    fn(cmdList);
    cmdList.endActiveEncoders();
    [cmdBuf commit];
    [cmdBuf waitUntilCompleted];
}

void MetalDevice::initImGui(GLFWwindow* window) {
    if (m_impl->imGuiInitialized) return;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    ImGui_ImplGlfw_InitForOther(window, true);
    ImGui_ImplMetal_Init(m_impl->device);
    m_impl->imGuiInitialized = true;
}

void MetalDevice::beginImGuiFrame() {
    if (!m_impl->currentRenderPassDesc) return;
    ImGui_ImplMetal_NewFrame(m_impl->currentRenderPassDesc);
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void MetalDevice::renderImGui(RHICommandList& cmd) {
    ImGui::Render();
    auto& mtlCmd = static_cast<MetalRHICommandList&>(cmd);
    ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), mtlCmd.getCommandBuffer(), mtlCmd.getRenderEncoder());
}

void MetalDevice::shutdownImGui() {
    if (!m_impl || !m_impl->imGuiInitialized) return;
    waitIdle();
    // Drain any pending main-queue completion blocks queued by ImGui_ImplMetal_RenderDrawData.
    while (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true) == kCFRunLoopRunHandledSource) {}
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, false);
    ImGui_ImplMetal_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    m_impl->imGuiInitialized = false;
}

} // namespace rhi
