#include "rhi/vulkan/VulkanDevice.hpp"
#include "core/PipelineBuilder.hpp"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace rhi {

namespace {

VkFormat toVkFormat(Format fmt) {
    switch (fmt) {
        case Format::RGBA8_UNORM:    return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::RGBA8_SRGB:     return VK_FORMAT_R8G8B8A8_SRGB;
        case Format::BGRA8_SRGB:     return VK_FORMAT_B8G8R8A8_SRGB;
        case Format::RGB10A2_UNORM:  return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case Format::RGBA16F:        return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::R16F:           return VK_FORMAT_R16_SFLOAT;
        case Format::RG16F:          return VK_FORMAT_R16G16_SFLOAT;
        case Format::R8_UNORM:       return VK_FORMAT_R8_UNORM;
        case Format::D32F:           return VK_FORMAT_D32_SFLOAT;
        case Format::R32F:           return VK_FORMAT_R32_SFLOAT;
        case Format::RG32F:          return VK_FORMAT_R32G32_SFLOAT;
        case Format::RGB32F:         return VK_FORMAT_R32G32B32_SFLOAT;
        case Format::RGBA32F:        return VK_FORMAT_R32G32B32A32_SFLOAT;
        case Format::BC7_UNORM:      return VK_FORMAT_BC7_UNORM_BLOCK;
        case Format::BC7_SRGB:       return VK_FORMAT_BC7_SRGB_BLOCK;
        case Format::BC5_UNORM:      return VK_FORMAT_BC5_UNORM_BLOCK;
        case Format::ASTC_4x4_UNORM: return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
        case Format::ASTC_4x4_SRGB:  return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    }
    return VK_FORMAT_R32G32B32A32_SFLOAT;
}

VkCullModeFlags toVkCullMode(CullMode mode) {
    switch (mode) {
        case CullMode::None:  return VK_CULL_MODE_NONE;
        case CullMode::Back:  return VK_CULL_MODE_BACK_BIT;
        case CullMode::Front: return VK_CULL_MODE_FRONT_BIT;
    }
    return VK_CULL_MODE_NONE;
}

VkPolygonMode toVkPolygonMode(PolygonMode mode) {
    switch (mode) {
        case PolygonMode::Fill: return VK_POLYGON_MODE_FILL;
        case PolygonMode::Line: return VK_POLYGON_MODE_LINE;
    }
    return VK_POLYGON_MODE_FILL;
}

VkCompareOp toVkCompareOp(CompareOp op) {
    switch (op) {
        case CompareOp::Less:        return VK_COMPARE_OP_LESS;
        case CompareOp::LessOrEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
        case CompareOp::Greater:     return VK_COMPARE_OP_GREATER;
        case CompareOp::Always:      return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_LESS_OR_EQUAL;
}

VkShaderStageFlags toVkShaderStages(ShaderStage stages) {
    VkShaderStageFlags flags = 0;
    if (hasFlag(stages, ShaderStage::Vertex))   flags |= VK_SHADER_STAGE_VERTEX_BIT;
    if (hasFlag(stages, ShaderStage::Fragment)) flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
    if (hasFlag(stages, ShaderStage::Compute))  flags |= VK_SHADER_STAGE_COMPUTE_BIT;
    return flags;
}

VkBufferUsageFlags toVkBufferUsage(BufferUsage usage, bool rtSupported) {
    VkBufferUsageFlags flags = 0;
    if (hasFlag(usage, BufferUsage::Vertex))      flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::Index))       flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::Uniform))     flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::Storage))     flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::Indirect))    flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::TransferSrc)) flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (hasFlag(usage, BufferUsage::TransferDst)) flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (rtSupported) {
        if (hasFlag(usage, BufferUsage::AccelerationStructureInput)) {
            flags |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        }
        if (hasFlag(usage, BufferUsage::AccelerationStructureStorage)) {
            flags |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        }
    }
    return flags;
}

VkImageUsageFlags toVkImageUsage(TextureUsage usage) {
    VkImageUsageFlags flags = 0;
    if (hasFlag(usage, TextureUsage::Sampled))         flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (hasFlag(usage, TextureUsage::Storage))         flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (hasFlag(usage, TextureUsage::ColorAttachment)) flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (hasFlag(usage, TextureUsage::DepthAttachment)) flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (hasFlag(usage, TextureUsage::TransferSrc))     flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (hasFlag(usage, TextureUsage::TransferDst))     flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return flags;
}

VkMemoryPropertyFlags toVkMemoryProps(MemoryUsage mem) {
    switch (mem) {
        case MemoryUsage::GpuOnly:  return VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        case MemoryUsage::CpuToGpu: return VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        case MemoryUsage::GpuToCpu: return VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }
    return VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
}

VkSamplerAddressMode toVkAddressMode(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case AddressMode::ClampToEdge: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}

VkFilter toVkFilter(Filter f) {
    return (f == Filter::Nearest) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

struct LayoutTransitionInfo {
    VkImageLayout layout;
    VkAccessFlags access;
    VkPipelineStageFlags stage;
};

LayoutTransitionInfo toVkLayoutInfo(TextureLayout layout) {
    switch (layout) {
        case TextureLayout::Undefined:
            return {VK_IMAGE_LAYOUT_UNDEFINED, 0, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT};
        case TextureLayout::ColorAttachment:
            return {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
        case TextureLayout::DepthAttachment:
            return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT};
        case TextureLayout::ShaderReadOnly:
            return {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_SHADER_READ_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT};
        case TextureLayout::General:
            return {VK_IMAGE_LAYOUT_GENERAL,
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT};
        case TextureLayout::TransferSrc:
            return {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT};
        case TextureLayout::TransferDst:
            return {VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT};
    }
    return {VK_IMAGE_LAYOUT_UNDEFINED, 0, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT};
}

} // namespace

