#include "rhi/webgpu/WebGPUDevice.hpp"

#include <GLFW/glfw3.h>
#include <webgpu/webgpu.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#endif

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_wgpu.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace rhi {

namespace {

inline WGPUStringView wgpuStr(const char* s) {
    WGPUStringView v{};
    v.data = s;
    v.length = s ? WGPU_STRLEN : 0;
    return v;
}

inline WGPUStringView wgpuStr(const std::string& s) {
    WGPUStringView v{};
    v.data = s.data();
    v.length = s.size();
    return v;
}

inline size_t alignUp(size_t val, size_t alignment) {
    return (val + alignment - 1u) & ~(alignment - 1u);
}

std::string readTextFile(const std::string& path) {
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file.is_open()) {
        return {};
    }
    size_t size = static_cast<size_t>(file.tellg());
    std::string buf(size, '\0');
    file.seekg(0);
    file.read(buf.data(), static_cast<std::streamsize>(size));
    return buf;
}

std::string readShaderFile(const std::string& baseName, const char* ext) {
    const std::string rel = "shaders/" + baseName + ext;
    const std::array<std::string, 5> candidates = {
        "/" + rel,
        rel,
        "build-web/" + rel,
        baseName + ext,
        "/build-web/" + rel
    };
    for (const auto& p : candidates) {
        std::string content = readTextFile(p);
        if (!content.empty()) {
            return content;
        }
    }
    return {};
}

enum class BindingKind : uint8_t {
    UBO,
    SSBO,
    Tex,
    StorageTex,
    PC
};

struct MapEntry {
    BindingKind kind = BindingKind::UBO;
    uint32_t set = 0;
    uint32_t binding = 0;
    uint32_t sampBinding = 0;
    uint32_t slot = 0;
    bool readOnly = true;
    bool isDepth = false;
    WGPUTextureViewDimension viewDim = WGPUTextureViewDimension_2D;
    WGPUTextureFormat storageFormat = WGPUTextureFormat_RGBA16Float;
    WGPUShaderStage visibility = WGPUShaderStage_None;
};

WGPUTextureViewDimension parseViewDim(const std::string& s) {
    if (s == "2d_array") return WGPUTextureViewDimension_2DArray;
    if (s == "3d") return WGPUTextureViewDimension_3D;
    if (s == "cube") return WGPUTextureViewDimension_Cube;
    return WGPUTextureViewDimension_2D;
}

WGPUTextureFormat parseStorageFormat(const std::string& s) {
    if (s == "rgba8") return WGPUTextureFormat_RGBA8Unorm;
    if (s == "rgba16f") return WGPUTextureFormat_RGBA16Float;
    if (s == "r32f") return WGPUTextureFormat_R32Float;
    if (s == "rgba32f") return WGPUTextureFormat_RGBA32Float;
    if (s == "r16f") return WGPUTextureFormat_R16Float;
    if (s == "rg16f") return WGPUTextureFormat_RG16Float;
    return WGPUTextureFormat_RGBA16Float;
}

std::vector<MapEntry> parseWgslMap(const std::string& text, WGPUShaderStage stage) {
    std::vector<MapEntry> out;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        MapEntry e{};
        e.visibility = stage;
        if (kind == "ubo") {
            e.kind = BindingKind::UBO;
            ls >> e.set >> e.binding >> e.slot;
            out.push_back(e);
        } else if (kind == "ssbo") {
            int ro = 1;
            e.kind = BindingKind::SSBO;
            ls >> e.set >> e.binding >> e.slot >> ro;
            e.readOnly = (ro != 0);
            out.push_back(e);
        } else if (kind == "tex") {
            std::string dim;
            int isDepth = 0;
            e.kind = BindingKind::Tex;
            ls >> e.set >> e.binding >> e.sampBinding >> e.slot >> dim >> isDepth;
            e.viewDim = parseViewDim(dim);
            e.isDepth = (isDepth != 0);
            out.push_back(e);
        } else if (kind == "storage_tex") {
            std::string dim, fmt, access;
            e.kind = BindingKind::StorageTex;
            ls >> e.set >> e.binding >> e.slot >> dim >> fmt >> access;
            e.viewDim = parseViewDim(dim);
            e.storageFormat = parseStorageFormat(fmt);
            e.readOnly = (access == "read");
            out.push_back(e);
        } else if (kind == "pc") {
            e.kind = BindingKind::PC;
            ls >> e.set >> e.binding;
            out.push_back(e);
        }
    }
    return out;
}

WGPUTextureFormat toWGPUFormat(Format fmt) {
    switch (fmt) {
        case Format::RGBA8_UNORM:    return WGPUTextureFormat_RGBA8Unorm;
        case Format::RGBA8_SRGB:     return WGPUTextureFormat_RGBA8UnormSrgb;
        case Format::BGRA8_SRGB:     return WGPUTextureFormat_BGRA8UnormSrgb;
        case Format::RGB10A2_UNORM:  return WGPUTextureFormat_RGB10A2Unorm;
        case Format::RGBA16F:        return WGPUTextureFormat_RGBA16Float;
        case Format::R16F:           return WGPUTextureFormat_R16Float;
        case Format::RG16F:          return WGPUTextureFormat_RG16Float;
        case Format::R8_UNORM:       return WGPUTextureFormat_R8Unorm;
        case Format::D32F:           return WGPUTextureFormat_Depth32Float;
        case Format::R32F:           return WGPUTextureFormat_R32Float;
        case Format::RG32F:          return WGPUTextureFormat_RG32Float;
        case Format::RGBA32F:        return WGPUTextureFormat_RGBA32Float;
        case Format::BC7_UNORM:      return WGPUTextureFormat_BC7RGBAUnorm;
        case Format::BC7_SRGB:       return WGPUTextureFormat_BC7RGBAUnormSrgb;
        case Format::BC5_UNORM:      return WGPUTextureFormat_BC5RGUnorm;
        case Format::ASTC_4x4_UNORM: return WGPUTextureFormat_ASTC4x4Unorm;
        case Format::ASTC_4x4_SRGB:  return WGPUTextureFormat_ASTC4x4UnormSrgb;
        default:                     return WGPUTextureFormat_RGBA16Float;
    }
}

