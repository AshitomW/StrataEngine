#include "plugin/ContentPackManager.hpp"
#include "plugin/SimpleJson.hpp"
#include "renderer/MaterialLibrary.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

namespace {

std::string readTextFile(const std::filesystem::path& p) {
    std::ifstream f(p);
    if (!f.is_open()) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace

void ContentPackManager::scanDefaultDirectories(const std::string& extraPluginDir) {
    m_packs.clear();
    const std::vector<std::filesystem::path> dirs = {
        "plugins",
        "assets/packs",
        "../plugins",
        "../assets/packs"
    };
    for (const auto& d : dirs) {
        scanDirectory(d);
    }
    if (!extraPluginDir.empty()) {
        scanDirectory(extraPluginDir);
    }
}

void ContentPackManager::scanDirectory(const std::filesystem::path& rootDir) {
    std::error_code ec;
    if (!std::filesystem::exists(rootDir, ec) || !std::filesystem::is_directory(rootDir, ec)) {
        return;
    }

    for (const auto& entry : std::filesystem::directory_iterator(rootDir, ec)) {
        if (!entry.is_directory(ec)) continue;
        std::filesystem::path manifest = entry.path() / "pack.json";
        if (!std::filesystem::exists(manifest, ec)) continue;

        try {
            std::string raw = readTextFile(manifest);
            if (raw.empty()) continue;
            strata::JsonValue root = strata::SimpleJsonParser::parse(raw);
            if (!root.isObject()) continue;

            ContentPackInfo info;
            info.rootDir = std::filesystem::weakly_canonical(entry.path(), ec);
            info.id = root.get("id").asString(entry.path().filename().string());
            info.name = root.get("name").asString(info.id);
            info.version = root.get("version").asString("1.0.0");
            info.type = root.get("type").asString("mixed");

            bool duplicate = false;
            for (const auto& existing : m_packs) {
                if (existing.id == info.id) { duplicate = true; break; }
            }
            if (duplicate) continue;

            for (const auto& m : root.get("materials").asArray()) {
                ContentMaterialOverride ov;
                ov.layer = static_cast<uint32_t>(std::max(0, m.get("layer").asInt(0)));
                std::string rel = m.get("folder").asString("");
                if (!rel.empty()) {
                    ov.textureFolder = info.rootDir / rel;
                    info.materials.push_back(std::move(ov));
                }
            }

            for (const auto& b : root.get("biomes").asArray()) {
                ContentBiomePreset bp;
                bp.packName = info.name;
                bp.name = b.get("name").asString("Custom Biome");
                bp.basePresetType = static_cast<uint32_t>(std::max(0, b.get("basePresetType").asInt(0)));
                bp.amplitude = b.get("amplitude").asFloat(100.0f);
                bp.frequency = b.get("frequency").asFloat(1.0f);
                bp.warpStrength = b.get("warpStrength").asFloat(0.75f);
                bp.mountainPower = b.get("mountainPower").asFloat(1.6f);
                bp.waterHeight = b.get("waterHeight").asFloat(0.0f);
                bp.foliageDensity = b.get("foliageDensity").asFloat(1.0f);
                info.biomes.push_back(std::move(bp));
            }

            for (const auto& hm : root.get("heightmaps").asArray()) {
                ContentHeightmapDef hd;
                hd.name = hm.get("name").asString("DEM Heightmap");
                std::string rel = hm.get("file").asString("");
                hd.worldSize = hm.get("worldSize").asFloat(1024.0f);
                hd.heightScale = hm.get("heightScale").asFloat(140.0f);
                if (!rel.empty()) {
                    hd.path = info.rootDir / rel;
                    info.heightmaps.push_back(std::move(hd));
                }
            }

            std::cout << "[ContentPacks] Discovered \"" << info.name << "\" (" << info.id
                      << ", materials=" << info.materials.size()
                      << ", biomes=" << info.biomes.size() << ")" << std::endl;
            m_packs.push_back(std::move(info));
        } catch (const std::exception& e) {
            std::cerr << "[ContentPacks] Failed to parse " << manifest << ": " << e.what() << std::endl;
        }
    }
}

bool ContentPackManager::applyPack(
    size_t index,
    rhi::RHIDevice& device,
    MaterialLibrary& materials,
    TerrainConfig& config,
    std::string& outPresetName
) {
    if (index >= m_packs.size()) return false;
    ContentPackInfo& pack = m_packs[index];
    bool anyApplied = false;

    for (const auto& mat : pack.materials) {
        if (materials.loadLayerFromFolder(device, mat.layer, mat.textureFolder)) {
            anyApplied = true;
        }
    }
    if (!pack.biomes.empty()) {
        applyBiomePreset(pack.biomes[0], config, outPresetName);
        anyApplied = true;
    }
    pack.applied = anyApplied;
    return anyApplied;
}

bool ContentPackManager::applyBiomePreset(
    const ContentBiomePreset& biome,
    TerrainConfig& config,
    std::string& outPresetName
) {
    config.presetType = biome.basePresetType;
    config.amplitude = biome.amplitude;
    config.frequency = biome.frequency;
    config.warpStrength = biome.warpStrength;
    config.mountainPower = biome.mountainPower;
    config.waterHeight = biome.waterHeight;
    config.foliageDensity = biome.foliageDensity;
    config.updateFog();
    outPresetName = biome.name;
    return true;
}

std::vector<ContentBiomePreset> ContentPackManager::getAllBiomes() const {
    std::vector<ContentBiomePreset> out;
    for (const auto& p : m_packs) {
        for (const auto& b : p.biomes) {
            out.push_back(b);
        }
    }
    return out;
}