VulkanRHIBuffer::VulkanRHIBuffer(
    const VulkanContext& context,
    size_t size,
    BufferUsage usage,
    MemoryUsage memUsage,
    VkDescriptorPool descriptorPool,
    VkDescriptorSetLayout uboLayout,
    VkDescriptorSetLayout ssboLayout
) : m_device(context.getDevice()), m_pool(descriptorPool) {
    m_buffer.create(context, static_cast<VkDeviceSize>(size), toVkBufferUsage(usage, context.supportsHardwareRayTracing()), toVkMemoryProps(memUsage));

    auto allocAndUpdate = [&](VkDescriptorSetLayout layout, VkDescriptorType type) -> VkDescriptorSet {
        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = m_pool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &layout;

        VkDescriptorSet set = VK_NULL_HANDLE;
        VK_CHECK(vkAllocateDescriptorSets(m_device, &allocInfo, &set), "Failed to allocate buffer descriptor set");

        VkDescriptorBufferInfo bufInfo{};
        bufInfo.buffer = m_buffer.getBuffer();
        bufInfo.offset = 0;
        bufInfo.range = m_buffer.getSize();

        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set;
        write.dstBinding = 0;
        write.descriptorType = type;
        write.descriptorCount = 1;
        write.pBufferInfo = &bufInfo;

        vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
        return set;
    };

    if (hasFlag(usage, BufferUsage::Uniform)) {
        m_uboSet = allocAndUpdate(uboLayout, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    }
    if (hasFlag(usage, BufferUsage::Storage)) {
        m_ssboSet = allocAndUpdate(ssboLayout, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    }
}

VulkanRHIBuffer::~VulkanRHIBuffer() {
    std::vector<VkDescriptorSet> toFree;
    if (m_uboSet != VK_NULL_HANDLE) toFree.push_back(m_uboSet);
    if (m_ssboSet != VK_NULL_HANDLE) toFree.push_back(m_ssboSet);
    if (!toFree.empty() && m_pool != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
        vkFreeDescriptorSets(m_device, m_pool, static_cast<uint32_t>(toFree.size()), toFree.data());
    }
    m_buffer.destroy();
}

VulkanRHITexture::VulkanRHITexture(VulkanDevice& owner, const VulkanContext& context, const TextureDesc& desc)
    : m_owner(owner), m_device(context.getDevice()), m_desc(desc) {
    m_aspectMask = (desc.format == Format::D32F) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;

    VkImageType imgType = VK_IMAGE_TYPE_2D;
    VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
    VkImageCreateFlags flags = 0;
    if (desc.type == TextureType::Tex2DArray) {
        viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    } else if (desc.type == TextureType::Tex3D) {
        imgType = VK_IMAGE_TYPE_3D;
        viewType = VK_IMAGE_VIEW_TYPE_3D;
    } else if (desc.type == TextureType::Cube) {
        viewType = VK_IMAGE_VIEW_TYPE_CUBE;
        flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }

    m_image.create(
        context,
        desc.width,
        desc.height,
        toVkFormat(desc.format),
        toVkImageUsage(desc.usage),
        m_aspectMask,
        desc.mipLevels,
        desc.arrayLayers,
        desc.depth,
        imgType,
        viewType,
        flags
    );
    m_mipViews.resize(desc.mipLevels, VK_NULL_HANDLE);
}

VulkanRHITexture::~VulkanRHITexture() {
    for (VkImageView mv : m_mipViews) {
        if (mv != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
            m_owner.invalidateFramebuffersForView(mv);
            vkDestroyImageView(m_device, mv, nullptr);
        }
    }
    m_mipViews.clear();
    if (m_image.isValid()) {
        m_owner.invalidateFramebuffersForView(m_image.getView());
    }
    m_image.destroy();
}

VkImageView VulkanRHITexture::getMipView(uint32_t mipLevel) const {
    if (mipLevel == 0 && m_desc.mipLevels <= 1) {
        return m_image.getView();
    }
    uint32_t clamped = std::min(mipLevel, std::max(1u, m_desc.mipLevels) - 1u);
    if (m_mipViews[clamped] != VK_NULL_HANDLE) {
        return m_mipViews[clamped];
    }

    VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
    if (m_desc.type == TextureType::Tex2DArray) viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    else if (m_desc.type == TextureType::Tex3D) viewType = VK_IMAGE_VIEW_TYPE_3D;
    else if (m_desc.type == TextureType::Cube) viewType = VK_IMAGE_VIEW_TYPE_CUBE;

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = m_image.getImage();
    viewInfo.viewType = viewType;
    viewInfo.format = m_image.getFormat();
    viewInfo.subresourceRange.aspectMask = m_aspectMask;
    viewInfo.subresourceRange.baseMipLevel = clamped;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = m_desc.arrayLayers;

    VkImageView mv = VK_NULL_HANDLE;
    VK_CHECK(vkCreateImageView(m_device, &viewInfo, nullptr, &mv), "Failed to create mip image view");
    m_mipViews[clamped] = mv;
    return mv;
}

VulkanRHISampler::VulkanRHISampler(const VulkanContext& context, const SamplerDesc& desc)
    : m_device(context.getDevice()) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(context.getPhysicalDevice(), &props);
    VkPhysicalDeviceFeatures feats{};
    vkGetPhysicalDeviceFeatures(context.getPhysicalDevice(), &feats);

    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = toVkFilter(desc.magFilter);
    info.minFilter = toVkFilter(desc.minFilter);
    info.mipmapMode = (desc.minFilter == Filter::Nearest) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.addressModeU = toVkAddressMode(desc.addressU);
    info.addressModeV = toVkAddressMode(desc.addressV);
    info.addressModeW = toVkAddressMode(desc.addressW);
    info.anisotropyEnable = (feats.samplerAnisotropy && desc.maxAnisotropy > 1.0f) ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy = std::min(desc.maxAnisotropy, props.limits.maxSamplerAnisotropy);
    info.compareEnable = desc.compareEnable ? VK_TRUE : VK_FALSE;
    info.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    info.minLod = 0.0f;
    info.maxLod = 16.0f;
    info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;

    VK_CHECK(vkCreateSampler(m_device, &info, nullptr, &m_sampler), "Failed to create VkSampler");
}

VulkanRHISampler::~VulkanRHISampler() {
    if (m_sampler != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE) {
        vkDestroySampler(m_device, m_sampler, nullptr);
        m_sampler = VK_NULL_HANDLE;
    }
}

VulkanRHIBottomLevelAS::~VulkanRHIBottomLevelAS() {
    if (handle != VK_NULL_HANDLE && destroyFn && device != VK_NULL_HANDLE) {
        destroyFn(device, handle, nullptr);
        handle = VK_NULL_HANDLE;
    }
    scratchBuffer.destroy();
    storageBuffer.destroy();
}

VulkanRHITopLevelAS::~VulkanRHITopLevelAS() {
    if (handle != VK_NULL_HANDLE && destroyFn && device != VK_NULL_HANDLE) {
        destroyFn(device, handle, nullptr);
        handle = VK_NULL_HANDLE;
    }
    instanceBuffer.destroy();
    scratchBuffer.destroy();
    storageBuffer.destroy();
}

void VulkanRHICommandList::beginRenderPass(const RenderPassDesc& desc) {
    bool isSwapchainPass = (desc.colorTargetCount == 0 && desc.colorTarget == nullptr && desc.depthTarget == nullptr);
    if (isSwapchainPass) {
        std::array<VkClearValue, 2> clearValues{};
        clearValues[0].color.float32[0] = desc.clearColor.r;
        clearValues[0].color.float32[1] = desc.clearColor.g;
        clearValues[0].color.float32[2] = desc.clearColor.b;
        clearValues[0].color.float32[3] = desc.clearColor.a;
        clearValues[1].depthStencil = {desc.clearDepth, 0};

        VkRenderPassBeginInfo rpInfo{};
        rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpInfo.renderPass = m_device.getSwapchain().getRenderPass();
        rpInfo.framebuffer = m_device.getSwapchain().getFramebuffer(m_device.getCurrentImageIndex());
        rpInfo.renderArea.offset = {0, 0};
        rpInfo.renderArea.extent = m_device.getSwapchain().getExtent();
        rpInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
        rpInfo.pClearValues = clearValues.data();

        vkCmdBeginRenderPass(m_cmd, &rpInfo, VK_SUBPASS_CONTENTS_INLINE);
        return;
    }

    std::array<Format, 4> colorFmts{};
    std::array<VkImageView, 4> colorViews{};
    uint32_t colorCount = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    if (desc.colorTargetCount > 0) {
        colorCount = std::min(desc.colorTargetCount, 4u);
        for (uint32_t i = 0; i < colorCount; ++i) {
            auto* ct = static_cast<const VulkanRHITexture*>(desc.colorTargets[i]);
            colorFmts[i] = ct->getFormat();
            colorViews[i] = ct->getVkImageView();
            if (i == 0) {
                width = ct->getWidth();
                height = ct->getHeight();
            }
        }
    } else if (desc.colorTarget != nullptr) {
        auto* ct = static_cast<const VulkanRHITexture*>(desc.colorTarget);
        colorCount = 1;
        colorFmts[0] = ct->getFormat();
        colorViews[0] = ct->getVkImageView();
        width = ct->getWidth();
        height = ct->getHeight();
    }

    auto* depthTex = static_cast<const VulkanRHITexture*>(desc.depthTarget);
    if (colorCount == 0 && !depthTex) {
        throw std::runtime_error("Offscreen RenderPassDesc requires colorTarget or depthTarget");
    }

    bool hasDepth = (depthTex != nullptr);
    Format depthFmt = hasDepth ? depthTex->getFormat() : Format::D32F;
    if (colorCount == 0) {
        width = depthTex->getWidth();
        height = depthTex->getHeight();
    }

    VkRenderPass rp = m_device.getOrCreateOffscreenRenderPass(
        colorFmts.data(), colorCount, hasDepth, depthFmt, desc.clearColorEnable, desc.clearDepthEnable
    );
    VkFramebuffer fb = m_device.getOrCreateFramebuffer(
        rp,
        colorViews.data(), colorCount,
        hasDepth ? depthTex->getVkImageView() : VK_NULL_HANDLE,
        width,
        height
    );

    std::vector<VkClearValue> clearValues;
    for (uint32_t i = 0; i < colorCount; ++i) {
        VkClearValue cVal{};
        if (i == 0) {
            cVal.color.float32[0] = desc.clearColor.r;
            cVal.color.float32[1] = desc.clearColor.g;
            cVal.color.float32[2] = desc.clearColor.b;
            cVal.color.float32[3] = desc.clearColor.a;
        }
        clearValues.push_back(cVal);
    }
    if (hasDepth) {
        VkClearValue dVal{};
        dVal.depthStencil = {desc.clearDepth, 0};
        clearValues.push_back(dVal);
    }

    VkRenderPassBeginInfo rpInfo{};
    rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpInfo.renderPass = rp;
    rpInfo.framebuffer = fb;
    rpInfo.renderArea.offset = {0, 0};
    rpInfo.renderArea.extent = {width, height};
    rpInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
    rpInfo.pClearValues = clearValues.data();

    vkCmdBeginRenderPass(m_cmd, &rpInfo, VK_SUBPASS_CONTENTS_INLINE);
}

void VulkanRHICommandList::endRenderPass() {
    vkCmdEndRenderPass(m_cmd);
}

void VulkanRHICommandList::setViewport(float x, float y, float width, float height) {
    VkViewport viewport{};
    viewport.x = x;
    viewport.y = y;
    viewport.width = width;
    viewport.height = height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(m_cmd, 0, 1, &viewport);
}

void VulkanRHICommandList::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
    VkRect2D scissor{};
    scissor.offset = {x, y};
    scissor.extent = {width, height};
    vkCmdSetScissor(m_cmd, 0, 1, &scissor);
}

void VulkanRHICommandList::bindGraphicsPipeline(const RHIPipeline& pipeline) {
    const auto& vkPipe = static_cast<const VulkanRHIPipeline&>(pipeline);
    m_currentPipeline = &vkPipe;
    m_boundTextures.fill({});
    m_boundStorageImages.fill({});
    m_descriptorsDirty = (vkPipe.numSampledTextures > 0);
    vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vkPipe.pipeline.get());
}

void VulkanRHICommandList::bindComputePipeline(const RHIPipeline& pipeline) {
    const auto& vkPipe = static_cast<const VulkanRHIPipeline&>(pipeline);
    m_currentPipeline = &vkPipe;
    m_boundStorageBuffers.fill({});
    m_boundTextures.fill({});
    m_boundStorageImages.fill({});
    m_boundTLAS = nullptr;
    m_descriptorsDirty = (vkPipe.numStorageBuffers > 1 || vkPipe.numSampledTextures > 0 || vkPipe.numStorageTextures > 0 || vkPipe.usesAccelerationStructure);
    vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkPipe.pipeline.get());
}

void VulkanRHICommandList::bindUniformBuffer(uint32_t slot, const RHIBuffer& buffer) {
    (void)slot;
    if (!m_currentPipeline) return;
    const auto& vkBuf = static_cast<const VulkanRHIBuffer&>(buffer);
    VkDescriptorSet set = vkBuf.getUboSet();
    VkPipelineBindPoint bp = m_currentPipeline->isCompute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
    vkCmdBindDescriptorSets(m_cmd, bp, m_currentPipeline->layout.get(), 0, 1, &set, 0, nullptr);
}