WGPUTextureFormat toSrgbVariant(WGPUTextureFormat fmt) {
    if (fmt == WGPUTextureFormat_BGRA8Unorm || fmt == WGPUTextureFormat_BGRA8UnormSrgb) {
        return WGPUTextureFormat_BGRA8UnormSrgb;
    }
    if (fmt == WGPUTextureFormat_RGBA8Unorm || fmt == WGPUTextureFormat_RGBA8UnormSrgb) {
        return WGPUTextureFormat_RGBA8UnormSrgb;
    }
    return fmt;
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

WGPUFilterMode toWGPUFilter(Filter f) {
    return (f == Filter::Nearest) ? WGPUFilterMode_Nearest : WGPUFilterMode_Linear;
}

WGPUMipmapFilterMode toWGPUMipFilter(Filter f) {
    return (f == Filter::Nearest) ? WGPUMipmapFilterMode_Nearest : WGPUMipmapFilterMode_Linear;
}

WGPUAddressMode toWGPUAddressMode(AddressMode m) {
    return (m == AddressMode::Repeat) ? WGPUAddressMode_Repeat : WGPUAddressMode_ClampToEdge;
}

WGPUVertexFormat toWGPUVertexFormat(Format fmt) {
    switch (fmt) {
        case Format::R32F:        return WGPUVertexFormat_Float32;
        case Format::RG32F:       return WGPUVertexFormat_Float32x2;
        case Format::RGB32F:      return WGPUVertexFormat_Float32x3;
        case Format::RGBA32F:     return WGPUVertexFormat_Float32x4;
        case Format::RGBA8_UNORM: return WGPUVertexFormat_Unorm8x4;
        default:                  return WGPUVertexFormat_Float32x4;
    }
}

WGPUCullMode toWGPUCullMode(CullMode mode) {
    switch (mode) {
        case CullMode::None:  return WGPUCullMode_None;
        case CullMode::Back:  return WGPUCullMode_Back;
        case CullMode::Front: return WGPUCullMode_Front;
    }
    return WGPUCullMode_None;
}

WGPUCompareFunction toWGPUCompare(CompareOp op) {
    switch (op) {
        case CompareOp::Less:        return WGPUCompareFunction_Less;
        case CompareOp::LessOrEqual: return WGPUCompareFunction_LessEqual;
        case CompareOp::Greater:     return WGPUCompareFunction_Greater;
        case CompareOp::Always:      return WGPUCompareFunction_Always;
    }
    return WGPUCompareFunction_LessEqual;
}

class WebGPURHIBuffer final : public RHIBuffer {
public:
    WebGPURHIBuffer(WGPUDevice device, WGPUQueue queue, size_t size, BufferUsage usage, MemoryUsage memUsage)
        : m_queue(queue), m_requestedSize(size), m_memUsage(memUsage) {
        size_t align = hasFlag(usage, BufferUsage::Uniform) ? 16u : 4u;
        m_gpuSize = std::max(align, alignUp(size, align));

        WGPUBufferUsage wgpuUsage = WGPUBufferUsage_CopyDst;
        if (hasFlag(usage, BufferUsage::Vertex))      wgpuUsage |= WGPUBufferUsage_Vertex;
        if (hasFlag(usage, BufferUsage::Index))       wgpuUsage |= WGPUBufferUsage_Index;
        if (hasFlag(usage, BufferUsage::Uniform))     wgpuUsage |= WGPUBufferUsage_Uniform;
        if (hasFlag(usage, BufferUsage::Storage))     wgpuUsage |= WGPUBufferUsage_Storage;
        if (hasFlag(usage, BufferUsage::Indirect))    wgpuUsage |= WGPUBufferUsage_Indirect;
        if (hasFlag(usage, BufferUsage::TransferSrc)) wgpuUsage |= WGPUBufferUsage_CopySrc;

        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = m_gpuSize;
        desc.usage = wgpuUsage;
        desc.mappedAtCreation = WGPU_FALSE;
        m_buffer = wgpuDeviceCreateBuffer(device, &desc);
        if (!m_buffer) {
            throw std::runtime_error("Failed to create WebGPU buffer");
        }

        if (m_memUsage == MemoryUsage::CpuToGpu) {
            m_cpuStaging.resize(m_gpuSize, 0);
        }
    }

    ~WebGPURHIBuffer() override {
        if (m_buffer) {
            wgpuBufferRelease(m_buffer);
            m_buffer = nullptr;
        }
    }

    void* map() override {
        if (m_memUsage != MemoryUsage::CpuToGpu) return nullptr;
        return m_cpuStaging.data();
    }

    void unmap() override {
        if (m_memUsage != MemoryUsage::CpuToGpu || m_cpuStaging.empty()) return;
        wgpuQueueWriteBuffer(m_queue, m_buffer, 0, m_cpuStaging.data(), m_gpuSize);
    }

    void copyFromHost(const void* data, size_t size) override {
        if (size > m_gpuSize) {
            throw std::runtime_error("WebGPURHIBuffer::copyFromHost: size exceeds capacity");
        }
        if (m_memUsage == MemoryUsage::CpuToGpu && !m_cpuStaging.empty()) {
            std::memcpy(m_cpuStaging.data(), data, size);
            size_t writeSize = alignUp(size, 4u);
            writeSize = std::min(writeSize, m_gpuSize);
            wgpuQueueWriteBuffer(m_queue, m_buffer, 0, m_cpuStaging.data(), writeSize);
        } else {
            size_t alignedSize = alignUp(size, 4u);
            if (alignedSize == size) {
                wgpuQueueWriteBuffer(m_queue, m_buffer, 0, data, size);
            } else {
                std::vector<uint8_t> tmp(alignedSize, 0);
                std::memcpy(tmp.data(), data, size);
                wgpuQueueWriteBuffer(m_queue, m_buffer, 0, tmp.data(), alignedSize);
            }
        }
    }

    size_t getSize() const override { return m_requestedSize; }
    size_t getGpuSize() const { return m_gpuSize; }
    WGPUBuffer getWGPUBuffer() const { return m_buffer; }

private:
    WGPUQueue m_queue = nullptr;
    WGPUBuffer m_buffer = nullptr;
    size_t m_requestedSize = 0;
    size_t m_gpuSize = 0;
    MemoryUsage m_memUsage = MemoryUsage::GpuOnly;
    std::vector<uint8_t> m_cpuStaging;
};

class WebGPURHITexture final : public RHITexture {
public:
    WebGPURHITexture(WGPUDevice device, const TextureDesc& desc)
        : m_desc(desc) {
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.format = toWGPUFormat(desc.format);
        td.size.width = std::max(1u, desc.width);
        td.size.height = std::max(1u, desc.height);
        td.mipLevelCount = std::max(1u, desc.mipLevels);
        td.sampleCount = 1;

        if (desc.type == TextureType::Tex3D) {
            td.dimension = WGPUTextureDimension_3D;
            td.size.depthOrArrayLayers = std::max(1u, desc.depth);
            m_viewDim = WGPUTextureViewDimension_3D;
        } else if (desc.type == TextureType::Tex2DArray) {
            td.dimension = WGPUTextureDimension_2D;
            td.size.depthOrArrayLayers = std::max(1u, desc.arrayLayers);
            m_viewDim = WGPUTextureViewDimension_2DArray;
        } else if (desc.type == TextureType::Cube) {
            td.dimension = WGPUTextureDimension_2D;
            td.size.depthOrArrayLayers = 6u;
            m_viewDim = WGPUTextureViewDimension_Cube;
        } else {
            td.dimension = WGPUTextureDimension_2D;
            td.size.depthOrArrayLayers = 1u;
            m_viewDim = WGPUTextureViewDimension_2D;
        }

        WGPUTextureUsage usage = WGPUTextureUsage_None;
        if (hasFlag(desc.usage, TextureUsage::Sampled))         usage |= WGPUTextureUsage_TextureBinding;
        if (hasFlag(desc.usage, TextureUsage::Storage))         usage |= WGPUTextureUsage_StorageBinding;
        if (hasFlag(desc.usage, TextureUsage::ColorAttachment)) usage |= WGPUTextureUsage_RenderAttachment;
        if (hasFlag(desc.usage, TextureUsage::DepthAttachment)) usage |= WGPUTextureUsage_RenderAttachment;
        if (hasFlag(desc.usage, TextureUsage::TransferSrc))     usage |= WGPUTextureUsage_CopySrc;
        if (hasFlag(desc.usage, TextureUsage::TransferDst))     usage |= WGPUTextureUsage_CopyDst;
        // WebGPU allows TransferSrc/Dst when needed by renderer copies/uploads
        if (desc.format == Format::D32F && hasFlag(desc.usage, TextureUsage::Sampled)) {
            usage |= WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst;
        }
        td.usage = usage;

        m_texture = wgpuDeviceCreateTexture(device, &td);
        if (!m_texture) {
            throw std::runtime_error("Failed to create WebGPU texture");
        }

        WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        vd.format = td.format;
        vd.dimension = m_viewDim;
        vd.baseMipLevel = 0;
        vd.mipLevelCount = td.mipLevelCount;
        vd.baseArrayLayer = 0;
        vd.arrayLayerCount = (desc.type == TextureType::Tex3D) ? 1u : td.size.depthOrArrayLayers;
        vd.aspect = (desc.format == Format::D32F) ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
        m_defaultView = wgpuTextureCreateView(m_texture, &vd);

        m_mipViews.resize(td.mipLevelCount, nullptr);
    }

    ~WebGPURHITexture() override {
        for (auto* v : m_mipViews) {
            if (v) wgpuTextureViewRelease(v);
        }
        if (m_defaultView) {
            wgpuTextureViewRelease(m_defaultView);
        }
        if (m_texture) {
            wgpuTextureDestroy(m_texture);
            wgpuTextureRelease(m_texture);
        }
    }

    uint32_t getWidth() const override { return m_desc.width; }
    uint32_t getHeight() const override { return m_desc.height; }
    uint32_t getMipLevels() const override { return std::max(1u, m_desc.mipLevels); }
    uint32_t getArrayLayers() const override { return std::max(1u, m_desc.arrayLayers); }
    Format getFormat() const override { return m_desc.format; }

    WGPUTexture getWGPUTexture() const { return m_texture; }
    WGPUTextureView getDefaultView() const { return m_defaultView; }
    WGPUTextureViewDimension getViewDimension() const { return m_viewDim; }
    bool isDepth() const { return m_desc.format == Format::D32F; }

    WGPUTextureView getMipView(uint32_t mipLevel) const {
        if (getMipLevels() <= 1u) return m_defaultView;
        uint32_t clamped = std::min(mipLevel, getMipLevels() - 1u);
        if (m_mipViews[clamped]) return m_mipViews[clamped];

        WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        vd.format = toWGPUFormat(m_desc.format);
        vd.dimension = m_viewDim;
        vd.baseMipLevel = clamped;
        vd.mipLevelCount = 1u;
        vd.baseArrayLayer = 0;
        vd.arrayLayerCount = (m_desc.type == TextureType::Cube)
            ? 6u
            : ((m_desc.type == TextureType::Tex3D) ? 1u : getArrayLayers());
        vd.aspect = (m_desc.format == Format::D32F) ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
        m_mipViews[clamped] = wgpuTextureCreateView(m_texture, &vd);
        return m_mipViews[clamped];
    }

private:
    TextureDesc m_desc;
    WGPUTexture m_texture = nullptr;
    WGPUTextureView m_defaultView = nullptr;
    WGPUTextureViewDimension m_viewDim = WGPUTextureViewDimension_2D;
    mutable std::vector<WGPUTextureView> m_mipViews;
};

class WebGPURHISampler final : public RHISampler {
public:
    WebGPURHISampler(WGPUDevice device, const SamplerDesc& desc) {
        WGPUSamplerDescriptor sd = WGPU_SAMPLER_DESCRIPTOR_INIT;
        sd.minFilter = toWGPUFilter(desc.minFilter);
        sd.magFilter = toWGPUFilter(desc.magFilter);
        sd.mipmapFilter = toWGPUMipFilter(desc.minFilter);
        sd.addressModeU = toWGPUAddressMode(desc.addressU);
        sd.addressModeV = toWGPUAddressMode(desc.addressV);
        sd.addressModeW = toWGPUAddressMode(desc.addressW);
        // WebGPU mandates anisotropy == 1 unless all filters are Linear
        if (desc.minFilter == Filter::Linear && desc.magFilter == Filter::Linear) {
            sd.maxAnisotropy = static_cast<uint16_t>(std::clamp(desc.maxAnisotropy, 1.0f, 16.0f));
        } else {
            sd.maxAnisotropy = 1u;
        }
        if (desc.compareEnable) {
            sd.compare = WGPUCompareFunction_LessEqual;
        }
        m_isNearest = (desc.minFilter == Filter::Nearest && desc.magFilter == Filter::Nearest);
        m_sampler = wgpuDeviceCreateSampler(device, &sd);
        if (!m_sampler) {
            throw std::runtime_error("Failed to create WebGPU sampler");
        }
    }

    ~WebGPURHISampler() override {
        if (m_sampler) wgpuSamplerRelease(m_sampler);
    }

    WGPUSampler getWGPUSampler() const { return m_sampler; }
    bool isNearest() const { return m_isNearest; }

private:
    WGPUSampler m_sampler = nullptr;
    bool m_isNearest = false;
};

struct GroupLayoutInfo {
    WGPUBindGroupLayout layout = nullptr;
    std::vector<MapEntry> entries;
    bool hasDynamicPC = false;
};

class WebGPURHIPipeline final : public RHIPipeline {
public:
    ~WebGPURHIPipeline() override {
        if (renderPipeline) wgpuRenderPipelineRelease(renderPipeline);
        if (computePipeline) wgpuComputePipelineRelease(computePipeline);
        if (pipelineLayout) wgpuPipelineLayoutRelease(pipelineLayout);
        for (auto& g : groups) {
            if (g.layout && g.layout != sharedEmptyLayout) {
                wgpuBindGroupLayoutRelease(g.layout);
            }
        }
    }

    bool isValid() const override {
        return isCompute ? (computePipeline != nullptr) : (renderPipeline != nullptr);
    }

    bool isCompute = false;
    WGPURenderPipeline renderPipeline = nullptr;
    WGPUComputePipeline computePipeline = nullptr;
    WGPUPipelineLayout pipelineLayout = nullptr;
    WGPUBindGroupLayout sharedEmptyLayout = nullptr;
    std::vector<GroupLayoutInfo> groups;
};

struct PushConstantRing {
    WGPUBuffer buffer = nullptr;
    size_t capacity = 2u * 1024u * 1024u;
    size_t offset = 0;

    static constexpr size_t ALIGN = 256u;
    static constexpr size_t MAX_PC_SIZE = 256u;

    void init(WGPUDevice device) {
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = capacity;
        desc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        buffer = wgpuDeviceCreateBuffer(device, &desc);
    }

    void destroy() {
        if (buffer) {
            wgpuBufferRelease(buffer);
            buffer = nullptr;
        }
    }

    void reset() {
        offset = 0;
    }

    uint32_t write(WGPUQueue queue, const void* data, size_t size) {
        if (offset + ALIGN > capacity) {
            offset = 0;
        }
        uint32_t dynOffset = static_cast<uint32_t>(offset);
        std::array<uint8_t, MAX_PC_SIZE> padded{};
        size_t copyBytes = std::min(size, MAX_PC_SIZE);
        if (data && copyBytes > 0) {
            std::memcpy(padded.data(), data, copyBytes);
        }
        wgpuQueueWriteBuffer(queue, buffer, dynOffset, padded.data(), MAX_PC_SIZE);
        offset += ALIGN;
        return dynOffset;
    }
};

struct BindGroupCacheKey {
    WGPUBindGroupLayout layout = nullptr;
    std::array<uint64_t, 24> words{};
    size_t count = 0;

    bool operator==(const BindGroupCacheKey& o) const {
        if (layout != o.layout || count != o.count) return false;
        for (size_t i = 0; i < count; ++i) {
            if (words[i] != o.words[i]) return false;
        }
        return true;
    }
};

struct BindGroupCacheKeyHash {
    size_t operator()(const BindGroupCacheKey& k) const {
        size_t h = reinterpret_cast<size_t>(k.layout);
        for (size_t i = 0; i < k.count; ++i) {
            h ^= std::hash<uint64_t>{}(k.words[i]) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        }
        return h;
    }
};

class WebGPURHICommandList final : public RHICommandList {
public:
    static constexpr size_t MAX_SLOTS = 16;

    WebGPURHICommandList(
        WGPUDevice device,
        WGPUQueue queue,
        WGPUCommandEncoder encoder,
        WGPUTextureView swapchainView,
        PushConstantRing* pcRing,
        WGPUBindGroup emptyBindGroup,
        WGPUSampler nearestFallbackSampler,
        std::unordered_map<BindGroupCacheKey, WGPUBindGroup, BindGroupCacheKeyHash>* bgCache,
        std::vector<GpuPassTiming>* passTimingsOut = nullptr
    ) : m_device(device),
        m_queue(queue),
        m_encoder(encoder),
        m_swapchainView(swapchainView),
        m_pcRing(pcRing),
        m_emptyBindGroup(emptyBindGroup),
        m_nearestFallbackSampler(nearestFallbackSampler),
        m_bgCache(bgCache),
        m_passTimingsOut(passTimingsOut) {
        m_texMip.fill(UINT32_MAX);
        m_storageTexMip.fill(UINT32_MAX);
    }

    ~WebGPURHICommandList() override {
        endPassTimer();
        endActivePasses();
    }

    void beginRenderPass(const RenderPassDesc& desc) override {
        endActivePasses();

        std::array<WGPURenderPassColorAttachment, 4> colorAtts{};
        uint32_t colorCount = 0;
        WGPURenderPassDepthStencilAttachment depthAtt = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        bool hasDepth = false;

        bool hasOffscreen = (desc.colorTargetCount > 0 || desc.colorTarget != nullptr || desc.depthTarget != nullptr);
        if (hasOffscreen) {
            uint32_t requestedCount = (desc.colorTargetCount > 0)
                ? std::min(desc.colorTargetCount, 4u)
                : ((desc.colorTarget != nullptr) ? 1u : 0u);
            for (uint32_t i = 0; i < requestedCount; ++i) {
                RHITexture* target = (desc.colorTargetCount > 0) ? desc.colorTargets[i] : desc.colorTarget;
                if (!target) continue;
                const auto& wt = static_cast<const WebGPURHITexture&>(*target);
                auto& att = colorAtts[colorCount++];
                att = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                att.view = wt.getDefaultView();
                att.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
                att.loadOp = desc.clearColorEnable ? WGPULoadOp_Clear : WGPULoadOp_Load;
                att.storeOp = WGPUStoreOp_Store;
                att.clearValue = (i == 0)
                    ? WGPUColor{desc.clearColor.r, desc.clearColor.g, desc.clearColor.b, desc.clearColor.a}
                    : WGPUColor{0.0, 0.0, 0.0, 0.0};
            }
            if (desc.depthTarget != nullptr) {
                const auto& wd = static_cast<const WebGPURHITexture&>(*desc.depthTarget);
                depthAtt.view = wd.getDefaultView();
                depthAtt.depthLoadOp = desc.clearDepthEnable ? WGPULoadOp_Clear : WGPULoadOp_Load;
                depthAtt.depthStoreOp = WGPUStoreOp_Store;
                depthAtt.depthClearValue = desc.clearDepth;
                depthAtt.depthReadOnly = WGPU_FALSE;
                hasDepth = true;
            }
        } else {
            auto& att = colorAtts[0];
            att = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            att.view = m_swapchainView;
            att.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
            att.loadOp = desc.clearColorEnable ? WGPULoadOp_Clear : WGPULoadOp_Load;
            att.storeOp = WGPUStoreOp_Store;
            att.clearValue = WGPUColor{desc.clearColor.r, desc.clearColor.g, desc.clearColor.b, desc.clearColor.a};
            colorCount = 1u;
        }

        WGPURenderPassDescriptor rpd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rpd.colorAttachmentCount = colorCount;
        rpd.colorAttachments = colorCount > 0 ? colorAtts.data() : nullptr;
        rpd.depthStencilAttachment = hasDepth ? &depthAtt : nullptr;

        m_renderPass = wgpuCommandEncoderBeginRenderPass(m_encoder, &rpd);
        m_currentPipeline = nullptr;
        m_dirtyBindings = true;
    }

    void endRenderPass() override {
        if (m_renderPass) {
            wgpuRenderPassEncoderEnd(m_renderPass);
            wgpuRenderPassEncoderRelease(m_renderPass);
            m_renderPass = nullptr;
        }
        m_currentPipeline = nullptr;
    }

    void setViewport(float x, float y, float width, float height) override {
        if (!m_renderPass) return;
        wgpuRenderPassEncoderSetViewport(m_renderPass, x, y, std::max(1.0f, width), std::max(1.0f, height), 0.0f, 1.0f);
    }

    void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) override {
        if (!m_renderPass) return;
        wgpuRenderPassEncoderSetScissorRect(
            m_renderPass,
            static_cast<uint32_t>(std::max(0, x)),
            static_cast<uint32_t>(std::max(0, y)),
            std::max(1u, width),
            std::max(1u, height)
        );
    }

    void bindGraphicsPipeline(const RHIPipeline& pipeline) override {
        if (!m_renderPass) return;
        const auto& wp = static_cast<const WebGPURHIPipeline&>(pipeline);
        m_currentPipeline = &wp;
        wgpuRenderPassEncoderSetPipeline(m_renderPass, wp.renderPipeline);
        m_dirtyBindings = true;
    }

    void bindComputePipeline(const RHIPipeline& pipeline) override {
        if (m_renderPass) {
            endRenderPass();
        }
        if (!m_computePass) {
            WGPUComputePassDescriptor cpd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
            m_computePass = wgpuCommandEncoderBeginComputePass(m_encoder, &cpd);
        }
        const auto& wp = static_cast<const WebGPURHIPipeline&>(pipeline);
        m_currentPipeline = &wp;
        wgpuComputePassEncoderSetPipeline(m_computePass, wp.computePipeline);
        m_dirtyBindings = true;
    }

    void bindUniformBuffer(uint32_t slot, const RHIBuffer& buffer) override {
        if (slot >= MAX_SLOTS) return;
        m_ubo[slot] = &static_cast<const WebGPURHIBuffer&>(buffer);
        m_dirtyBindings = true;
    }

    void bindStorageBuffer(uint32_t slot, const RHIBuffer& buffer) override {
        if (slot >= MAX_SLOTS) return;
        m_ssbo[slot] = &static_cast<const WebGPURHIBuffer&>(buffer);
        m_dirtyBindings = true;
    }

    void bindTexture(uint32_t slot, const RHITexture& texture, const RHISampler& sampler) override {
        if (slot >= MAX_SLOTS) return;
        m_tex[slot] = &static_cast<const WebGPURHITexture&>(texture);
        m_texMip[slot] = UINT32_MAX;
        m_samp[slot] = &static_cast<const WebGPURHISampler&>(sampler);
        m_dirtyBindings = true;
    }

    void bindTextureMip(uint32_t slot, const RHITexture& texture, const RHISampler& sampler, uint32_t mipLevel) override {
        if (slot >= MAX_SLOTS) return;
        m_tex[slot] = &static_cast<const WebGPURHITexture&>(texture);
        m_texMip[slot] = mipLevel;
        m_samp[slot] = &static_cast<const WebGPURHISampler&>(sampler);
        m_dirtyBindings = true;
    }

    void bindStorageTexture(uint32_t slot, const RHITexture& texture) override {
        if (slot >= MAX_SLOTS) return;
        m_storageTex[slot] = &static_cast<const WebGPURHITexture&>(texture);
        m_storageTexMip[slot] = UINT32_MAX;
        m_dirtyBindings = true;
    }

    void bindStorageTextureMip(uint32_t slot, const RHITexture& texture, uint32_t mipLevel) override {
        if (slot >= MAX_SLOTS) return;
        m_storageTex[slot] = &static_cast<const WebGPURHITexture&>(texture);
        m_storageTexMip[slot] = mipLevel;
        m_dirtyBindings = true;
    }

    void pushConstants(ShaderStage stages, const void* data, size_t size) override {
        (void)stages;
        if (!m_pcRing) return;
        m_currentPcOffset = m_pcRing->write(m_queue, data, size);
        m_dirtyBindings = true;
    }

    void bindVertexBuffer(uint32_t binding, const RHIBuffer& buffer) override {
        if (!m_renderPass) return;
        const auto& wb = static_cast<const WebGPURHIBuffer&>(buffer);
        wgpuRenderPassEncoderSetVertexBuffer(m_renderPass, binding, wb.getWGPUBuffer(), 0, wb.getGpuSize());
    }

    void bindIndexBuffer(const RHIBuffer& buffer) override {
        if (!m_renderPass) return;
        const auto& wb = static_cast<const WebGPURHIBuffer&>(buffer);
        wgpuRenderPassEncoderSetIndexBuffer(m_renderPass, wb.getWGPUBuffer(), WGPUIndexFormat_Uint32, 0, wb.getGpuSize());
    }

    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex) override {
        if (!m_renderPass || !m_currentPipeline) return;
        flushBindGroups(false);
        wgpuRenderPassEncoderDraw(m_renderPass, vertexCount, instanceCount, firstVertex, 0);
    }

    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex) override {
        if (!m_renderPass || !m_currentPipeline) return;
        flushBindGroups(false);
        wgpuRenderPassEncoderDrawIndexed(m_renderPass, indexCount, instanceCount, firstIndex, 0, 0);
    }

    void drawIndexedIndirect(const RHIBuffer& argBuffer, size_t offset, uint32_t drawCount) override {
        if (!m_renderPass || !m_currentPipeline) return;
        flushBindGroups(false);
        const auto& wb = static_cast<const WebGPURHIBuffer&>(argBuffer);
        for (uint32_t i = 0; i < drawCount; ++i) {
            wgpuRenderPassEncoderDrawIndexedIndirect(m_renderPass, wb.getWGPUBuffer(), offset + i * 20u);
        }
    }

    void dispatch(uint32_t groupX, uint32_t groupY, uint32_t groupZ) override {
        if (!m_currentPipeline) return;
        if (!m_computePass) {
            WGPUComputePassDescriptor cpd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
            m_computePass = wgpuCommandEncoderBeginComputePass(m_encoder, &cpd);
            wgpuComputePassEncoderSetPipeline(m_computePass, m_currentPipeline->computePipeline);
            m_dirtyBindings = true;
        }
        flushBindGroups(true);
        wgpuComputePassEncoderDispatchWorkgroups(m_computePass, groupX, groupY, groupZ);
    }

    void dispatchIndirect(const RHIBuffer& argBuffer, size_t offset) override {
        if (!m_currentPipeline) return;
        if (!m_computePass) {
            WGPUComputePassDescriptor cpd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
            m_computePass = wgpuCommandEncoderBeginComputePass(m_encoder, &cpd);
            wgpuComputePassEncoderSetPipeline(m_computePass, m_currentPipeline->computePipeline);
            m_dirtyBindings = true;
        }
        flushBindGroups(true);
        const auto& wb = static_cast<const WebGPURHIBuffer&>(argBuffer);
        wgpuComputePassEncoderDispatchWorkgroupsIndirect(m_computePass, wb.getWGPUBuffer(), offset);
    }

    void bufferBarrier(const RHIBuffer& buffer) override {
        (void)buffer;
        // End compute pass so subsequent compute reads/draws observe updated storage buffers cleanly
        if (m_computePass) {
            endComputePass();
        }
    }

    void textureBarrier(const RHITexture& texture, TextureLayout oldLayout, TextureLayout newLayout) override {
        (void)texture; (void)oldLayout; (void)newLayout;
        // WebGPU scopes storage texture read/write hazards per compute pass.
        if (m_computePass) {
            endComputePass();
        }
    }

    void copyTexture(const RHITexture& src, const RHITexture& dst) override {
        endActivePasses();
        const auto& ws = static_cast<const WebGPURHITexture&>(src);
        const auto& wd = static_cast<const WebGPURHITexture&>(dst);
        WGPUTexelCopyTextureInfo sInfo = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        sInfo.texture = ws.getWGPUTexture();
        sInfo.mipLevel = 0;
        sInfo.origin = {0, 0, 0};
        sInfo.aspect = ws.isDepth() ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;

        WGPUTexelCopyTextureInfo dInfo = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dInfo.texture = wd.getWGPUTexture();
        dInfo.mipLevel = 0;
        dInfo.origin = {0, 0, 0};
        dInfo.aspect = wd.isDepth() ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;

        WGPUExtent3D copySize = {
            std::min(ws.getWidth(), wd.getWidth()),
            std::min(ws.getHeight(), wd.getHeight()),
            1u
        };
        wgpuCommandEncoderCopyTextureToTexture(m_encoder, &sInfo, &dInfo, &copySize);
    }

    void generateMipmaps(RHITexture& texture) override {
        (void)texture;
        // StrataEngine uses compute Toksvig mip generation for material arrays.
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

    void endActivePasses() {
        endRenderPass();
        endComputePass();
    }

    WGPURenderPassEncoder getRenderPassEncoder() const { return m_renderPass; }
    WGPUCommandEncoder getCommandEncoder() const { return m_encoder; }

private:
    void endComputePass() {
        if (m_computePass) {
            wgpuComputePassEncoderEnd(m_computePass);
            wgpuComputePassEncoderRelease(m_computePass);
            m_computePass = nullptr;
        }
    }

    void flushBindGroups(bool isCompute) {
        if (!m_currentPipeline) return;
        const auto& groups = m_currentPipeline->groups;
        for (uint32_t gIdx = 0; gIdx < static_cast<uint32_t>(groups.size()); ++gIdx) {
            const auto& g = groups[gIdx];
            if (g.entries.empty()) {
                if (isCompute) {
                    wgpuComputePassEncoderSetBindGroup(m_computePass, gIdx, m_emptyBindGroup, 0, nullptr);
                } else {
                    wgpuRenderPassEncoderSetBindGroup(m_renderPass, gIdx, m_emptyBindGroup, 0, nullptr);
                }
                continue;
            }

            BindGroupCacheKey key{};
            key.layout = g.layout;
            std::vector<WGPUBindGroupEntry> bgEntries;
            bgEntries.reserve(g.entries.size() * 2);

            bool valid = true;
            for (const auto& me : g.entries) {
                if (me.kind == BindingKind::UBO) {
                    const auto* b = (me.slot < MAX_SLOTS) ? m_ubo[me.slot] : nullptr;
                    if (!b) { valid = false; break; }
                    WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
                    be.binding = me.binding;
                    be.buffer = b->getWGPUBuffer();
                    be.offset = 0;
                    be.size = b->getGpuSize();
                    bgEntries.push_back(be);
                    key.words[key.count++] = reinterpret_cast<uint64_t>(be.buffer);
                } else if (me.kind == BindingKind::SSBO) {
                    const auto* b = (me.slot < MAX_SLOTS) ? m_ssbo[me.slot] : nullptr;
                    if (!b) { valid = false; break; }
                    WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
                    be.binding = me.binding;
                    be.buffer = b->getWGPUBuffer();
                    be.offset = 0;
                    be.size = b->getGpuSize();
                    bgEntries.push_back(be);
                    key.words[key.count++] = reinterpret_cast<uint64_t>(be.buffer);
                } else if (me.kind == BindingKind::Tex) {
                    const auto* t = (me.slot < MAX_SLOTS) ? m_tex[me.slot] : nullptr;
                    const auto* s = (me.slot < MAX_SLOTS) ? m_samp[me.slot] : nullptr;
                    if (!t || !s) { valid = false; break; }
                    uint32_t mip = m_texMip[me.slot];
                    WGPUTextureView tv = (mip == UINT32_MAX) ? t->getDefaultView() : t->getMipView(mip);
                    WGPUSampler samp = (me.isDepth && !s->isNearest()) ? m_nearestFallbackSampler : s->getWGPUSampler();

                    WGPUBindGroupEntry te = WGPU_BIND_GROUP_ENTRY_INIT;
                    te.binding = me.binding;
                    te.textureView = tv;
                    bgEntries.push_back(te);

                    WGPUBindGroupEntry se = WGPU_BIND_GROUP_ENTRY_INIT;
                    se.binding = me.sampBinding;
                    se.sampler = samp;
                    bgEntries.push_back(se);

                    key.words[key.count++] = reinterpret_cast<uint64_t>(tv);
                    key.words[key.count++] = reinterpret_cast<uint64_t>(samp);
                } else if (me.kind == BindingKind::StorageTex) {
                    const auto* t = (me.slot < MAX_SLOTS) ? m_storageTex[me.slot] : nullptr;
                    if (!t) { valid = false; break; }
                    uint32_t mip = m_storageTexMip[me.slot];
                    WGPUTextureView tv = (mip == UINT32_MAX) ? t->getDefaultView() : t->getMipView(mip);

                    WGPUBindGroupEntry te = WGPU_BIND_GROUP_ENTRY_INIT;
                    te.binding = me.binding;
                    te.textureView = tv;
                    bgEntries.push_back(te);

                    key.words[key.count++] = reinterpret_cast<uint64_t>(tv);
                } else if (me.kind == BindingKind::PC) {
                    WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
                    be.binding = me.binding;
                    be.buffer = m_pcRing->buffer;
                    be.offset = 0;
                    be.size = PushConstantRing::MAX_PC_SIZE;
                    bgEntries.push_back(be);
                    key.words[key.count++] = reinterpret_cast<uint64_t>(be.buffer);
                }
            }

            if (!valid) continue;

            WGPUBindGroup bg = nullptr;
            auto it = m_bgCache->find(key);
            if (it != m_bgCache->end()) {
                bg = it->second;
            } else {
                WGPUBindGroupDescriptor bgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                bgd.layout = g.layout;
                bgd.entryCount = bgEntries.size();
                bgd.entries = bgEntries.data();
                bg = wgpuDeviceCreateBindGroup(m_device, &bgd);
                m_bgCache->emplace(key, bg);
            }

            if (g.hasDynamicPC) {
                uint32_t dynOff = m_currentPcOffset;
                if (isCompute) {
                    wgpuComputePassEncoderSetBindGroup(m_computePass, gIdx, bg, 1, &dynOff);
                } else {
                    wgpuRenderPassEncoderSetBindGroup(m_renderPass, gIdx, bg, 1, &dynOff);
                }
            } else {
                if (isCompute) {
                    wgpuComputePassEncoderSetBindGroup(m_computePass, gIdx, bg, 0, nullptr);
                } else {
                    wgpuRenderPassEncoderSetBindGroup(m_renderPass, gIdx, bg, 0, nullptr);
                }
            }
        }
        m_dirtyBindings = false;
    }

    WGPUDevice m_device = nullptr;
    WGPUQueue m_queue = nullptr;
    WGPUCommandEncoder m_encoder = nullptr;
    WGPUTextureView m_swapchainView = nullptr;
    PushConstantRing* m_pcRing = nullptr;
    WGPUBindGroup m_emptyBindGroup = nullptr;
    WGPUSampler m_nearestFallbackSampler = nullptr;
    std::unordered_map<BindGroupCacheKey, WGPUBindGroup, BindGroupCacheKeyHash>* m_bgCache = nullptr;

    WGPURenderPassEncoder m_renderPass = nullptr;
    WGPUComputePassEncoder m_computePass = nullptr;
    const WebGPURHIPipeline* m_currentPipeline = nullptr;

    std::array<const WebGPURHIBuffer*, MAX_SLOTS> m_ubo{};
    std::array<const WebGPURHIBuffer*, MAX_SLOTS> m_ssbo{};
    std::array<const WebGPURHITexture*, MAX_SLOTS> m_tex{};
    std::array<uint32_t, MAX_SLOTS> m_texMip{};
    std::array<const WebGPURHISampler*, MAX_SLOTS> m_samp{};
    std::array<const WebGPURHITexture*, MAX_SLOTS> m_storageTex{};
    std::array<uint32_t, MAX_SLOTS> m_storageTexMip{};
    uint32_t m_currentPcOffset = 0;
    bool m_dirtyBindings = true;

    std::vector<GpuPassTiming>* m_passTimingsOut = nullptr;
    std::string m_activePassName;
    std::chrono::steady_clock::time_point m_passStartTime{};
    bool m_passTimerActive = false;
};

} // namespace

