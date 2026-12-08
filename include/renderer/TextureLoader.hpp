#pragma once

#include "rhi/RHITypes.hpp"
#include <cstdint>
#include <filesystem>
#include <vector>

struct LoadedImage {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t channels = 4; // 4 for RGBA8, 1 for R16 heightmaps
    rhi::Format format = rhi::Format::RGBA8_UNORM;
    std::vector<uint8_t> pixels;
    std::vector<uint16_t> height16;

    bool isValid() const {
        return width > 0 && height > 0 && (!pixels.empty() || !height16.empty());
    }
};

namespace TextureLoader {

LoadedImage loadImage(const std::filesystem::path& path);
LoadedImage loadHeightmap16(const std::filesystem::path& path);
void resizeNearestOrBilinearRGBA8(const LoadedImage& src, uint32_t targetW, uint32_t targetH, std::vector<uint8_t>& outRGBA);

} // namespace TextureLoader