void VulkanRHICommandList::bindStorageBuffer(uint32_t slot, const RHIBuffer& buffer) {
    if (!m_currentPipeline) return;
    const auto& vkBuf = static_cast<const VulkanRHIBuffer&>(buffer);
    if (m_currentPipeline->isCompute && (m_currentPipeline->numStorageBuffers > 1 || m_currentPipeline->numSampledTextures > 0 || m_currentPipeline->numStorageTextures > 0 || m_currentPipeline->usesAccelerationStructure)) {
        if (slot < MAX_BOUND_SLOTS) {
            m_boundStorageBuffers[slot] = &vkBuf;
            m_descriptorsDirty = true;
        }
        return;
    }
    VkDescriptorSet set = vkBuf.getSsboSet();
    VkPipelineBindPoint bp = m_currentPipeline->isCompute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
    uint32_t firstSet = m_currentPipeline->isCompute ? 0u : 1u;
    vkCmdBindDescriptorSets(m_cmd, bp, m_currentPipeline->layout.get(), firstSet, 1, &set, 0, nullptr);
}

void VulkanRHICommandList::bindTexture(uint32_t slot, const RHITexture& texture, const RHISampler& sampler) {
    if (slot >= MAX_BOUND_SLOTS) return;
    const auto& vkTex = static_cast<const VulkanRHITexture&>(texture);
    const auto& vkSamp = static_cast<const VulkanRHISampler&>(sampler);
    m_boundTextures[slot] = {true, vkTex.getVkImageView(), vkSamp.getVkSampler()};
    m_descriptorsDirty = true;
}

void VulkanRHICommandList::bindTextureMip(uint32_t slot, const RHITexture& texture, const RHISampler& sampler, uint32_t mipLevel) {
    if (slot >= MAX_BOUND_SLOTS) return;
    const auto& vkTex = static_cast<const VulkanRHITexture&>(texture);
    const auto& vkSamp = static_cast<const VulkanRHISampler&>(sampler);
    m_boundTextures[slot] = {true, vkTex.getMipView(mipLevel), vkSamp.getVkSampler()};
    m_descriptorsDirty = true;
}

void VulkanRHICommandList::bindStorageTexture(uint32_t slot, const RHITexture& texture) {
    if (slot >= MAX_BOUND_SLOTS) return;
    const auto& vkTex = static_cast<const VulkanRHITexture&>(texture);
    m_boundStorageImages[slot] = {true, vkTex.getVkImageView()};
    m_descriptorsDirty = true;
}

void VulkanRHICommandList::bindStorageTextureMip(uint32_t slot, const RHITexture& texture, uint32_t mipLevel) {
    if (slot >= MAX_BOUND_SLOTS) return;
    const auto& vkTex = static_cast<const VulkanRHITexture&>(texture);
    m_boundStorageImages[slot] = {true, vkTex.getMipView(mipLevel)};
    m_descriptorsDirty = true;
}

void VulkanRHICommandList::bindAccelerationStructure(uint32_t slot, const RHITopLevelAS& tlas) {
    m_boundTLAS = static_cast<const VulkanRHITopLevelAS*>(&tlas);
    m_boundTLASSlot = slot;
    m_descriptorsDirty = true;
}

void VulkanRHICommandList::buildBLAS(RHIBottomLevelAS& blas, const BLASDesc& desc) {
    const auto& ctx = m_device.getContext();
    if (!ctx.supportsHardwareRayTracing() || !desc.vertexBuffer || !desc.indexBuffer) return;
    auto& vkBlas = static_cast<VulkanRHIBottomLevelAS&>(blas);
    auto& vBuf = static_cast<const VulkanRHIBuffer&>(*desc.vertexBuffer);
    auto& iBuf = static_cast<const VulkanRHIBuffer&>(*desc.indexBuffer);

    VkBufferDeviceAddressInfo vAddrInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, vBuf.getVkBuffer()};
    VkBufferDeviceAddressInfo iAddrInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, iBuf.getVkBuffer()};
    VkDeviceAddress vAddr = ctx.vkGetBufferDeviceAddressKHR(ctx.getDevice(), &vAddrInfo) + desc.vertexOffset;
    VkDeviceAddress iAddr = ctx.vkGetBufferDeviceAddressKHR(ctx.getDevice(), &iAddrInfo) + desc.firstIndex * sizeof(uint32_t);

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geom.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    geom.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    geom.geometry.triangles.vertexData.deviceAddress = vAddr;
    geom.geometry.triangles.vertexStride = desc.vertexStride;
    geom.geometry.triangles.maxVertex = desc.vertexCount > 0 ? desc.vertexCount - 1 : 0;
    geom.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
    geom.geometry.triangles.indexData.deviceAddress = iAddr;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = desc.allowUpdate
        ? (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR)
        : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.dstAccelerationStructure = vkBlas.handle;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &geom;

    VkBufferDeviceAddressInfo scratchAddrInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, vkBlas.scratchBuffer.getBuffer()};
    buildInfo.scratchData.deviceAddress = ctx.vkGetBufferDeviceAddressKHR(ctx.getDevice(), &scratchAddrInfo);

    VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
    rangeInfo.primitiveCount = desc.indexCount / 3;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &rangeInfo;

    ctx.vkCmdBuildAccelerationStructuresKHR(m_cmd, 1, &buildInfo, &pRange);

    VkMemoryBarrier memBarrier{};
    memBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    memBarrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    memBarrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(m_cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &memBarrier, 0, nullptr, 0, nullptr);
}

void VulkanRHICommandList::buildTLAS(RHITopLevelAS& tlas, const std::vector<TLASInstance>& instances) {
    const auto& ctx = m_device.getContext();
    if (!ctx.supportsHardwareRayTracing()) return;
    auto& vkTlas = static_cast<VulkanRHITopLevelAS&>(tlas);
    uint32_t count = std::min(static_cast<uint32_t>(instances.size()), vkTlas.maxInstances);
    if (count == 0) return;

    std::vector<VkAccelerationStructureInstanceKHR> vkInst(count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& src = instances[i];
        const auto& vkBlas = static_cast<const VulkanRHIBottomLevelAS&>(*src.blas);
        std::memcpy(&vkInst[i].transform, src.transform3x4, sizeof(float) * 12);
        vkInst[i].instanceCustomIndex = src.customIndex;
        vkInst[i].mask = src.mask;
        vkInst[i].instanceShaderBindingTableRecordOffset = 0;
        vkInst[i].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        vkInst[i].accelerationStructureReference = vkBlas.deviceAddress;
    }
    vkTlas.instanceBuffer.copyFromHost(vkInst.data(), sizeof(VkAccelerationStructureInstanceKHR) * count);

    VkBufferDeviceAddressInfo instAddrInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, vkTlas.instanceBuffer.getBuffer()};
    VkDeviceAddress instAddr = ctx.vkGetBufferDeviceAddressKHR(ctx.getDevice(), &instAddrInfo);

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geom.geometry.instances.arrayOfPointers = VK_FALSE;
    geom.geometry.instances.data.deviceAddress = instAddr;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.dstAccelerationStructure = vkTlas.handle;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &geom;

    VkBufferDeviceAddressInfo scratchAddrInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, vkTlas.scratchBuffer.getBuffer()};
    buildInfo.scratchData.deviceAddress = ctx.vkGetBufferDeviceAddressKHR(ctx.getDevice(), &scratchAddrInfo);

    VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
    rangeInfo.primitiveCount = count;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &rangeInfo;

    ctx.vkCmdBuildAccelerationStructuresKHR(m_cmd, 1, &buildInfo, &pRange);

    VkMemoryBarrier memBarrier{};
    memBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    memBarrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    memBarrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(m_cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &memBarrier, 0, nullptr, 0, nullptr);
}