struct WebGPUDevice::Impl {
    WGPUInstance instance = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPUSurface surface = nullptr;
    WGPUTextureFormat surfaceBaseFormat = WGPUTextureFormat_BGRA8Unorm;
    WGPUTextureFormat surfaceSrgbFormat = WGPUTextureFormat_BGRA8UnormSrgb;
    std::string deviceName = "WebGPU Adapter";

    WGPUBindGroupLayout emptyBindGroupLayout = nullptr;
    WGPUBindGroup emptyBindGroup = nullptr;
    WGPUSampler nearestFallbackSampler = nullptr;

    PushConstantRing pcRing;
    std::unordered_map<BindGroupCacheKey, WGPUBindGroup, BindGroupCacheKeyHash> bgCache;

    WGPUSurfaceTexture currentSurfaceTex = WGPU_SURFACE_TEXTURE_INIT;
    WGPUTextureView currentSurfaceView = nullptr;
    WGPUCommandEncoder currentEncoder = nullptr;
    std::unique_ptr<WebGPURHICommandList> activeCmdList;

    std::vector<GpuPassTiming> currentPassTimings;
    std::vector<GpuPassTiming> lastPassTimings;
    std::chrono::steady_clock::time_point frameStart{};
    uint32_t frameCounter = 0;
    bool imGuiInitialized = false;
    bool warnedWireframe = false;

