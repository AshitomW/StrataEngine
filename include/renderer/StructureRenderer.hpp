#pragma once

#include "rhi/RHIDevice.hpp"
#include "renderer/FrameContext.hpp"
#include "renderer/FoliageRenderer.hpp"
#include <array>
#include <memory>
#include <unordered_map>
#include <vector>
#include <glm/glm.hpp>

enum StructureCategory : uint32_t {
    STRUCT_CAT_FORESTS      = 0,
    STRUCT_CAT_WATER_BODIES = 1,
    STRUCT_CAT_MOUNTAINS    = 2,
    STRUCT_CAT_CAVES        = 3,
    STRUCT_CAT_SETTLEMENTS  = 4,
    STRUCT_CAT_INFRA        = 5,
    STRUCT_CAT_AGRICULTURE  = 6,
    STRUCT_CAT_ROCK_DESERT  = 7,
    STRUCT_CAT_WETLANDS     = 8,
    STRUCT_CAT_RUINS        = 9,
    STRUCT_CAT_COUNT        = 10
};

struct StructureVertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::vec3 color;
    glm::vec2 uv{0.0f, 0.0f};
    float matId = 0.0f;
};

struct StructureInstance {
    glm::vec4 posScale; // xyz: world origin, w: uniform scale
    glm::vec4 params;   // x: yaw rad, y: modelId, z: colorVar, w: categoryId
};

struct StructureCollider {
    glm::vec3 pos{0.0f};
    float yaw = 0.0f;
    glm::vec3 halfExtents{2.0f}; // half-width, base-to-top height, half-depth
    float deckTopY = 0.0f;       // absolute Y of walkable top deck if isWalkableDeck
    bool isWalkableDeck = false;
    bool isHollowPassage = false;
    bool blocksFoliage = true;
    uint32_t category = 0;
};

struct StructureZoneBox {
    glm::vec2 center{0.0f};
    float radius = 16.0f;
    int preferredZone = 0; // matches FoliageSiteHint::preferredZone
    float densityBoost = 1.0f;
};

struct ChunkStructureData {
    std::vector<StructureInstance> instances;
    std::vector<StructureCollider> colliders;
    std::vector<StructureZoneBox> zones;
};

class StructureRenderer {
public:
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
    static constexpr size_t NUM_MODELS = 18;

    explicit StructureRenderer(rhi::RHIDevice& device);
    ~StructureRenderer() = default;

    StructureRenderer(const StructureRenderer&) = delete;
    StructureRenderer& operator=(const StructureRenderer&) = delete;

    void updateInstances(const std::vector<glm::vec2>& chunkOrigins, const TerrainConfig& config);
    void ensureFrameBuffersUploaded(rhi::RHIDevice& device, uint32_t frameIndex);

    void recordRenderCommands(const FrameContext& frame);
    void recordShadowCommands(rhi::RHICommandList& cmd, uint32_t frameIndex, uint32_t cascadeIndex);

    FoliageSiteHint queryFoliageHint(glm::vec2 worldXZ) const;

    void resolvePlayerCollision(
        glm::vec3& feetPos,
        float playerRadius,
        float stepHeight,
        float& outDeckY,
        bool& outOnStructure
    ) const;

    const rhi::RHIBuffer& getVertexBuffer() const { return *m_vertexBuffer; }
    uint32_t getVertexCount() const { return m_vertexCount; }
    const rhi::RHIBuffer& getIndexBuffer() const { return *m_indexBuffer; }
    const std::vector<ModelMesh>& getModelMeshes() const { return m_modelMeshes; }
    const std::vector<std::vector<StructureInstance>>& getInstancesByType() const { return m_instancesByType; }

private:
    void createModels(rhi::RHIDevice& device);
    void createPipeline(rhi::RHIDevice& device);
    void generateStructuresForChunk(glm::vec2 chunkOrigin, const TerrainConfig& config, ChunkStructureData& outData);
    uint64_t packChunkKey(glm::vec2 origin) const;

private:
    std::unique_ptr<rhi::RHIPipeline> m_pipeline;
    std::unique_ptr<rhi::RHIBuffer> m_vertexBuffer;
    std::unique_ptr<rhi::RHIBuffer> m_indexBuffer;
    uint32_t m_vertexCount = 0;

    std::vector<ModelMesh> m_modelMeshes;

    struct StructureScatterKey {
        uint32_t seed = 0;
        uint32_t presetType = 9999;
        float waterHeight = -9999.0f;
        float structureDensity = -1.0f;
        bool showStructures = true;
        uint32_t categoryMask = 0;
        float amplitude = -1.0f;
        float frequency = -1.0f;
        float warpStrength = -1.0f;
        float mountainPower = -1.0f;

        bool operator==(const StructureScatterKey& o) const {
            return seed == o.seed && presetType == o.presetType && waterHeight == o.waterHeight &&
                structureDensity == o.structureDensity && showStructures == o.showStructures &&
                categoryMask == o.categoryMask && amplitude == o.amplitude &&
                frequency == o.frequency && warpStrength == o.warpStrength && mountainPower == o.mountainPower;
        }
    };

    StructureScatterKey m_cachedKey{};
    std::unordered_map<uint64_t, ChunkStructureData> m_chunkCache;
    std::vector<std::vector<StructureInstance>> m_instancesByType;
    std::array<std::array<std::unique_ptr<rhi::RHIBuffer>, MAX_FRAMES_IN_FLIGHT>, NUM_MODELS> m_instanceBuffers;
    std::array<uint32_t, NUM_MODELS> m_instanceCounts{};
    std::array<bool, MAX_FRAMES_IN_FLIGHT> m_frameBufferDirty{false, false};
};