void VulkanRHICommandList::flushDynamicDescriptors() {
    if (!m_descriptorsDirty || !m_currentPipeline || m_currentPipeline->dynamicSetLayout == VK_NULL_HANDLE) {
        return;
    }

    VkDevice device = m_device.getContext().getDevice();
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = m_dynamicPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &m_currentPipeline->dynamicSetLayout;

    VkDescriptorSet set = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateDescriptorSets(device, &allocInfo, &set), "Failed to allocate dynamic texture descriptor set");

    std::vector<VkDescriptorBufferInfo> bufInfos;
    std::vector<VkDescriptorImageInfo> imgInfos;
    std::vector<VkWriteDescriptorSet> writes;
    bufInfos.reserve(MAX_BOUND_SLOTS);
    imgInfos.reserve(MAX_BOUND_SLOTS * 2);
    writes.reserve(MAX_BOUND_SLOTS * 3);

    if (!m_currentPipeline->isCompute) {
        for (uint32_t i = 0; i < m_currentPipeline->numSampledTextures; ++i) {
            if (!m_boundTextures[i].valid) continue;
            imgInfos.push_back({m_boundTextures[i].sampler, m_boundTextures[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = set;
            w.dstBinding = i;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.descriptorCount = 1;
            w.pImageInfo = &imgInfos.back();
            writes.push_back(w);
        }
        if (!writes.empty()) {
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        }
        vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_currentPipeline->layout.get(), 2, 1, &set, 0, nullptr);
    } else {
        for (uint32_t i = 0; i < m_currentPipeline->numStorageBuffers && i < MAX_BOUND_SLOTS; ++i) {
            if (!m_boundStorageBuffers[i]) continue;
            bufInfos.push_back({m_boundStorageBuffers[i]->getVkBuffer(), 0, static_cast<VkDeviceSize>(m_boundStorageBuffers[i]->getSize())});
            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = set;
            w.dstBinding = i;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.descriptorCount = 1;
            w.pBufferInfo = &bufInfos.back();
            writes.push_back(w);
        }
        uint32_t baseTex = m_currentPipeline->numStorageBuffers;
        uint32_t baseImg = baseTex + m_currentPipeline->numSampledTextures;
        for (uint32_t i = 0; i < m_currentPipeline->numSampledTextures; ++i) {
            uint32_t slot = baseTex + i;
            if (!m_boundTextures[slot].valid) continue;
            imgInfos.push_back({m_boundTextures[slot].sampler, m_boundTextures[slot].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = set;
            w.dstBinding = slot;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.descriptorCount = 1;
            w.pImageInfo = &imgInfos.back();
            writes.push_back(w);
        }
        for (uint32_t i = 0; i < m_currentPipeline->numStorageTextures; ++i) {
            uint32_t slot = baseImg + i;
            if (!m_boundStorageImages[slot].valid) continue;
            imgInfos.push_back({VK_NULL_HANDLE, m_boundStorageImages[slot].view, VK_IMAGE_LAYOUT_GENERAL});
            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = set;
            w.dstBinding = slot;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w.descriptorCount = 1;
            w.pImageInfo = &imgInfos.back();
            writes.push_back(w);
        }
        VkWriteDescriptorSetAccelerationStructureKHR asWrite{};
        VkAccelerationStructureKHR tlasHandle = VK_NULL_HANDLE;
        if (m_currentPipeline->usesAccelerationStructure && m_boundTLAS) {
            tlasHandle = m_boundTLAS->handle;
            asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
            asWrite.accelerationStructureCount = 1;
            asWrite.pAccelerationStructures = &tlasHandle;

            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.pNext = &asWrite;
            w.dstSet = set;
            w.dstBinding = m_boundTLASSlot;
            w.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            w.descriptorCount = 1;
            writes.push_back(w);
        }
        if (!writes.empty()) {
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        }
        vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_currentPipeline->layout.get(), 0, 1, &set, 0, nullptr);
    }

    m_descriptorsDirty = false;
}

void VulkanRHICommandList::pushConstants(ShaderStage stages, const void* data, size_t size) {
    if (!m_currentPipeline) return;
    vkCmdPushConstants(
        m_cmd,
        m_currentPipeline->layout.get(),
        toVkShaderStages(stages),
        0,
        static_cast<uint32_t>(size),
        data
    );
}

void VulkanRHICommandList::bindVertexBuffer(uint32_t binding, const RHIBuffer& buffer) {
    const auto& vkBuf = static_cast<const VulkanRHIBuffer&>(buffer);
    VkBuffer buf = vkBuf.getVkBuffer();
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(m_cmd, binding, 1, &buf, &offset);
}

void VulkanRHICommandList::bindIndexBuffer(const RHIBuffer& buffer) {
    const auto& vkBuf = static_cast<const VulkanRHIBuffer&>(buffer);
    vkCmdBindIndexBuffer(m_cmd, vkBuf.getVkBuffer(), 0, VK_INDEX_TYPE_UINT32);
}

void VulkanRHICommandList::draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex) {
    flushDynamicDescriptors();
    vkCmdDraw(m_cmd, vertexCount, instanceCount, firstVertex, 0);
}

void VulkanRHICommandList::drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex) {
    flushDynamicDescriptors();
    vkCmdDrawIndexed(m_cmd, indexCount, instanceCount, firstIndex, 0, 0);
}

void VulkanRHICommandList::drawIndexedIndirect(const RHIBuffer& argBuffer, size_t offset, uint32_t drawCount) {
    flushDynamicDescriptors();
    const auto& vkBuf = static_cast<const VulkanRHIBuffer&>(argBuffer);
    vkCmdDrawIndexedIndirect(m_cmd, vkBuf.getVkBuffer(), static_cast<VkDeviceSize>(offset), drawCount, sizeof(VkDrawIndexedIndirectCommand));
}

void VulkanRHICommandList::dispatch(uint32_t groupX, uint32_t groupY, uint32_t groupZ) {
    flushDynamicDescriptors();
    vkCmdDispatch(m_cmd, groupX, groupY, groupZ);
}

void VulkanRHICommandList::dispatchIndirect(const RHIBuffer& argBuffer, size_t offset) {
    flushDynamicDescriptors();
    const auto& vkBuf = static_cast<const VulkanRHIBuffer&>(argBuffer);
    vkCmdDispatchIndirect(m_cmd, vkBuf.getVkBuffer(), static_cast<VkDeviceSize>(offset));
}

void VulkanRHICommandList::bufferBarrier(const RHIBuffer& buffer) {
    const auto& vkBuf = static_cast<const VulkanRHIBuffer&>(buffer);
    VkBufferMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = vkBuf.getVkBuffer();
    barrier.offset = 0;
    barrier.size = VK_WHOLE_SIZE;

    vkCmdPipelineBarrier(
        m_cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
        0,
        0, nullptr,
        1, &barrier,
        0, nullptr
    );
}

void VulkanRHICommandList::textureBarrier(const RHITexture& texture, TextureLayout oldLayout, TextureLayout newLayout) {
    const auto& vkTex = static_cast<const VulkanRHITexture&>(texture);
    auto src = toVkLayoutInfo(oldLayout);
    auto dst = toVkLayoutInfo(newLayout);

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = src.layout;
    barrier.newLayout = dst.layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = vkTex.getVkImage();
    barrier.subresourceRange.aspectMask = vkTex.getAspectMask();
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = vkTex.getDesc().mipLevels;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = vkTex.getDesc().arrayLayers;
    barrier.srcAccessMask = src.access;
    barrier.dstAccessMask = dst.access;

    vkCmdPipelineBarrier(m_cmd, src.stage, dst.stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void VulkanRHICommandList::copyTexture(const RHITexture& src, const RHITexture& dst) {
    const auto& vkSrc = static_cast<const VulkanRHITexture&>(src);
    const auto& vkDst = static_cast<const VulkanRHITexture&>(dst);

    VkImageCopy region{};
    region.srcSubresource.aspectMask = vkSrc.getAspectMask();
    region.srcSubresource.mipLevel = 0;
    region.srcSubresource.baseArrayLayer = 0;
    region.srcSubresource.layerCount = 1;
    region.dstSubresource.aspectMask = vkDst.getAspectMask();
    region.dstSubresource.mipLevel = 0;
    region.dstSubresource.baseArrayLayer = 0;
    region.dstSubresource.layerCount = 1;
    region.extent = {
        std::min(vkSrc.getWidth(), vkDst.getWidth()),
        std::min(vkSrc.getHeight(), vkDst.getHeight()),
        1
    };

    vkCmdCopyImage(
        m_cmd,
        vkSrc.getVkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        vkDst.getVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1, &region
    );
}

void VulkanRHICommandList::generateMipmaps(RHITexture& texture) {
    auto& vkTex = static_cast<VulkanRHITexture&>(texture);
    uint32_t mips = vkTex.getMipLevels();
    if (mips <= 1) return;

    VkImage image = vkTex.getVkImage();
    uint32_t layers = vkTex.getArrayLayers();
    int32_t mipW = static_cast<int32_t>(vkTex.getWidth());
    int32_t mipH = static_cast<int32_t>(vkTex.getHeight());

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.image = image;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = vkTex.getAspectMask();
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = layers;
    barrier.subresourceRange.levelCount = 1;

    for (uint32_t i = 1; i < mips; ++i) {
        barrier.subresourceRange.baseMipLevel = i - 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(m_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

        VkImageBlit blit{};
        blit.srcOffsets[0] = {0, 0, 0};
        blit.srcOffsets[1] = {mipW, mipH, 1};
        blit.srcSubresource.aspectMask = vkTex.getAspectMask();
        blit.srcSubresource.mipLevel = i - 1;
        blit.srcSubresource.baseArrayLayer = 0;
        blit.srcSubresource.layerCount = layers;
        blit.dstOffsets[0] = {0, 0, 0};
        blit.dstOffsets[1] = {std::max(1, mipW / 2), std::max(1, mipH / 2), 1};
        blit.dstSubresource.aspectMask = vkTex.getAspectMask();
        blit.dstSubresource.mipLevel = i;
        blit.dstSubresource.baseArrayLayer = 0;
        blit.dstSubresource.layerCount = layers;

        vkCmdBlitImage(
            m_cmd,
            image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &blit,
            VK_FILTER_LINEAR
        );

        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(m_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

        if (mipW > 1) mipW /= 2;
        if (mipH > 1) mipH /= 2;
    }

    barrier.subresourceRange.baseMipLevel = mips - 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(m_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void VulkanRHICommandList::beginPassTimer(const char* name) {
    VkQueryPool qp = m_device.getQueryPool();
    if (qp == VK_NULL_HANDLE) return;
    uint32_t slot = m_device.allocPassTimerSlot(name);
    if (slot == UINT32_MAX) return;
    uint32_t qIdx = m_device.getCurrentFrameIndex() * VulkanDevice::QUERIES_PER_FRAME + 2 + slot * 2;
    vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, qIdx);
}

void VulkanRHICommandList::endPassTimer() {
    VkQueryPool qp = m_device.getQueryPool();
    if (qp == VK_NULL_HANDLE || !m_device.hasActivePassTimer()) return;
    uint32_t slot = m_device.getActivePassTimerSlot();
    uint32_t qIdx = m_device.getCurrentFrameIndex() * VulkanDevice::QUERIES_PER_FRAME + 2 + slot * 2 + 1;
    vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, qIdx);
    m_device.clearActivePassTimer();
}

VulkanDevice::VulkanDevice(GLFWwindow* window)
    : m_context(window, true) {
    m_swapchain = std::make_unique<VulkanSwapchain>(m_context, window);
    createDescriptorResources();
    createCommandBuffers();
    createSyncObjects();
    createTimestampQueryPool();
}

VulkanDevice::~VulkanDevice() {
    m_context.waitIdle();
    shutdownImGui();
    for (const auto& entry : m_framebufferCache) {
        if (entry.fb != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(m_context.getDevice(), entry.fb, nullptr);
        }
    }
    m_framebufferCache.clear();
    m_renderPassCache.clear();
    m_dynamicLayoutCache.clear();
    if (m_queryPool != VK_NULL_HANDLE) {
        vkDestroyQueryPool(m_context.getDevice(), m_queryPool, nullptr);
        m_queryPool = VK_NULL_HANDLE;
    }
}

void VulkanDevice::createDescriptorResources() {
    VkDevice device = m_context.getDevice();

    VkDescriptorSetLayoutBinding uboBinding{};
    uboBinding.binding = 0;
    uboBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboBinding.descriptorCount = 1;
    uboBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo uboLayoutInfo{};
    uboLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    uboLayoutInfo.bindingCount = 1;
    uboLayoutInfo.pBindings = &uboBinding;

    VkDescriptorSetLayout uboLayout = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &uboLayoutInfo, nullptr, &uboLayout), "Failed to create UBO descriptor set layout");
    m_uboSetLayout = vkh::DescriptorSetLayoutHandle(uboLayout, [device](VkDescriptorSetLayout l) {
        vkDestroyDescriptorSetLayout(device, l, nullptr);
    });

    VkDescriptorSetLayoutBinding ssboBinding{};
    ssboBinding.binding = 0;
    ssboBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    ssboBinding.descriptorCount = 1;
    ssboBinding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo ssboLayoutInfo{};
    ssboLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    ssboLayoutInfo.bindingCount = 1;
    ssboLayoutInfo.pBindings = &ssboBinding;

    VkDescriptorSetLayout ssboLayout = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &ssboLayoutInfo, nullptr, &ssboLayout), "Failed to create SSBO descriptor set layout");
    m_ssboSetLayout = vkh::DescriptorSetLayoutHandle(ssboLayout, [device](VkDescriptorSetLayout l) {
        vkDestroyDescriptorSetLayout(device, l, nullptr);
    });

    std::array<VkDescriptorPoolSize, 2> poolSizes{};
    poolSizes[0] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 256};
    poolSizes[1] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1024};

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    poolInfo.pPoolSizes = poolSizes.data();
    poolInfo.maxSets = 1280;

    VkDescriptorPool pool = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool), "Failed to create RHI descriptor pool");
    m_descriptorPool = vkh::DescriptorPoolHandle(pool, [device](VkDescriptorPool p) {
        vkDestroyDescriptorPool(device, p, nullptr);
    });

    auto createDynamicPool = [&]() {
        std::vector<VkDescriptorPoolSize> dynSizes = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 128},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64}
        };
        if (m_context.supportsHardwareRayTracing()) {
            dynSizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 32});
        }

        VkDescriptorPoolCreateInfo dynInfo{};
        dynInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dynInfo.poolSizeCount = static_cast<uint32_t>(dynSizes.size());
        dynInfo.pPoolSizes = dynSizes.data();
        dynInfo.maxSets = 128;

        VkDescriptorPool dp = VK_NULL_HANDLE;
        VK_CHECK(vkCreateDescriptorPool(device, &dynInfo, nullptr, &dp), "Failed to create dynamic descriptor pool");
        return vkh::DescriptorPoolHandle(dp, [device](VkDescriptorPool p) {
            vkDestroyDescriptorPool(device, p, nullptr);
        });
    };

    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_dynamicPools[i] = createDynamicPool();
    }
    m_immediateDynamicPool = createDynamicPool();
    m_auxDynamicPool = createDynamicPool();
}