    std::unordered_map<std::string, WGPUShaderModule> shaderCache;

    WGPUShaderModule getOrCreateShaderModule(const std::string& baseName) {
        auto it = shaderCache.find(baseName);
        if (it != shaderCache.end()) return it->second;

        std::string wgsl = readShaderFile(baseName, ".wgsl");
        if (wgsl.empty()) {
            throw std::runtime_error("Failed to open WGSL shader: shaders/" + baseName + ".wgsl");
        }

        WGPUShaderSourceWGSL wgslSrc = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgslSrc.code = wgpuStr(wgsl);

        WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        desc.nextInChain = &wgslSrc.chain;
        desc.label = wgpuStr(baseName);

        WGPUShaderModule mod = wgpuDeviceCreateShaderModule(device, &desc);
        if (!mod) {
            throw std::runtime_error("Failed to create WebGPU shader module: " + baseName);
        }
        shaderCache[baseName] = mod;
        return mod;
    }

    void configureSurface(uint32_t w, uint32_t h) {
        if (!surface || w == 0 || h == 0) return;
        WGPUSurfaceConfiguration cfg = WGPU_SURFACE_CONFIGURATION_INIT;
        cfg.device = device;
        cfg.format = surfaceBaseFormat;
        cfg.usage = WGPUTextureUsage_RenderAttachment;
        cfg.width = w;
        cfg.height = h;
        cfg.viewFormatCount = 1;
        cfg.viewFormats = &surfaceSrgbFormat;
        cfg.alphaMode = WGPUCompositeAlphaMode_Opaque;
        cfg.presentMode = WGPUPresentMode_Fifo;
        wgpuSurfaceConfigure(surface, &cfg);
    }

