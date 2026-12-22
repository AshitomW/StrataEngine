#include "renderer/TextureLoader.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#endif

namespace TextureLoader {

namespace {

std::vector<uint8_t> readBinaryFile(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return {};
    size_t sz = static_cast<size_t>(f.tellg());
    if (sz == 0) return {};
    std::vector<uint8_t> buf(sz);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

LoadedImage loadTGA(const std::vector<uint8_t>& data) {
    LoadedImage img;
    if (data.size() < 18) return img;
    uint8_t idLen = data[0];
    uint8_t imageType = data[2];
    uint16_t width = static_cast<uint16_t>(data[12] | (data[13] << 8));
    uint16_t height = static_cast<uint16_t>(data[14] | (data[15] << 8));
    uint8_t bpp = data[16];
    uint8_t desc = data[17];

    if (width == 0 || height == 0 || (bpp != 8 && bpp != 24 && bpp != 32)) return img;
    if (imageType != 2 && imageType != 3 && imageType != 10 && imageType != 11) return img;

    size_t offset = 18 + idLen;
    if (offset >= data.size()) return img;

    img.width = width;
    img.height = height;
    img.channels = 4;
    img.format = rhi::Format::RGBA8_UNORM;
    img.pixels.resize(static_cast<size_t>(width) * height * 4u);

    uint32_t bytesPerPx = bpp / 8u;
    size_t totalPx = static_cast<size_t>(width) * height;
    bool topOrigin = (desc & 0x20) != 0;

    auto writePx = [&](size_t idx, const uint8_t* p) {
        size_t x = idx % width;
        size_t y = idx / width;
        if (!topOrigin) y = height - 1 - y;
        size_t dst = (y * width + x) * 4u;
        if (bytesPerPx == 1) {
            img.pixels[dst + 0] = p[0];
            img.pixels[dst + 1] = p[0];
            img.pixels[dst + 2] = p[0];
            img.pixels[dst + 3] = 255;
        } else if (bytesPerPx == 3) {
            img.pixels[dst + 0] = p[2];
            img.pixels[dst + 1] = p[1];
            img.pixels[dst + 2] = p[0];
            img.pixels[dst + 3] = 255;
        } else {
            img.pixels[dst + 0] = p[2];
            img.pixels[dst + 1] = p[1];
            img.pixels[dst + 2] = p[0];
            img.pixels[dst + 3] = p[3];
        }
    };

    if (imageType == 2 || imageType == 3) {
        if (offset + totalPx * bytesPerPx > data.size()) return {};
        for (size_t i = 0; i < totalPx; ++i) {
            writePx(i, &data[offset + i * bytesPerPx]);
        }
    } else {
        size_t i = 0;
        while (i < totalPx && offset < data.size()) {
            uint8_t packet = data[offset++];
            uint32_t count = (packet & 0x7Fu) + 1u;
            if (packet & 0x80u) {
                if (offset + bytesPerPx > data.size()) return {};
                const uint8_t* px = &data[offset];
                offset += bytesPerPx;
                for (uint32_t k = 0; k < count && i < totalPx; ++k, ++i) {
                    writePx(i, px);
                }
            } else {
                for (uint32_t k = 0; k < count && i < totalPx; ++k, ++i) {
                    if (offset + bytesPerPx > data.size()) return {};
                    writePx(i, &data[offset]);
                    offset += bytesPerPx;
                }
            }
        }
    }
    return img;
}

LoadedImage loadPNM(const std::vector<uint8_t>& data) {
    LoadedImage img;
    if (data.size() < 4 || data[0] != 'P') return img;
    char fmt = static_cast<char>(data[1]);
    if (fmt != '5' && fmt != '6') return img;

    size_t pos = 2;
    auto nextToken = [&]() -> std::string {
        while (pos < data.size()) {
            if (data[pos] == '#') {
                while (pos < data.size() && data[pos] != '\n') ++pos;
            } else if (data[pos] <= ' ') {
                ++pos;
            } else {
                break;
            }
        }
        size_t start = pos;
        while (pos < data.size() && data[pos] > ' ') ++pos;
        return std::string(reinterpret_cast<const char*>(data.data() + start), pos - start);
    };

    std::string wStr = nextToken();
    std::string hStr = nextToken();
    std::string maxStr = nextToken();
    if (wStr.empty() || hStr.empty() || maxStr.empty() || pos >= data.size()) return img;
    ++pos; // single whitespace byte before binary raster

    uint32_t w = static_cast<uint32_t>(std::stoul(wStr));
    uint32_t h = static_cast<uint32_t>(std::stoul(hStr));
    uint32_t maxVal = static_cast<uint32_t>(std::stoul(maxStr));
    if (w == 0 || h == 0) return img;

    img.width = w;
    img.height = h;
    size_t pxCount = static_cast<size_t>(w) * h;

    if (fmt == '5') {
        if (maxVal > 255) {
            if (pos + pxCount * 2 > data.size()) return {};
            img.channels = 1;
            img.height16.resize(pxCount);
            img.pixels.resize(pxCount * 4);
            for (size_t i = 0; i < pxCount; ++i) {
                uint16_t v = static_cast<uint16_t>((data[pos + i * 2] << 8) | data[pos + i * 2 + 1]);
                img.height16[i] = v;
                uint8_t u8 = static_cast<uint8_t>(v >> 8);
                img.pixels[i * 4 + 0] = u8;
                img.pixels[i * 4 + 1] = u8;
                img.pixels[i * 4 + 2] = u8;
                img.pixels[i * 4 + 3] = 255;
            }
        } else {
            if (pos + pxCount > data.size()) return {};
            img.channels = 4;
            img.pixels.resize(pxCount * 4);
            for (size_t i = 0; i < pxCount; ++i) {
                uint8_t u8 = data[pos + i];
                img.pixels[i * 4 + 0] = u8;
                img.pixels[i * 4 + 1] = u8;
                img.pixels[i * 4 + 2] = u8;
                img.pixels[i * 4 + 3] = 255;
            }
        }
    } else {
        if (pos + pxCount * 3 > data.size()) return {};
        img.channels = 4;
        img.pixels.resize(pxCount * 4);
        for (size_t i = 0; i < pxCount; ++i) {
            img.pixels[i * 4 + 0] = data[pos + i * 3 + 0];
            img.pixels[i * 4 + 1] = data[pos + i * 3 + 1];
            img.pixels[i * 4 + 2] = data[pos + i * 3 + 2];
            img.pixels[i * 4 + 3] = 255;
        }
    }
    return img;
}

LoadedImage loadDDS(const std::vector<uint8_t>& data) {
    LoadedImage img;
    if (data.size() < 128 || std::memcmp(data.data(), "DDS ", 4) != 0) return img;
    auto readU32 = [&](size_t off) {
        return static_cast<uint32_t>(data[off]) | (static_cast<uint32_t>(data[off + 1]) << 8) |
               (static_cast<uint32_t>(data[off + 2]) << 16) | (static_cast<uint32_t>(data[off + 3]) << 24);
    };
    uint32_t h = readU32(12);
    uint32_t w = readU32(16);
    uint32_t fourCC = readU32(84);
    size_t payloadOffset = 128;

    rhi::Format fmt = rhi::Format::RGBA8_UNORM;
    if (fourCC == 0x30315844u) { // "DX10"
        if (data.size() < 148) return img;
        uint32_t dxgi = readU32(128);
        payloadOffset = 148;
        if (dxgi == 28) fmt = rhi::Format::RGBA8_UNORM;
        else if (dxgi == 29) fmt = rhi::Format::RGBA8_SRGB;
        else if (dxgi == 80) fmt = rhi::Format::BC5_UNORM;
        else if (dxgi == 98) fmt = rhi::Format::BC7_UNORM;
        else if (dxgi == 99) fmt = rhi::Format::BC7_SRGB;
        else return img;
    } else if (fourCC == 0) {
        fmt = rhi::Format::RGBA8_UNORM;
    } else {
        return img;
    }

    if (payloadOffset >= data.size() || w == 0 || h == 0) return img;
    img.width = w;
    img.height = h;
    img.format = fmt;
    img.pixels.assign(data.begin() + payloadOffset, data.end());
    return img;
}

#ifdef __APPLE__
LoadedImage loadAppleImageIO(const std::filesystem::path& path) {
    LoadedImage img;
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(path.string().c_str()),
        static_cast<CFIndex>(path.string().size()),
        false
    );
    if (!url) return img;

    CGImageSourceRef src = CGImageSourceCreateWithURL(url, nullptr);
    CFRelease(url);
    if (!src) return img;

    CGImageRef cgImg = CGImageSourceCreateImageAtIndex(src, 0, nullptr);
    CFRelease(src);
    if (!cgImg) return img;

    uint32_t w = static_cast<uint32_t>(CGImageGetWidth(cgImg));
    uint32_t h = static_cast<uint32_t>(CGImageGetHeight(cgImg));
    if (w == 0 || h == 0) {
        CGImageRelease(cgImg);
        return img;
    }

    img.width = w;
    img.height = h;
    img.channels = 4;
    img.format = rhi::Format::RGBA8_UNORM;
    img.pixels.resize(static_cast<size_t>(w) * h * 4u);

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(
        img.pixels.data(), w, h, 8, w * 4u, cs,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big
    );
    CGColorSpaceRelease(cs);
    if (ctx) {
        CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), cgImg);
        CGContextRelease(ctx);
    } else {
        img = {};
    }
    CGImageRelease(cgImg);
    return img;
}
#endif

} // namespace