VkDescriptorSetLayout VulkanDevice::getOrCreateGraphicsTexSetLayout(uint32_t numTextures) {
    uint64_t key = (1ull << 60) | static_cast<uint64_t>(numTextures);
    auto it = m_dynamicLayoutCache.find(key);
    if (it != m_dynamicLayoutCache.end()) {
        return it->second.get();
    }

    std::vector<VkDescriptorSetLayoutBinding> bindings(numTextures);
    for (uint32_t i = 0; i < numTextures; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT;
    }

    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = static_cast<uint32_t>(bindings.size());
    info.pBindings = bindings.data();

    VkDevice device = m_context.getDevice();
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout), "Failed to create graphics texture set layout");
    m_dynamicLayoutCache[key] = vkh::DescriptorSetLayoutHandle(layout, [device](VkDescriptorSetLayout l) {
        vkDestroyDescriptorSetLayout(device, l, nullptr);
    });
    return layout;
}

VkDescriptorSetLayout VulkanDevice::getOrCreateComputeSetLayout(uint32_t numStorageBuffers, uint32_t numSampledTextures, uint32_t numStorageTextures, bool usesAS) {
    uint64_t key = (2ull << 60) | (static_cast<uint64_t>(usesAS ? 1 : 0) << 56) |
                   (static_cast<uint64_t>(numStorageBuffers) << 32) |
                   (static_cast<uint64_t>(numSampledTextures) << 16) | static_cast<uint64_t>(numStorageTextures);
    auto it = m_dynamicLayoutCache.find(key);
    if (it != m_dynamicLayoutCache.end()) {
        return it->second.get();
    }

    std::vector<VkDescriptorSetLayoutBinding> bindings;
    uint32_t bindingIdx = 0;
    for (uint32_t i = 0; i < numStorageBuffers; ++i) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = bindingIdx++;
        b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b.descriptorCount = 1;
        b.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings.push_back(b);
    }
    for (uint32_t i = 0; i < numSampledTextures; ++i) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = bindingIdx++;
        b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b.descriptorCount = 1;
        b.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings.push_back(b);
    }
    for (uint32_t i = 0; i < numStorageTextures; ++i) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = bindingIdx++;
        b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b.descriptorCount = 1;
        b.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings.push_back(b);
    }
    if (usesAS) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = bindingIdx++;
        b.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        b.descriptorCount = 1;
        b.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings.push_back(b);
    }

    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = static_cast<uint32_t>(bindings.size());
    info.pBindings = bindings.data();

    VkDevice device = m_context.getDevice();
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout), "Failed to create compute set layout");
    m_dynamicLayoutCache[key] = vkh::DescriptorSetLayoutHandle(layout, [device](VkDescriptorSetLayout l) {
        vkDestroyDescriptorSetLayout(device, l, nullptr);
    });
    return layout;
}