    void clearBindGroupCache() {
        for (auto& kv : bgCache) {
            if (kv.second) wgpuBindGroupRelease(kv.second);
        }
        bgCache.clear();
    }

    WGPUPipelineLayout buildPipelineLayout(
        const std::vector<MapEntry>& mergedEntries,
        std::vector<GroupLayoutInfo>& outGroups
    ) {
        uint32_t maxGroup = 0;
        bool hasAny = !mergedEntries.empty();
        for (const auto& e : mergedEntries) {
            maxGroup = std::max(maxGroup, e.set);
        }
        uint32_t groupCount = hasAny ? (maxGroup + 1u) : 0u;
        outGroups.resize(groupCount);

        std::vector<std::vector<MapEntry>> byGroup(groupCount);
        for (const auto& e : mergedEntries) {
            // Merge entries sharing the same (set, binding) across vertex & fragment stages
            auto& vec = byGroup[e.set];
            bool found = false;
            for (auto& existing : vec) {
                if (existing.binding == e.binding && existing.kind == e.kind) {
                    existing.visibility = existing.visibility | e.visibility;
                    found = true;
                    break;
                }
            }
            if (!found) {
                vec.push_back(e);
            }
        }

        std::vector<WGPUBindGroupLayout> rawLayouts(groupCount, emptyBindGroupLayout);
        for (uint32_t g = 0; g < groupCount; ++g) {
            outGroups[g].entries = byGroup[g];
            if (byGroup[g].empty()) {
                outGroups[g].layout = emptyBindGroupLayout;
                rawLayouts[g] = emptyBindGroupLayout;
                continue;
            }

            std::vector<WGPUBindGroupLayoutEntry> bglEntries;
            bglEntries.reserve(byGroup[g].size() * 2);

            for (const auto& me : byGroup[g]) {
                if (me.kind == BindingKind::UBO) {
                    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    e.binding = me.binding;
                    e.visibility = me.visibility;
                    e.buffer.type = WGPUBufferBindingType_Uniform;
                    bglEntries.push_back(e);
                } else if (me.kind == BindingKind::SSBO) {
                    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    e.binding = me.binding;
                    e.visibility = me.visibility;
                    e.buffer.type = me.readOnly
                        ? WGPUBufferBindingType_ReadOnlyStorage
                        : WGPUBufferBindingType_Storage;
                    bglEntries.push_back(e);
                } else if (me.kind == BindingKind::Tex) {
                    WGPUBindGroupLayoutEntry te = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    te.binding = me.binding;
                    te.visibility = me.visibility;
                    te.texture.sampleType = me.isDepth
                        ? WGPUTextureSampleType_UnfilterableFloat
                        : WGPUTextureSampleType_Float;
                    te.texture.viewDimension = me.viewDim;
                    te.texture.multisampled = WGPU_FALSE;
                    bglEntries.push_back(te);

                    WGPUBindGroupLayoutEntry se = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    se.binding = me.sampBinding;
                    se.visibility = me.visibility;
                    se.sampler.type = me.isDepth
                        ? WGPUSamplerBindingType_NonFiltering
                        : WGPUSamplerBindingType_Filtering;
                    bglEntries.push_back(se);
                } else if (me.kind == BindingKind::StorageTex) {
                    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    e.binding = me.binding;
                    e.visibility = me.visibility;
                    e.storageTexture.access = me.readOnly
                        ? WGPUStorageTextureAccess_ReadOnly
                        : WGPUStorageTextureAccess_WriteOnly;
                    e.storageTexture.format = me.storageFormat;
                    e.storageTexture.viewDimension = me.viewDim;
                    bglEntries.push_back(e);
                } else if (me.kind == BindingKind::PC) {
                    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    e.binding = me.binding;
                    e.visibility = me.visibility;
                    e.buffer.type = WGPUBufferBindingType_Uniform;
                    e.buffer.hasDynamicOffset = WGPU_TRUE;
                    e.buffer.minBindingSize = PushConstantRing::MAX_PC_SIZE;
                    bglEntries.push_back(e);
                    outGroups[g].hasDynamicPC = true;
                }
            }

            WGPUBindGroupLayoutDescriptor bglDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            bglDesc.entryCount = bglEntries.size();
            bglDesc.entries = bglEntries.data();
            WGPUBindGroupLayout bgl = wgpuDeviceCreateBindGroupLayout(device, &bglDesc);
            if (!bgl) {
                throw std::runtime_error("Failed to create WebGPU bind group layout");
            }
            outGroups[g].layout = bgl;
            rawLayouts[g] = bgl;
        }

        WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = rawLayouts.size();
        pld.bindGroupLayouts = rawLayouts.empty() ? nullptr : rawLayouts.data();
        WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(device, &pld);
        if (!pl) {
            throw std::runtime_error("Failed to create WebGPU pipeline layout");
        }
        return pl;
    }
};