LoadedImage loadImage(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".tga") {
        return loadTGA(readBinaryFile(path));
    }
    if (ext == ".ppm" || ext == ".pgm") {
        return loadPNM(readBinaryFile(path));
    }
    if (ext == ".dds") {
        return loadDDS(readBinaryFile(path));
    }
#ifdef __APPLE__
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tif" || ext == ".tiff" || ext == ".bmp") {
        return loadAppleImageIO(path);
    }
#endif
    return {};
}

LoadedImage loadHeightmap16(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    if (ext == ".r16" || ext == ".raw") {
        auto data = readBinaryFile(path);
        if (data.size() < 2) return {};
        size_t count = data.size() / 2;
        uint32_t side = static_cast<uint32_t>(std::round(std::sqrt(static_cast<double>(count))));
        if (static_cast<size_t>(side) * side != count) return {};
        LoadedImage img;
        img.width = side;
        img.height = side;
        img.channels = 1;
        img.height16.resize(count);
        std::memcpy(img.height16.data(), data.data(), count * 2);
        return img;
    }

    LoadedImage img = loadImage(path);
    if (!img.isValid()) return {};
    if (img.height16.empty() && !img.pixels.empty()) {
        size_t count = static_cast<size_t>(img.width) * img.height;
        img.height16.resize(count);
        for (size_t i = 0; i < count; ++i) {
            img.height16[i] = static_cast<uint16_t>(img.pixels[i * 4]) * 257u;
        }
    }
    return img;
}

