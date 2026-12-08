#pragma once

#include "rhi/RHIDevice.hpp"
#include "terrain/TerrainTypes.hpp"
#include <filesystem>
#include <string>
#include <vector>

class MaterialLibrary;

struct ContentBiomePreset {
    std::string packName;
    std::string name;
    uint32_t basePresetType = 0;
    float amplitude = 100.0f;
    float frequency = 1.0f;
    float warpStrength = 0.75f;
    float mountainPower = 1.6f;
    float waterHeight = 0.0f;
    float foliageDensity = 1.0f;
};

struct ContentMaterialOverride {
    uint32_t layer = 0;
    std::filesystem::path textureFolder;
};

struct ContentHeightmapDef {
    std::string name;
    std::filesystem::path path;
    float worldSize = 1024.0f;
    float heightScale = 140.0f;
};

struct ContentPackInfo {
    std::string id;
    std::string name;
    std::string version;
    std::string type; // "material", "biome", "heightmap", "mixed"
    std::filesystem::path rootDir;
    std::vector<ContentMaterialOverride> materials;
    std::vector<ContentBiomePreset> biomes;
    std::vector<ContentHeightmapDef> heightmaps;
    bool applied = false;
};

class ContentPackManager {
public:
    void scanDirectory(const std::filesystem::path& rootDir);
    void scanDefaultDirectories(const std::string& extraPluginDir = "");

    bool applyPack(size_t index, rhi::RHIDevice& device, MaterialLibrary& materials, TerrainConfig& config, std::string& outPresetName);
    bool applyBiomePreset(const ContentBiomePreset& biome, TerrainConfig& config, std::string& outPresetName);

    const std::vector<ContentPackInfo>& getPacks() const { return m_packs; }
    std::vector<ContentBiomePreset> getAllBiomes() const;

private:
    std::vector<ContentPackInfo> m_packs;
};