WebGPUDevice::WebGPUDevice(GLFWwindow* window)
    : m_impl(std::make_unique<Impl>()) {
    WGPUInstanceDescriptor instDesc = WGPU_INSTANCE_DESCRIPTOR_INIT;
    m_impl->instance = wgpuCreateInstance(&instDesc);
    if (!m_impl->instance) {
        throw std::runtime_error("Failed to create WebGPU instance");
    }

    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvasDesc =
        WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvasDesc.selector = wgpuStr("#canvas");
    WGPUSurfaceDescriptor surfDesc = WGPU_SURFACE_DESCRIPTOR_INIT;
    surfDesc.nextInChain = &canvasDesc.chain;
    m_impl->surface = wgpuInstanceCreateSurface(m_impl->instance, &surfDesc);
    if (!m_impl->surface) {
        throw std::runtime_error("Failed to create WebGPU canvas surface");
    }

    struct AdapterWait {
        bool done = false;
        WGPUAdapter adapter = nullptr;
        std::string err;
    } adapterWait;

    WGPURequestAdapterOptions opts = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    opts.compatibleSurface = m_impl->surface;
    opts.powerPreference = WGPUPowerPreference_HighPerformance;

    WGPURequestAdapterCallbackInfo adapterCb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    adapterCb.mode = WGPUCallbackMode_AllowSpontaneous;
    adapterCb.userdata1 = &adapterWait;
    adapterCb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* ud1, void*) {
        auto* st = static_cast<AdapterWait*>(ud1);
        if (status == WGPURequestAdapterStatus_Success && adapter) {
            st->adapter = adapter;
        } else if (message.data && message.length > 0) {
            size_t len = (message.length == WGPU_STRLEN) ? std::strlen(message.data) : message.length;
            st->err.assign(message.data, len);
        }
        st->done = true;
    };

    wgpuInstanceRequestAdapter(m_impl->instance, &opts, adapterCb);
    while (!adapterWait.done) {
        wgpuInstanceProcessEvents(m_impl->instance);
#ifdef __EMSCRIPTEN__
        emscripten_sleep(10);
#endif
    }
    if (!adapterWait.adapter) {
        throw std::runtime_error("WebGPU adapter request failed: " + adapterWait.err);
    }
    m_impl->adapter = adapterWait.adapter;

    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(m_impl->adapter, &info) == WGPUStatus_Success) {
        std::string name;
        if (info.description.data && info.description.length > 0) {
            size_t len = (info.description.length == WGPU_STRLEN) ? std::strlen(info.description.data) : info.description.length;
            name.assign(info.description.data, len);
        } else if (info.device.data && info.device.length > 0) {
            size_t len = (info.device.length == WGPU_STRLEN) ? std::strlen(info.device.data) : info.device.length;
            name.assign(info.device.data, len);
        }
        if (!name.empty()) m_impl->deviceName = name;
        wgpuAdapterInfoFreeMembers(info);
    }

    WGPULimits adapterLimits = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(m_impl->adapter, &adapterLimits);

    WGPULimits reqLimits = WGPU_LIMITS_INIT;
    reqLimits.maxBindGroups = std::min(4u, adapterLimits.maxBindGroups);
    reqLimits.maxSampledTexturesPerShaderStage = std::min(16u, adapterLimits.maxSampledTexturesPerShaderStage);
    reqLimits.maxSamplersPerShaderStage = std::min(16u, adapterLimits.maxSamplersPerShaderStage);
    reqLimits.maxStorageTexturesPerShaderStage = std::min(4u, adapterLimits.maxStorageTexturesPerShaderStage);
    reqLimits.maxStorageBuffersPerShaderStage = std::min(8u, adapterLimits.maxStorageBuffersPerShaderStage);
    reqLimits.maxUniformBuffersPerShaderStage = std::min(12u, adapterLimits.maxUniformBuffersPerShaderStage);
    reqLimits.maxColorAttachments = std::min(4u, adapterLimits.maxColorAttachments);
    reqLimits.maxTextureDimension2D = std::min(4096u, adapterLimits.maxTextureDimension2D);
    reqLimits.maxTextureArrayLayers = std::min(256u, adapterLimits.maxTextureArrayLayers);
    reqLimits.maxStorageBufferBindingSize = std::min<uint64_t>(128ull * 1024 * 1024, adapterLimits.maxStorageBufferBindingSize);
    reqLimits.maxBufferSize = std::min<uint64_t>(256ull * 1024 * 1024, adapterLimits.maxBufferSize);

    WGPUDeviceDescriptor devDesc = WGPU_DEVICE_DESCRIPTOR_INIT;
    devDesc.label = wgpuStr("StrataEngine WebGPU Device");
    devDesc.requiredLimits = &reqLimits;
    devDesc.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void*, void*) {
        static uint32_t s_errCount = 0;
        if (s_errCount++ < 32) {
            std::string msg;
            if (message.data && message.length > 0) {
                size_t len = (message.length == WGPU_STRLEN) ? std::strlen(message.data) : message.length;
                msg.assign(message.data, len);
            }
            std::cerr << "[WebGPU Error " << static_cast<int>(type) << "] " << msg << std::endl;
        }
    };

    struct DeviceWait {
        bool done = false;
        WGPUDevice device = nullptr;
        std::string err;
    } deviceWait;

    WGPURequestDeviceCallbackInfo devCb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    devCb.mode = WGPUCallbackMode_AllowSpontaneous;
    devCb.userdata1 = &deviceWait;
    devCb.callback = [](WGPURequestDeviceStatus status, WGPUDevice dev, WGPUStringView message, void* ud1, void*) {
        auto* st = static_cast<DeviceWait*>(ud1);
        if (status == WGPURequestDeviceStatus_Success && dev) {
            st->device = dev;
        } else if (message.data && message.length > 0) {
            size_t len = (message.length == WGPU_STRLEN) ? std::strlen(message.data) : message.length;
            st->err.assign(message.data, len);
        }
        st->done = true;
    };

    wgpuAdapterRequestDevice(m_impl->adapter, &devDesc, devCb);
    while (!deviceWait.done) {
        wgpuInstanceProcessEvents(m_impl->instance);
#ifdef __EMSCRIPTEN__
        emscripten_sleep(10);
#endif
    }
    if (!deviceWait.device) {
        throw std::runtime_error("WebGPU device request failed: " + deviceWait.err);
    }
    m_impl->device = deviceWait.device;
    m_impl->queue = wgpuDeviceGetQueue(m_impl->device);

    // Pick preferred swapchain format + matching sRGB view format
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(m_impl->surface, m_impl->adapter, &caps) == WGPUStatus_Success && caps.formatCount > 0) {
        m_impl->surfaceBaseFormat = caps.formats[0];
        if (m_impl->surfaceBaseFormat == WGPUTextureFormat_BGRA8UnormSrgb) {
            m_impl->surfaceBaseFormat = WGPUTextureFormat_BGRA8Unorm;
        } else if (m_impl->surfaceBaseFormat == WGPUTextureFormat_RGBA8UnormSrgb) {
            m_impl->surfaceBaseFormat = WGPUTextureFormat_RGBA8Unorm;
        }
        m_impl->surfaceSrgbFormat = toSrgbVariant(m_impl->surfaceBaseFormat);
        wgpuSurfaceCapabilitiesFreeMembers(caps);
    }

    WGPUBindGroupLayoutDescriptor emptyBglDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    m_impl->emptyBindGroupLayout = wgpuDeviceCreateBindGroupLayout(m_impl->device, &emptyBglDesc);
    WGPUBindGroupDescriptor emptyBgDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    emptyBgDesc.layout = m_impl->emptyBindGroupLayout;
    m_impl->emptyBindGroup = wgpuDeviceCreateBindGroup(m_impl->device, &emptyBgDesc);

    WGPUSamplerDescriptor nearDesc = WGPU_SAMPLER_DESCRIPTOR_INIT;
    nearDesc.minFilter = WGPUFilterMode_Nearest;
    nearDesc.magFilter = WGPUFilterMode_Nearest;
    nearDesc.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    nearDesc.addressModeU = WGPUAddressMode_ClampToEdge;
    nearDesc.addressModeV = WGPUAddressMode_ClampToEdge;
    nearDesc.addressModeW = WGPUAddressMode_ClampToEdge;
    m_impl->nearestFallbackSampler = wgpuDeviceCreateSampler(m_impl->device, &nearDesc);

    m_impl->pcRing.init(m_impl->device);

    int fbW = 1280, fbH = 720;
    glfwGetFramebufferSize(window, &fbW, &fbH);
    m_width = static_cast<uint32_t>(std::max(1, fbW));
    m_height = static_cast<uint32_t>(std::max(1, fbH));
    m_impl->configureSurface(m_width, m_height);

    std::cout << "[WebGPU] Initialized \"" << m_impl->deviceName << "\" ("
              << m_width << "x" << m_height << ")" << std::endl;
}