VkRenderPass VulkanDevice::getOrCreateOffscreenRenderPass(
    const Format* colorFormats, uint32_t colorCount,
    bool hasDepth, Format depthFormat,
    bool clearColor, bool clearDepth
) {
    uint64_t key = (static_cast<uint64_t>(colorCount) << 56) |
                   (static_cast<uint64_t>(hasDepth ? 1 : 0) << 55) |
                   (static_cast<uint64_t>(depthFormat) << 47) |
                   (static_cast<uint64_t>(clearColor ? 1 : 0) << 46) |
                   (static_cast<uint64_t>(clearDepth ? 1 : 0) << 45);
    for (uint32_t i = 0; i < colorCount && i < 4; ++i) {
        key |= (static_cast<uint64_t>(colorFormats[i]) & 0xFFull) << (i * 8);
    }

    auto it = m_renderPassCache.find(key);
    if (it != m_renderPassCache.end()) {
        return it->second.get();
    }

    std::vector<VkAttachmentDescription> attachments;
    std::vector<VkAttachmentReference> colorRefs;
    for (uint32_t i = 0; i < colorCount; ++i) {
        VkAttachmentDescription colorAtt{};
        colorAtt.format = toVkFormat(colorFormats[i]);
        colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
        colorAtt.loadOp = clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        colorAtt.initialLayout = clearColor ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtt.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments.push_back(colorAtt);
        colorRefs.push_back({i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL});
    }

    VkAttachmentReference depthRef{colorCount, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    if (hasDepth) {
        VkAttachmentDescription depthAtt{};
        depthAtt.format = toVkFormat(depthFormat);
        depthAtt.samples = VK_SAMPLE_COUNT_1_BIT;
        depthAtt.loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depthAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depthAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthAtt.initialLayout = clearDepth ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthAtt.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        attachments.push_back(depthAtt);
    }

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = colorCount;
    subpass.pColorAttachments = colorRefs.empty() ? nullptr : colorRefs.data();
    subpass.pDepthStencilAttachment = hasDepth ? &depthRef : nullptr;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstAccessMask = ((colorCount > 0) ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : 0u) |
                        (hasDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0u);

    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = static_cast<uint32_t>(attachments.size());
    info.pAttachments = attachments.data();
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dep;

    VkDevice device = m_context.getDevice();
    VkRenderPass rp = VK_NULL_HANDLE;
    VK_CHECK(vkCreateRenderPass(device, &info, nullptr, &rp), "Failed to create offscreen render pass");
    m_renderPassCache[key] = vkh::RenderPassHandle(rp, [device](VkRenderPass p) {
        vkDestroyRenderPass(device, p, nullptr);
    });
    return rp;
}

VkFramebuffer VulkanDevice::getOrCreateFramebuffer(
    VkRenderPass rp,
    const VkImageView* colorViews, uint32_t colorCount,
    VkImageView depthView, uint32_t w, uint32_t h
) {
    for (const auto& entry : m_framebufferCache) {
        if (entry.rp != rp || entry.colorCount != colorCount || entry.depthView != depthView) continue;
        bool match = true;
        for (uint32_t i = 0; i < colorCount; ++i) {
            if (entry.colorViews[i] != colorViews[i]) {
                match = false;
                break;
            }
        }
        if (match) return entry.fb;
    }

    std::vector<VkImageView> views;
    FramebufferEntry newEntry{};
    newEntry.colorCount = colorCount;
    newEntry.depthView = depthView;
    newEntry.rp = rp;
    for (uint32_t i = 0; i < colorCount && i < 4; ++i) {
        newEntry.colorViews[i] = colorViews[i];
        views.push_back(colorViews[i]);
    }
    if (depthView != VK_NULL_HANDLE) views.push_back(depthView);

    VkFramebufferCreateInfo fbInfo{};
    fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbInfo.renderPass = rp;
    fbInfo.attachmentCount = static_cast<uint32_t>(views.size());
    fbInfo.pAttachments = views.data();
    fbInfo.width = w;
    fbInfo.height = h;
    fbInfo.layers = 1;

    VkFramebuffer fb = VK_NULL_HANDLE;
    VK_CHECK(vkCreateFramebuffer(m_context.getDevice(), &fbInfo, nullptr, &fb), "Failed to create offscreen framebuffer");
    newEntry.fb = fb;
    m_framebufferCache.push_back(newEntry);
    return fb;
}

void VulkanDevice::invalidateFramebuffersForView(VkImageView view) {
    VkDevice device = m_context.getDevice();
    m_framebufferCache.erase(
        std::remove_if(m_framebufferCache.begin(), m_framebufferCache.end(), [&](const FramebufferEntry& e) {
            bool hit = (e.depthView == view);
            for (uint32_t i = 0; i < e.colorCount; ++i) {
                if (e.colorViews[i] == view) hit = true;
            }
            if (hit) {
                if (e.fb != VK_NULL_HANDLE) {
                    vkDestroyFramebuffer(device, e.fb, nullptr);
                }
                return true;
            }
            return false;
        }),
        m_framebufferCache.end()
    );
}

void VulkanDevice::createCommandBuffers() {
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = m_context.getCommandPool();
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = MAX_FRAMES_IN_FLIGHT;

    VK_CHECK(vkAllocateCommandBuffers(m_context.getDevice(), &allocInfo, m_commandBuffers.data()), "Failed to allocate command buffers");

    allocInfo.commandBufferCount = 1;
    VK_CHECK(vkAllocateCommandBuffers(m_context.getDevice(), &allocInfo, &m_auxCommandBuffer), "Failed to allocate auxiliary command buffer");
}

void VulkanDevice::createSyncObjects() {
    VkDevice device = m_context.getDevice();
    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        VkSemaphore sem = VK_NULL_HANDLE;
        VK_CHECK(vkCreateSemaphore(device, &semInfo, nullptr, &sem), "Failed to create semaphore");
        m_imageAvailableSemaphores[i] = vkh::SemaphoreHandle(sem, [device](VkSemaphore s) { vkDestroySemaphore(device, s, nullptr); });

        VK_CHECK(vkCreateSemaphore(device, &semInfo, nullptr, &sem), "Failed to create semaphore");
        m_renderFinishedSemaphores[i] = vkh::SemaphoreHandle(sem, [device](VkSemaphore s) { vkDestroySemaphore(device, s, nullptr); });

        VkFence fence = VK_NULL_HANDLE;
        VK_CHECK(vkCreateFence(device, &fenceInfo, nullptr, &fence), "Failed to create fence");
        m_inFlightFences[i] = vkh::FenceHandle(fence, [device](VkFence f) { vkDestroyFence(device, f, nullptr); });
    }

    VkSemaphore sem = VK_NULL_HANDLE;
    VK_CHECK(vkCreateSemaphore(device, &semInfo, nullptr, &sem), "Failed to create aux semaphore");
    m_auxImageAvailableSem = vkh::SemaphoreHandle(sem, [device](VkSemaphore s) { vkDestroySemaphore(device, s, nullptr); });
    VK_CHECK(vkCreateSemaphore(device, &semInfo, nullptr, &sem), "Failed to create aux semaphore");
    m_auxRenderFinishedSem = vkh::SemaphoreHandle(sem, [device](VkSemaphore s) { vkDestroySemaphore(device, s, nullptr); });
    VkFence auxFence = VK_NULL_HANDLE;
    VK_CHECK(vkCreateFence(device, &fenceInfo, nullptr, &auxFence), "Failed to create aux fence");
    m_auxInFlightFence = vkh::FenceHandle(auxFence, [device](VkFence f) { vkDestroyFence(device, f, nullptr); });
}

void VulkanDevice::createTimestampQueryPool() {
    uint32_t queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m_context.getPhysicalDevice(), &queueFamilyCount, nullptr);
    std::vector<VkQueueFamilyProperties> props(queueFamilyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(m_context.getPhysicalDevice(), &queueFamilyCount, props.data());

    uint32_t gfxFamily = m_context.getQueueFamilies().graphicsFamily.value();
    if (gfxFamily < props.size() && props[gfxFamily].timestampValidBits > 0) {
        VkQueryPoolCreateInfo qpInfo{};
        qpInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        qpInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpInfo.queryCount = MAX_FRAMES_IN_FLIGHT * QUERIES_PER_FRAME;
        if (vkCreateQueryPool(m_context.getDevice(), &qpInfo, nullptr, &m_queryPool) != VK_SUCCESS) {
            m_queryPool = VK_NULL_HANDLE;
        }
    }
}

uint32_t VulkanDevice::allocPassTimerSlot(const char* name) {
    auto& names = m_framePassNames[m_currentFrame];
    if (names.size() >= MAX_PASS_TIMINGS) {
        m_activePassTimerSlot = UINT32_MAX;
        return UINT32_MAX;
    }
    uint32_t slot = static_cast<uint32_t>(names.size());
    names.emplace_back(name ? name : "Pass");
    m_activePassTimerSlot = slot;
    return slot;
}

float VulkanDevice::getAspectRatio() const {
    VkExtent2D extent = m_swapchain->getExtent();
    if (extent.height == 0) return 1.0f;
    return static_cast<float>(extent.width) / static_cast<float>(extent.height);
}

std::unique_ptr<RHIBuffer> VulkanDevice::createBuffer(size_t size, BufferUsage usage, MemoryUsage memoryUsage) {
    return std::make_unique<VulkanRHIBuffer>(
        m_context, size, usage, memoryUsage,
        m_descriptorPool.get(), m_uboSetLayout.get(), m_ssboSetLayout.get()
    );
}