void resizeNearestOrBilinearRGBA8(const LoadedImage& src, uint32_t targetW, uint32_t targetH, std::vector<uint8_t>& outRGBA) {
    outRGBA.resize(static_cast<size_t>(targetW) * targetH * 4u);
    if (src.width == targetW && src.height == targetH && src.pixels.size() == outRGBA.size()) {
        std::memcpy(outRGBA.data(), src.pixels.data(), outRGBA.size());
        return;
    }
    if (src.pixels.empty() || src.width == 0 || src.height == 0) {
        std::fill(outRGBA.begin(), outRGBA.end(), 128);
        return;
    }

    for (uint32_t y = 0; y < targetH; ++y) {
        float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(src.height) / static_cast<float>(targetH) - 0.5f;
        int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, static_cast<int>(src.height) - 1);
        int y1 = std::min(y0 + 1, static_cast<int>(src.height) - 1);
        float ty = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);

        for (uint32_t x = 0; x < targetW; ++x) {
            float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(src.width) / static_cast<float>(targetW) - 0.5f;
            int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, static_cast<int>(src.width) - 1);
            int x1 = std::min(x0 + 1, static_cast<int>(src.width) - 1);
            float tx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);

            const uint8_t* p00 = &src.pixels[(static_cast<size_t>(y0) * src.width + x0) * 4u];
            const uint8_t* p10 = &src.pixels[(static_cast<size_t>(y0) * src.width + x1) * 4u];
            const uint8_t* p01 = &src.pixels[(static_cast<size_t>(y1) * src.width + x0) * 4u];
            const uint8_t* p11 = &src.pixels[(static_cast<size_t>(y1) * src.width + x1) * 4u];

            size_t dst = (static_cast<size_t>(y) * targetW + x) * 4u;
            for (int c = 0; c < 4; ++c) {
                float top = p00[c] * (1.0f - tx) + p10[c] * tx;
                float bot = p01[c] * (1.0f - tx) + p11[c] * tx;
                float val = top * (1.0f - ty) + bot * ty;
                outRGBA[dst + c] = static_cast<uint8_t>(std::clamp(std::round(val), 0.0f, 255.0f));
            }
        }
    }
}

} // namespace TextureLoader