WebGPUDevice::~WebGPUDevice() {
    if (!m_impl) return;
    m_impl->activeCmdList.reset();
    m_impl->clearBindGroupCache();
    m_impl->pcRing.destroy();

    for (auto& kv : m_impl->shaderCache) {
        if (kv.second) wgpuShaderModuleRelease(kv.second);
    }
    m_impl->shaderCache.clear();

    if (m_impl->currentSurfaceView) {
        wgpuTextureViewRelease(m_impl->currentSurfaceView);
        m_impl->currentSurfaceView = nullptr;
    }
    if (m_impl->currentSurfaceTex.texture) {
        wgpuTextureRelease(m_impl->currentSurfaceTex.texture);
        m_impl->currentSurfaceTex.texture = nullptr;
    }
    if (m_impl->nearestFallbackSampler) wgpuSamplerRelease(m_impl->nearestFallbackSampler);
    if (m_impl->emptyBindGroup) wgpuBindGroupRelease(m_impl->emptyBindGroup);
    if (m_impl->emptyBindGroupLayout) wgpuBindGroupLayoutRelease(m_impl->emptyBindGroupLayout);
    if (m_impl->surface) wgpuSurfaceRelease(m_impl->surface);
    if (m_impl->queue) wgpuQueueRelease(m_impl->queue);
    if (m_impl->device) wgpuDeviceRelease(m_impl->device);
    if (m_impl->adapter) wgpuAdapterRelease(m_impl->adapter);
    if (m_impl->instance) wgpuInstanceRelease(m_impl->instance);
}

std::string WebGPUDevice::getDeviceName() const {
    return m_impl->deviceName;
}

float WebGPUDevice::getAspectRatio() const {
    return (m_height > 0) ? (static_cast<float>(m_width) / static_cast<float>(m_height)) : 16.0f / 9.0f;
}

std::vector<GpuPassTiming> WebGPUDevice::getLastPassTimings() const {
    return m_impl->lastPassTimings;
}

void WebGPUDevice::onResize(GLFWwindow* window) {
    int fbW = 0, fbH = 0;
    glfwGetFramebufferSize(window, &fbW, &fbH);
    if (fbW <= 0 || fbH <= 0) return;
    uint32_t w = static_cast<uint32_t>(fbW);
    uint32_t h = static_cast<uint32_t>(fbH);
    if (w == m_width && h == m_height) return;
    m_width = w;
    m_height = h;
    m_impl->configureSurface(w, h);
}

void WebGPUDevice::waitIdle() {
    // WebGPU manages queue synchronization asynchronously; no blocking CPU wait on WASM.
}

std::unique_ptr<RHIBuffer> WebGPUDevice::createBuffer(size_t size, BufferUsage usage, MemoryUsage memoryUsage) {
    return std::make_unique<WebGPURHIBuffer>(m_impl->device, m_impl->queue, size, usage, memoryUsage);
}

void WebGPUDevice::uploadBuffer(RHIBuffer& dst, const void* data, size_t size) {
    dst.copyFromHost(data, size);
}

std::unique_ptr<RHITexture> WebGPUDevice::createTexture(const TextureDesc& desc) {
    return std::make_unique<WebGPURHITexture>(m_impl->device, desc);
}

void WebGPUDevice::uploadTexture(RHITexture& dst, const void* data, size_t size, uint32_t mipLevel, uint32_t arrayLayer) {
    auto& wt = static_cast<WebGPURHITexture&>(dst);
    uint32_t mw = std::max(1u, wt.getWidth() >> mipLevel);
    uint32_t mh = std::max(1u, wt.getHeight() >> mipLevel);
    uint32_t bytesPerRow = getFormatBytesPerRow(wt.getFormat(), mw);

    WGPUTexelCopyTextureInfo dstInfo = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dstInfo.texture = wt.getWGPUTexture();
    dstInfo.mipLevel = mipLevel;
    dstInfo.origin = {0, 0, arrayLayer};
    dstInfo.aspect = WGPUTextureAspect_All;

    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.offset = 0;
    layout.bytesPerRow = bytesPerRow;
    layout.rowsPerImage = mh;

    WGPUExtent3D writeSize = {mw, mh, 1u};
    wgpuQueueWriteTexture(m_impl->queue, &dstInfo, data, size, &layout, &writeSize);
}

std::unique_ptr<RHISampler> WebGPUDevice::createSampler(const SamplerDesc& desc) {
    return std::make_unique<WebGPURHISampler>(m_impl->device, desc);
}

std::unique_ptr<RHIPipeline> WebGPUDevice::createGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    auto pipe = std::make_unique<WebGPURHIPipeline>();
    pipe->isCompute = false;
    pipe->sharedEmptyLayout = m_impl->emptyBindGroupLayout;

    if (desc.polygonMode == PolygonMode::Line && !m_impl->warnedWireframe) {
        m_impl->warnedWireframe = true;
        std::cout << "[WebGPU] Wireframe PolygonMode::Line is not supported in core WebGPU; falling back to solid fill." << std::endl;
    }

    WGPUShaderModule vertMod = m_impl->getOrCreateShaderModule(desc.vertexShader);
    std::string vertMapRaw = readShaderFile(desc.vertexShader, ".wgsl.map");
    auto merged = parseWgslMap(vertMapRaw, WGPUShaderStage_Vertex);

    WGPUShaderModule fragMod = nullptr;
    if (!desc.fragmentShader.empty() && desc.hasColor) {
        fragMod = m_impl->getOrCreateShaderModule(desc.fragmentShader);
        std::string fragMapRaw = readShaderFile(desc.fragmentShader, ".wgsl.map");
        auto fragEntries = parseWgslMap(fragMapRaw, WGPUShaderStage_Fragment);
        merged.insert(merged.end(), fragEntries.begin(), fragEntries.end());
    }

    pipe->pipelineLayout = m_impl->buildPipelineLayout(merged, pipe->groups);

    // Vertex buffer layouts
    std::vector<WGPUVertexBufferLayout> vbLayouts;
    std::vector<std::vector<WGPUVertexAttribute>> vbAttrs;
    vbLayouts.reserve(desc.vertexBindings.size());
    vbAttrs.resize(desc.vertexBindings.size());

    for (size_t i = 0; i < desc.vertexBindings.size(); ++i) {
        const auto& b = desc.vertexBindings[i];
        for (const auto& a : desc.vertexAttributes) {
            if (a.binding == b.binding) {
                WGPUVertexAttribute wa = WGPU_VERTEX_ATTRIBUTE_INIT;
                wa.format = toWGPUVertexFormat(a.format);
                wa.offset = a.offset;
                wa.shaderLocation = a.location;
                vbAttrs[i].push_back(wa);
            }
        }
        WGPUVertexBufferLayout vbl = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        vbl.stepMode = (b.inputRate == VertexInputRate::Instance)
            ? WGPUVertexStepMode_Instance
            : WGPUVertexStepMode_Vertex;
        vbl.arrayStride = b.stride;
        vbl.attributeCount = vbAttrs[i].size();
        vbl.attributes = vbAttrs[i].empty() ? nullptr : vbAttrs[i].data();
        vbLayouts.push_back(vbl);
    }

    WGPURenderPipelineDescriptor rpd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rpd.label = wgpuStr(desc.vertexShader);
    rpd.layout = pipe->pipelineLayout;
    rpd.vertex.module = vertMod;
    rpd.vertex.entryPoint = wgpuStr("main");
    rpd.vertex.bufferCount = vbLayouts.size();
    rpd.vertex.buffers = vbLayouts.empty() ? nullptr : vbLayouts.data();

    rpd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    rpd.primitive.frontFace = WGPUFrontFace_CCW;
    rpd.primitive.cullMode = toWGPUCullMode(desc.cullMode);

    rpd.multisample.count = 1;
    rpd.multisample.mask = UINT32_MAX;
    rpd.multisample.alphaToCoverageEnabled = WGPU_FALSE;

    WGPUDepthStencilState ds = WGPU_DEPTH_STENCIL_STATE_INIT;
    bool useDepth = desc.hasDepth;
    if (desc.hasColor) {
        Format primaryFmt = (desc.colorAttachmentCount <= 1) ? desc.colorFormat : desc.colorFormats[0];
        if (primaryFmt == Format::BGRA8_SRGB) {
            useDepth = false;
        }
    }
    if (useDepth) {
        ds.format = toWGPUFormat(desc.depthFormat);
        ds.depthWriteEnabled = desc.depthWriteEnable ? WGPUOptionalBool_True : WGPUOptionalBool_False;
        ds.depthCompare = desc.depthTestEnable ? toWGPUCompare(desc.depthCompareOp) : WGPUCompareFunction_Always;
        ds.stencilReadMask = 0;
        ds.stencilWriteMask = 0;
        ds.depthBias = static_cast<int32_t>(desc.depthBiasConstant);
        ds.depthBiasSlopeScale = desc.depthBiasSlope;
        ds.depthBiasClamp = 0.0f;
        rpd.depthStencil = &ds;
    }

    std::array<WGPUColorTargetState, 4> targets{};
    WGPUBlendState blendState = WGPU_BLEND_STATE_INIT;
    blendState.color.operation = WGPUBlendOperation_Add;
    blendState.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blendState.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blendState.alpha.operation = WGPUBlendOperation_Add;
    blendState.alpha.srcFactor = WGPUBlendFactor_One;
    blendState.alpha.dstFactor = WGPUBlendFactor_Zero;

    WGPUFragmentState fragState = WGPU_FRAGMENT_STATE_INIT;
    if (desc.hasColor && fragMod) {
        uint32_t colorCount = std::max(1u, std::min(desc.colorAttachmentCount, 4u));
        for (uint32_t i = 0; i < colorCount; ++i) {
            Format fmt = (desc.colorAttachmentCount <= 1 && i == 0) ? desc.colorFormat : desc.colorFormats[i];
            targets[i] = WGPU_COLOR_TARGET_STATE_INIT;
            targets[i].format = (fmt == Format::BGRA8_SRGB) ? m_impl->surfaceSrgbFormat : toWGPUFormat(fmt);
            targets[i].writeMask = WGPUColorWriteMask_All;
            if (desc.blendEnable && i == 0) {
                targets[i].blend = &blendState;
            }
        }
        fragState.module = fragMod;
        fragState.entryPoint = wgpuStr("main");
        fragState.targetCount = colorCount;
        fragState.targets = targets.data();
        rpd.fragment = &fragState;
    }

    pipe->renderPipeline = wgpuDeviceCreateRenderPipeline(m_impl->device, &rpd);
    if (!pipe->renderPipeline) {
        throw std::runtime_error("Failed to create WebGPU render pipeline: " + desc.vertexShader);
    }
    return pipe;
}