void VulkanDevice::uploadBuffer(RHIBuffer& dst, const void* data, size_t size) {
    auto& vkDst = static_cast<VulkanRHIBuffer&>(dst);
    VulkanBuffer staging(
        m_context,
        static_cast<VkDeviceSize>(size),
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    staging.copyFromHost(data, static_cast<VkDeviceSize>(size));
    VulkanBuffer::copyBuffer(m_context, staging.getBuffer(), vkDst.getVkBuffer(), static_cast<VkDeviceSize>(size));
}

std::unique_ptr<RHITexture> VulkanDevice::createTexture(const TextureDesc& desc) {
    return std::make_unique<VulkanRHITexture>(*this, m_context, desc);
}

void VulkanDevice::uploadTexture(RHITexture& dst, const void* data, size_t size, uint32_t mipLevel, uint32_t arrayLayer) {
    auto& vkDst = static_cast<VulkanRHITexture&>(dst);
    VulkanBuffer staging(
        m_context,
        static_cast<VkDeviceSize>(size),
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    staging.copyFromHost(data, static_cast<VkDeviceSize>(size));

    uint32_t mw = std::max(1u, vkDst.getWidth() >> mipLevel);
    uint32_t mh = std::max(1u, vkDst.getHeight() >> mipLevel);

    VkCommandBuffer cmd = m_context.beginSingleTimeCommands();

    VkImageMemoryBarrier toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image = vkDst.getVkImage();
    toTransfer.subresourceRange.aspectMask = vkDst.getAspectMask();
    toTransfer.subresourceRange.baseMipLevel = mipLevel;
    toTransfer.subresourceRange.levelCount = 1;
    toTransfer.subresourceRange.baseArrayLayer = arrayLayer;
    toTransfer.subresourceRange.layerCount = 1;
    toTransfer.srcAccessMask = 0;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toTransfer);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = vkDst.getAspectMask();
    region.imageSubresource.mipLevel = mipLevel;
    region.imageSubresource.baseArrayLayer = arrayLayer;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {mw, mh, 1};
    vkCmdCopyBufferToImage(cmd, staging.getBuffer(), vkDst.getVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier toShader = toTransfer;
    toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toShader);

    m_context.executeSingleTimeCommands(cmd);
}

std::unique_ptr<RHISampler> VulkanDevice::createSampler(const SamplerDesc& desc) {
    return std::make_unique<VulkanRHISampler>(m_context, desc);
}

std::unique_ptr<RHIPipeline> VulkanDevice::createGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    VkDevice device = m_context.getDevice();
    auto pipe = std::make_unique<VulkanRHIPipeline>();
    pipe->isCompute = false;
    pipe->usesUBO = desc.usesUniformBuffer;
    pipe->usesSSBO = desc.usesStorageBuffer;
    pipe->numSampledTextures = desc.numSampledTextures;

    std::vector<VkDescriptorSetLayout> setLayouts;
    if (desc.numSampledTextures > 0) {
        setLayouts.push_back(m_uboSetLayout.get());
        setLayouts.push_back(m_ssboSetLayout.get());
        VkDescriptorSetLayout texLayout = getOrCreateGraphicsTexSetLayout(desc.numSampledTextures);
        pipe->dynamicSetLayout = texLayout;
        setLayouts.push_back(texLayout);
    } else {
        if (desc.usesUniformBuffer) setLayouts.push_back(m_uboSetLayout.get());
        if (desc.usesStorageBuffer) setLayouts.push_back(m_ssboSetLayout.get());
    }

    VkPushConstantRange pcRange{};
    pcRange.stageFlags = toVkShaderStages(desc.pushConstantStages);
    pcRange.offset = 0;
    pcRange.size = desc.pushConstantSize;

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = static_cast<uint32_t>(setLayouts.size());
    layoutInfo.pSetLayouts = setLayouts.empty() ? nullptr : setLayouts.data();
    layoutInfo.pushConstantRangeCount = (desc.pushConstantSize > 0) ? 1u : 0u;
    layoutInfo.pPushConstantRanges = (desc.pushConstantSize > 0) ? &pcRange : nullptr;

    VkPipelineLayout layout = VK_NULL_HANDLE;
    VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout), "Failed to create Vulkan graphics pipeline layout");
    pipe->layout = vkh::PipelineLayoutHandle(layout, [device](VkPipelineLayout l) {
        vkDestroyPipelineLayout(device, l, nullptr);
    });

    VkShaderModule vert = PipelineBuilder::createShaderModule(device, "shaders/" + desc.vertexShader + ".spv");
    VkShaderModule frag = desc.fragmentShader.empty()
        ? VK_NULL_HANDLE
        : PipelineBuilder::createShaderModule(device, "shaders/" + desc.fragmentShader + ".spv");

    std::vector<VkVertexInputBindingDescription> bindings;
    for (const auto& b : desc.vertexBindings) {
        bindings.push_back({
            b.binding,
            b.stride,
            b.inputRate == VertexInputRate::Instance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX
        });
    }

    std::vector<VkVertexInputAttributeDescription> attrs;
    for (const auto& a : desc.vertexAttributes) {
        attrs.push_back({a.location, a.binding, toVkFormat(a.format), a.offset});
    }

    uint32_t colorCount = desc.hasColor ? std::max(1u, std::min(desc.colorAttachmentCount, 4u)) : 0u;
    std::array<Format, 4> colorFmts = desc.colorFormats;
    if (desc.hasColor && desc.colorAttachmentCount <= 1) {
        colorFmts[0] = desc.colorFormat;
    }

    VkRenderPass targetRP = (desc.hasColor && colorCount == 1 && colorFmts[0] == Format::BGRA8_SRGB)
        ? m_swapchain->getRenderPass()
        : getOrCreateOffscreenRenderPass(colorFmts.data(), colorCount, desc.hasDepth, desc.depthFormat, true, true);

    PipelineBuilder builder;
    builder.setVertexShader(vert);
    if (frag != VK_NULL_HANDLE) {
        builder.setFragmentShader(frag);
    }
    builder.setVertexInput(bindings, attrs)
        .setCullMode(toVkCullMode(desc.cullMode))
        .setPolygonMode(toVkPolygonMode(desc.polygonMode))
        .setDepthState(desc.depthTestEnable, desc.depthWriteEnable, toVkCompareOp(desc.depthCompareOp))
        .setDepthBias(desc.depthBiasConstant, desc.depthBiasSlope)
        .setColorAttachmentCount(colorCount)
        .setBlendEnable(desc.blendEnable)
        .setPipelineLayout(layout)
        .setRenderPass(targetRP);

    try {
        VkPipeline vkPipe = builder.build(device);
        pipe->pipeline = vkh::PipelineHandle(vkPipe, [device](VkPipeline p) {
            vkDestroyPipeline(device, p, nullptr);
        });
    } catch (const std::exception& e) {
        if (desc.polygonMode == PolygonMode::Line) {
            std::cerr << "Wireframe mode not supported: " << e.what() << std::endl;
        } else {
            vkDestroyShaderModule(device, vert, nullptr);
            if (frag != VK_NULL_HANDLE) vkDestroyShaderModule(device, frag, nullptr);
            throw;
        }
    }

    vkDestroyShaderModule(device, vert, nullptr);
    if (frag != VK_NULL_HANDLE) vkDestroyShaderModule(device, frag, nullptr);
    return pipe;
}

std::unique_ptr<RHIPipeline> VulkanDevice::createComputePipeline(const ComputePipelineDesc& desc) {
    VkDevice device = m_context.getDevice();
    auto pipe = std::make_unique<VulkanRHIPipeline>();
    pipe->isCompute = true;
    pipe->usesUBO = desc.numUniformBuffers > 0;
    pipe->usesSSBO = desc.numStorageBuffers > 0;
    pipe->usesAccelerationStructure = desc.usesAccelerationStructure;
    pipe->numStorageBuffers = desc.numStorageBuffers;
    pipe->numSampledTextures = desc.numSampledTextures;
    pipe->numStorageTextures = desc.numStorageTextures;

    std::vector<VkDescriptorSetLayout> setLayouts;
    if (desc.numStorageBuffers > 1 || desc.numSampledTextures > 0 || desc.numStorageTextures > 0 || desc.usesAccelerationStructure) {
        VkDescriptorSetLayout compLayout = getOrCreateComputeSetLayout(
            desc.numStorageBuffers, desc.numSampledTextures, desc.numStorageTextures, desc.usesAccelerationStructure
        );
        pipe->dynamicSetLayout = compLayout;
        setLayouts.push_back(compLayout);
    } else if (desc.numStorageBuffers > 0) {
        setLayouts.push_back(m_ssboSetLayout.get());
    }

    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pcRange.offset = 0;
    pcRange.size = desc.pushConstantSize;

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = static_cast<uint32_t>(setLayouts.size());
    layoutInfo.pSetLayouts = setLayouts.empty() ? nullptr : setLayouts.data();
    layoutInfo.pushConstantRangeCount = (desc.pushConstantSize > 0) ? 1u : 0u;
    layoutInfo.pPushConstantRanges = (desc.pushConstantSize > 0) ? &pcRange : nullptr;

    VkPipelineLayout layout = VK_NULL_HANDLE;
    VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout), "Failed to create Vulkan compute pipeline layout");
    pipe->layout = vkh::PipelineLayoutHandle(layout, [device](VkPipelineLayout l) {
        vkDestroyPipelineLayout(device, l, nullptr);
    });

    VkShaderModule comp = PipelineBuilder::createShaderModule(device, "shaders/" + desc.computeShader + ".spv");
    VkPipeline vkPipe = PipelineBuilder::createComputePipeline(device, comp, layout);
    pipe->pipeline = vkh::PipelineHandle(vkPipe, [device](VkPipeline p) {
        vkDestroyPipeline(device, p, nullptr);
    });
    vkDestroyShaderModule(device, comp, nullptr);
    return pipe;
}

std::unique_ptr<RHIBottomLevelAS> VulkanDevice::createBLAS(const BLASDesc& desc) {
    if (!m_context.supportsHardwareRayTracing() || !desc.vertexBuffer || !desc.indexBuffer) {
        return nullptr;
    }
    auto blas = std::make_unique<VulkanRHIBottomLevelAS>();
    blas->device = m_context.getDevice();
    blas->destroyFn = m_context.vkDestroyAccelerationStructureKHR;

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geom.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    geom.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    geom.geometry.triangles.vertexStride = desc.vertexStride;
    geom.geometry.triangles.maxVertex = desc.vertexCount > 0 ? desc.vertexCount - 1 : 0;
    geom.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = desc.allowUpdate
        ? (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR)
        : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &geom;

    uint32_t primCount = desc.indexCount / 3;
    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{};
    sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    m_context.vkGetAccelerationStructureBuildSizesKHR(
        m_context.getDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &primCount, &sizeInfo
    );

    blas->storageBuffer.create(
        m_context, sizeInfo.accelerationStructureSize,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    );
    blas->scratchBuffer.create(
        m_context, std::max<VkDeviceSize>(256, sizeInfo.buildScratchSize),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    );

    VkAccelerationStructureCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = blas->storageBuffer.getBuffer();
    createInfo.size = sizeInfo.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VK_CHECK(m_context.vkCreateAccelerationStructureKHR(m_context.getDevice(), &createInfo, nullptr, &blas->handle),
             "Failed to create Vulkan BLAS");

    VkAccelerationStructureDeviceAddressInfoKHR addrInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, nullptr, blas->handle
    };
    blas->deviceAddress = m_context.vkGetAccelerationStructureDeviceAddressKHR(m_context.getDevice(), &addrInfo);
    return blas;
}