std::unique_ptr<RHIPipeline> WebGPUDevice::createComputePipeline(const ComputePipelineDesc& desc) {
    auto pipe = std::make_unique<WebGPURHIPipeline>();
    pipe->isCompute = true;
    pipe->sharedEmptyLayout = m_impl->emptyBindGroupLayout;

    WGPUShaderModule compMod = m_impl->getOrCreateShaderModule(desc.computeShader);
    std::string mapRaw = readShaderFile(desc.computeShader, ".wgsl.map");
    auto entries = parseWgslMap(mapRaw, WGPUShaderStage_Compute);

    pipe->pipelineLayout = m_impl->buildPipelineLayout(entries, pipe->groups);

    WGPUComputePipelineDescriptor cpd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cpd.label = wgpuStr(desc.computeShader);
    cpd.layout = pipe->pipelineLayout;
    cpd.compute.module = compMod;
    cpd.compute.entryPoint = wgpuStr("main");

    pipe->computePipeline = wgpuDeviceCreateComputePipeline(m_impl->device, &cpd);
    if (!pipe->computePipeline) {
        throw std::runtime_error("Failed to create WebGPU compute pipeline: " + desc.computeShader);
    }
    return pipe;
}

RHICommandList* WebGPUDevice::beginFrame(GLFWwindow* window, uint32_t& outFrameIndex) {
    if (m_width == 0 || m_height == 0) {
        onResize(window);
        if (m_width == 0 || m_height == 0) return nullptr;
    }

    m_impl->frameStart = std::chrono::steady_clock::now();
    m_impl->currentPassTimings.clear();
    m_impl->clearBindGroupCache();
    m_impl->pcRing.reset();

    m_impl->currentSurfaceTex = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(m_impl->surface, &m_impl->currentSurfaceTex);
    if (m_impl->currentSurfaceTex.status == WGPUSurfaceGetCurrentTextureStatus_Outdated ||
        m_impl->currentSurfaceTex.status == WGPUSurfaceGetCurrentTextureStatus_Lost) {
        if (m_impl->currentSurfaceTex.texture) {
            wgpuTextureRelease(m_impl->currentSurfaceTex.texture);
            m_impl->currentSurfaceTex.texture = nullptr;
        }
        m_impl->configureSurface(m_width, m_height);
        return nullptr;
    }
    if ((m_impl->currentSurfaceTex.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
         m_impl->currentSurfaceTex.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) ||
        !m_impl->currentSurfaceTex.texture) {
        return nullptr;
    }

    WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    vd.format = m_impl->surfaceSrgbFormat;
    vd.dimension = WGPUTextureViewDimension_2D;
    vd.baseMipLevel = 0;
    vd.mipLevelCount = 1;
    vd.baseArrayLayer = 0;
    vd.arrayLayerCount = 1;
    vd.aspect = WGPUTextureAspect_All;
    m_impl->currentSurfaceView = wgpuTextureCreateView(m_impl->currentSurfaceTex.texture, &vd);

    WGPUCommandEncoderDescriptor encDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
    m_impl->currentEncoder = wgpuDeviceCreateCommandEncoder(m_impl->device, &encDesc);

    outFrameIndex = m_impl->frameCounter % MAX_FRAMES_IN_FLIGHT;
    m_impl->activeCmdList = std::make_unique<WebGPURHICommandList>(
        m_impl->device,
        m_impl->queue,
        m_impl->currentEncoder,
        m_impl->currentSurfaceView,
        &m_impl->pcRing,
        m_impl->emptyBindGroup,
        m_impl->nearestFallbackSampler,
        &m_impl->bgCache,
        &m_impl->currentPassTimings
    );
    return m_impl->activeCmdList.get();
}

void WebGPUDevice::endFrame(GLFWwindow* window) {
    (void)window;
    if (!m_impl->activeCmdList) return;

    m_impl->activeCmdList->endPassTimer();
    m_impl->activeCmdList->endActivePasses();
    m_impl->activeCmdList.reset();

    WGPUCommandBufferDescriptor cbDesc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
    WGPUCommandBuffer cmdBuf = wgpuCommandEncoderFinish(m_impl->currentEncoder, &cbDesc);
    wgpuCommandEncoderRelease(m_impl->currentEncoder);
    m_impl->currentEncoder = nullptr;

    wgpuQueueSubmit(m_impl->queue, 1, &cmdBuf);
    wgpuCommandBufferRelease(cmdBuf);

    if (m_impl->currentSurfaceView) {
        wgpuTextureViewRelease(m_impl->currentSurfaceView);
        m_impl->currentSurfaceView = nullptr;
    }
    if (m_impl->currentSurfaceTex.texture) {
        wgpuTextureRelease(m_impl->currentSurfaceTex.texture);
        m_impl->currentSurfaceTex.texture = nullptr;
    }

    auto end = std::chrono::steady_clock::now();
    m_lastCpuSubmitMs = std::chrono::duration<double, std::milli>(end - m_impl->frameStart).count();
    m_impl->lastPassTimings = m_impl->currentPassTimings;
    m_impl->frameCounter++;
}

void WebGPUDevice::executeImmediateCompute(const std::function<void(RHICommandList&)>& fn) {
    WGPUCommandEncoderDescriptor encDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(m_impl->device, &encDesc);
    {
        WebGPURHICommandList cmdList(
            m_impl->device,
            m_impl->queue,
            enc,
            nullptr,
            &m_impl->pcRing,
            m_impl->emptyBindGroup,
            m_impl->nearestFallbackSampler,
            &m_impl->bgCache,
            nullptr
        );
        fn(cmdList);
        cmdList.endActivePasses();
    }
    WGPUCommandBufferDescriptor cbDesc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
    WGPUCommandBuffer cmdBuf = wgpuCommandEncoderFinish(enc, &cbDesc);
    wgpuCommandEncoderRelease(enc);
    wgpuQueueSubmit(m_impl->queue, 1, &cmdBuf);
    wgpuCommandBufferRelease(cmdBuf);
}

void WebGPUDevice::initImGui(GLFWwindow* window) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr; // Avoid trying to persist imgui.ini in ephemeral browser FS
    ImGui::StyleColorsDark();

    ImGui_ImplGlfw_InitForOther(window, true);
    ImGui_ImplWGPU_InitInfo initInfo{};
    initInfo.Device = m_impl->device;
    initInfo.NumFramesInFlight = static_cast<int>(MAX_FRAMES_IN_FLIGHT);
    initInfo.RenderTargetFormat = m_impl->surfaceSrgbFormat;
    initInfo.DepthStencilFormat = WGPUTextureFormat_Undefined;
    ImGui_ImplWGPU_Init(&initInfo);
    m_impl->imGuiInitialized = true;
}

void WebGPUDevice::beginImGuiFrame() {
    if (!m_impl->imGuiInitialized) return;
    ImGui_ImplWGPU_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void WebGPUDevice::renderImGui(RHICommandList& cmd) {
    if (!m_impl->imGuiInitialized) return;
    ImGui::Render();
    auto& wcmd = static_cast<WebGPURHICommandList&>(cmd);
    if (wcmd.getRenderPassEncoder()) {
        ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), wcmd.getRenderPassEncoder());
    }
}

void WebGPUDevice::shutdownImGui() {
    if (!m_impl->imGuiInitialized) return;
    ImGui_ImplWGPU_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    m_impl->imGuiInitialized = false;
}

} // namespace rhi