std::unique_ptr<RHITopLevelAS> VulkanDevice::createTLAS(uint32_t maxInstances) {
    if (!m_context.supportsHardwareRayTracing() || maxInstances == 0) {
        return nullptr;
    }
    auto tlas = std::make_unique<VulkanRHITopLevelAS>();
    tlas->device = m_context.getDevice();
    tlas->destroyFn = m_context.vkDestroyAccelerationStructureKHR;
    tlas->maxInstances = maxInstances;

    tlas->instanceBuffer.create(
        m_context, sizeof(VkAccelerationStructureInstanceKHR) * maxInstances,
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &geom;

    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{};
    sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    m_context.vkGetAccelerationStructureBuildSizesKHR(
        m_context.getDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &maxInstances, &sizeInfo
    );

    tlas->storageBuffer.create(
        m_context, sizeInfo.accelerationStructureSize,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    );
    tlas->scratchBuffer.create(
        m_context, std::max<VkDeviceSize>(256, sizeInfo.buildScratchSize),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    );

    VkAccelerationStructureCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = tlas->storageBuffer.getBuffer();
    createInfo.size = sizeInfo.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    VK_CHECK(m_context.vkCreateAccelerationStructureKHR(m_context.getDevice(), &createInfo, nullptr, &tlas->handle),
             "Failed to create Vulkan TLAS");

    return tlas;
}

RHICommandList* VulkanDevice::beginFrame(GLFWwindow* window, uint32_t& outFrameIndex) {
    VkDevice device = m_context.getDevice();
    VkFence fence = m_inFlightFences[m_currentFrame].get();
    vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);

    vkResetDescriptorPool(device, m_dynamicPools[m_currentFrame].get(), 0);

    if (m_queryPool != VK_NULL_HANDLE && m_frameHasTimestamps[m_currentFrame]) {
        const auto& names = m_framePassNames[m_currentFrame];
        uint32_t queryCount = 2 + static_cast<uint32_t>(names.size()) * 2;
        std::vector<uint64_t> timestamps(queryCount, 0);
        VkResult qRes = vkGetQueryPoolResults(
            device, m_queryPool, m_currentFrame * QUERIES_PER_FRAME, queryCount,
            sizeof(uint64_t) * queryCount, timestamps.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT
        );
        if (qRes == VK_SUCCESS) {
            double periodMs = static_cast<double>(m_context.getTimestampPeriod()) / 1e6;
            if (timestamps[1] >= timestamps[0]) {
                m_lastGpuFrameTimeMs = static_cast<double>(timestamps[1] - timestamps[0]) * periodMs;
            }
            m_lastPassTimings.clear();
            for (size_t p = 0; p < names.size(); ++p) {
                uint64_t t0 = timestamps[2 + p * 2];
                uint64_t t1 = timestamps[2 + p * 2 + 1];
                double ms = (t1 >= t0) ? static_cast<double>(t1 - t0) * periodMs : 0.0;
                m_lastPassTimings.push_back({names[p], ms});
            }
        }
    }
    m_framePassNames[m_currentFrame].clear();
    m_activePassTimerSlot = UINT32_MAX;

    VkResult result = vkAcquireNextImageKHR(
        device,
        m_swapchain->getSwapchain(),
        UINT64_MAX,
        m_imageAvailableSemaphores[m_currentFrame].get(),
        VK_NULL_HANDLE,
        &m_currentImageIndex
    );

    if (result == VK_ERROR_OUT_OF_DATE_KHR || m_framebufferResized) {
        m_framebufferResized = false;
        m_swapchain->recreate(m_context, window);
        return nullptr;
    } else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("Failed to acquire swapchain image!");
    }

    vkResetFences(device, 1, &fence);

    VkCommandBuffer cmd = m_commandBuffers[m_currentFrame];
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VK_CHECK(vkBeginCommandBuffer(cmd, &beginInfo), "Failed to begin command buffer recording");

    if (m_queryPool != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(cmd, m_queryPool, m_currentFrame * QUERIES_PER_FRAME, QUERIES_PER_FRAME);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queryPool, m_currentFrame * QUERIES_PER_FRAME);
    }

    outFrameIndex = m_currentFrame;
    m_activeCmdList = std::make_unique<VulkanRHICommandList>(*this, cmd, m_dynamicPools[m_currentFrame].get());
    return m_activeCmdList.get();
}

void VulkanDevice::endFrame(GLFWwindow* window) {
    VkCommandBuffer cmd = m_commandBuffers[m_currentFrame];

    if (m_queryPool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queryPool, m_currentFrame * QUERIES_PER_FRAME + 1);
        m_frameHasTimestamps[m_currentFrame] = true;
    }

    VK_CHECK(vkEndCommandBuffer(cmd), "Failed to end command buffer recording");

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

    VkSemaphore waitSemaphores[] = {m_imageAvailableSemaphores[m_currentFrame].get()};
    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;

    VkSemaphore signalSemaphores[] = {m_renderFinishedSemaphores[m_currentFrame].get()};
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;

    VK_CHECK(vkQueueSubmit(m_context.getGraphicsQueue(), 1, &submitInfo, m_inFlightFences[m_currentFrame].get()), "Failed to submit draw command buffer");

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;

    VkSwapchainKHR swapchains[] = {m_swapchain->getSwapchain()};
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapchains;
    presentInfo.pImageIndices = &m_currentImageIndex;

    VkResult result = vkQueuePresentKHR(m_context.getPresentQueue(), &presentInfo);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || m_framebufferResized) {
        m_framebufferResized = false;
        m_swapchain->recreate(m_context, window);
    } else if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to present swapchain image!");
    }

    m_activeCmdList.reset();
    m_currentFrame = (m_currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
}

RHICommandList* VulkanDevice::beginAuxiliaryPresent(GLFWwindow* window) {
    VkDevice device = m_context.getDevice();
    VkFence fence = m_auxInFlightFence.get();
    vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    vkResetDescriptorPool(device, m_auxDynamicPool.get(), 0);

    VkResult result = vkAcquireNextImageKHR(
        device,
        m_swapchain->getSwapchain(),
        UINT64_MAX,
        m_auxImageAvailableSem.get(),
        VK_NULL_HANDLE,
        &m_currentImageIndex
    );
    if (result == VK_ERROR_OUT_OF_DATE_KHR || m_framebufferResized) {
        m_framebufferResized = false;
        m_swapchain->recreate(m_context, window);
        return nullptr;
    } else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        return nullptr;
    }

    vkResetFences(device, 1, &fence);
    vkResetCommandBuffer(m_auxCommandBuffer, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VK_CHECK(vkBeginCommandBuffer(m_auxCommandBuffer, &beginInfo), "Failed to begin aux command buffer");

    m_auxCmdList = std::make_unique<VulkanRHICommandList>(*this, m_auxCommandBuffer, m_auxDynamicPool.get());
    return m_auxCmdList.get();
}

void VulkanDevice::endAuxiliaryPresent(GLFWwindow* window, double afterMinDurationSec) {
    (void)afterMinDurationSec;
    VK_CHECK(vkEndCommandBuffer(m_auxCommandBuffer), "Failed to end aux command buffer");

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    VkSemaphore waitSemaphores[] = {m_auxImageAvailableSem.get()};
    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &m_auxCommandBuffer;
    VkSemaphore signalSemaphores[] = {m_auxRenderFinishedSem.get()};
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;

    VK_CHECK(vkQueueSubmit(m_context.getGraphicsQueue(), 1, &submitInfo, m_auxInFlightFence.get()), "Failed to submit aux present");

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;
    VkSwapchainKHR swapchains[] = {m_swapchain->getSwapchain()};
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapchains;
    presentInfo.pImageIndices = &m_currentImageIndex;

    VkResult result = vkQueuePresentKHR(m_context.getPresentQueue(), &presentInfo);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || m_framebufferResized) {
        m_framebufferResized = false;
        m_swapchain->recreate(m_context, window);
    }
    m_auxCmdList.reset();
}

void VulkanDevice::executeImmediateCompute(const std::function<void(RHICommandList&)>& fn) {
    vkResetDescriptorPool(m_context.getDevice(), m_immediateDynamicPool.get(), 0);
    VkCommandBuffer cmd = m_context.beginSingleTimeCommands();
    VulkanRHICommandList cmdList(*this, cmd, m_immediateDynamicPool.get());
    fn(cmdList);
    m_context.executeSingleTimeCommands(cmd);
}

void VulkanDevice::initImGui(GLFWwindow* window) {
    if (m_imGuiInitialized) return;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    ImGui_ImplGlfw_InitForVulkan(window, true);

    ImGui_ImplVulkan_InitInfo initInfo{};
    initInfo.Instance = m_context.getInstance();
    initInfo.PhysicalDevice = m_context.getPhysicalDevice();
    initInfo.Device = m_context.getDevice();
    initInfo.QueueFamily = m_context.getQueueFamilies().graphicsFamily.value();
    initInfo.Queue = m_context.getGraphicsQueue();
    initInfo.RenderPass = m_swapchain->getRenderPass();
    initInfo.MinImageCount = 2;
    initInfo.ImageCount = static_cast<uint32_t>(m_swapchain->getImageCount());
    initInfo.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    initInfo.DescriptorPoolSize = 16;

    if (!ImGui_ImplVulkan_Init(&initInfo)) {
        throw std::runtime_error("Failed to initialize ImGui Vulkan backend");
    }
    ImGui_ImplVulkan_CreateFontsTexture();
    m_imGuiInitialized = true;
}

void VulkanDevice::beginImGuiFrame() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void VulkanDevice::renderImGui(RHICommandList& cmd) {
    ImGui::Render();
    auto& vkCmd = static_cast<VulkanRHICommandList&>(cmd);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), vkCmd.getVkCommandBuffer());
}

void VulkanDevice::shutdownImGui() {
    if (!m_imGuiInitialized) return;
    m_context.waitIdle();
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    m_imGuiInitialized = false;
}

} // namespace rhi
