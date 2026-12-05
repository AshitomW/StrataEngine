#include "renderer/StructureRenderer.hpp"
#include "renderer/AtmosphereRenderer.hpp"
#include "renderer/MaterialLibrary.hpp"
#include "renderer/ShadowRenderer.hpp"
#include "terrain/TerrainNoiseCPU.hpp"
#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_set>

StructureRenderer::StructureRenderer(rhi::RHIDevice& device) {
    createModels(device);
    createPipeline(device);
    m_instancesByType.resize(NUM_MODELS);
}

void StructureRenderer::createModels(rhi::RHIDevice& device) {
    std::vector<StructureVertex> vertices;
    std::vector<uint32_t> indices;
    m_modelMeshes.resize(NUM_MODELS);

    auto addTri = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
                      const glm::vec3& col, const glm::vec2& uva, const glm::vec2& uvb, const glm::vec2& uvc,
                      float matId) {
        glm::vec3 n = glm::cross(b - a, c - a);
        float len = glm::length(n);
        n = (len > 1e-6f) ? (n / len) : glm::vec3(0.0f, 1.0f, 0.0f);
        uint32_t base = static_cast<uint32_t>(vertices.size());
        vertices.push_back({a, n, col, uva, matId});
        vertices.push_back({b, n, col, uvb, matId});
        vertices.push_back({c, n, col, uvc, matId});
        indices.push_back(base);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
    };

    auto addQuad = [&](const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3,
                       const glm::vec3& col, float matId, float uvScaleX = 1.0f, float uvScaleY = 1.0f) {
        addTri(p0, p1, p2, col, {0.0f, 0.0f}, {uvScaleX, 0.0f}, {uvScaleX, uvScaleY}, matId);
        addTri(p0, p2, p3, col, {0.0f, 0.0f}, {uvScaleX, uvScaleY}, {0.0f, uvScaleY}, matId);
    };

    auto addBox = [&](glm::vec3 minP, glm::vec3 maxP, glm::vec3 col, float matId, float uvScale = 0.5f) {
        float sx = std::max(0.25f, (maxP.x - minP.x) * uvScale);
        float sy = std::max(0.25f, (maxP.y - minP.y) * uvScale);
        float sz = std::max(0.25f, (maxP.z - minP.z) * uvScale);
        // +Y (top) & -Y (bottom)
        addQuad({minP.x, maxP.y, maxP.z}, {maxP.x, maxP.y, maxP.z}, {maxP.x, maxP.y, minP.z}, {minP.x, maxP.y, minP.z}, col * 1.05f, matId, sx, sz);
        addQuad({minP.x, minP.y, minP.z}, {maxP.x, minP.y, minP.z}, {maxP.x, minP.y, maxP.z}, {minP.x, minP.y, maxP.z}, col * 0.75f, matId, sx, sz);
        // +Z & -Z
        addQuad({minP.x, minP.y, maxP.z}, {maxP.x, minP.y, maxP.z}, {maxP.x, maxP.y, maxP.z}, {minP.x, maxP.y, maxP.z}, col, matId, sx, sy);
        addQuad({maxP.x, minP.y, minP.z}, {minP.x, minP.y, minP.z}, {minP.x, maxP.y, minP.z}, {maxP.x, maxP.y, minP.z}, col * 0.92f, matId, sx, sy);
        // +X & -X
        addQuad({maxP.x, minP.y, maxP.z}, {maxP.x, minP.y, minP.z}, {maxP.x, maxP.y, minP.z}, {maxP.x, maxP.y, maxP.z}, col * 0.96f, matId, sz, sy);
        addQuad({minP.x, minP.y, minP.z}, {minP.x, minP.y, maxP.z}, {minP.x, maxP.y, maxP.z}, {minP.x, maxP.y, minP.z}, col * 0.88f, matId, sz, sy);
    };

    auto addGableRoof = [&](glm::vec3 minP, glm::vec3 maxP, float ridgeY, glm::vec3 col, float matId) {
        float midX = 0.5f * (minP.x + maxP.x);
        float z0 = minP.z, z1 = maxP.z;
        addQuad({minP.x, minP.y, z0}, {minP.x, minP.y, z1}, {midX, ridgeY, z1}, {midX, ridgeY, z0}, col * 1.05f, matId, 2.0f, 1.5f);
        addQuad({maxP.x, minP.y, z1}, {maxP.x, minP.y, z0}, {midX, ridgeY, z0}, {midX, ridgeY, z1}, col * 0.92f, matId, 2.0f, 1.5f);
        addTri({minP.x, minP.y, z1}, {maxP.x, minP.y, z1}, {midX, ridgeY, z1}, col * 0.88f, {0, 0}, {1, 0}, {0.5f, 1}, matId);
        addTri({maxP.x, minP.y, z0}, {minP.x, minP.y, z0}, {midX, ridgeY, z0}, col * 0.85f, {0, 0}, {1, 0}, {0.5f, 1}, matId);
    };

    auto addCylinder = [&](glm::vec3 baseCenter, float rBot, float rTop, float height, int sides, glm::vec3 col, float matId, bool capTop = true) {
        for (int i = 0; i < sides; ++i) {
            float a0 = static_cast<float>(i) / static_cast<float>(sides) * 6.283185f;
            float a1 = static_cast<float>(i + 1) / static_cast<float>(sides) * 6.283185f;
            glm::vec3 p0 = baseCenter + glm::vec3(std::cos(a0) * rBot, 0.0f, std::sin(a0) * rBot);
            glm::vec3 p1 = baseCenter + glm::vec3(std::cos(a1) * rBot, 0.0f, std::sin(a1) * rBot);
            glm::vec3 p2 = baseCenter + glm::vec3(std::cos(a1) * rTop, height, std::sin(a1) * rTop);
            glm::vec3 p3 = baseCenter + glm::vec3(std::cos(a0) * rTop, height, std::sin(a0) * rTop);
            addQuad(p0, p1, p2, p3, col, matId, 1.0f, 1.5f);
            if (capTop) {
                addTri(baseCenter + glm::vec3(0.0f, height, 0.0f), p3, p2, col * 1.06f, {0.5f, 0.5f}, {0, 0}, {1, 0}, matId);
            }
        }
    };

    auto addConeRoof = [&](glm::vec3 baseCenter, float radius, float height, int sides, glm::vec3 col, float matId) {
        glm::vec3 apex = baseCenter + glm::vec3(0.0f, height, 0.0f);
        for (int i = 0; i < sides; ++i) {
            float a0 = static_cast<float>(i) / static_cast<float>(sides) * 6.283185f;
            float a1 = static_cast<float>(i + 1) / static_cast<float>(sides) * 6.283185f;
            glm::vec3 p0 = baseCenter + glm::vec3(std::cos(a0) * radius, 0.0f, std::sin(a0) * radius);
            glm::vec3 p1 = baseCenter + glm::vec3(std::cos(a1) * radius, 0.0f, std::sin(a1) * radius);
            addTri(p0, p1, apex, col, {0, 0}, {1, 0}, {0.5f, 1}, matId);
        }
    };

    const glm::vec3 cStone(0.42f, 0.41f, 0.39f);
    const glm::vec3 cDarkStone(0.28f, 0.28f, 0.30f);
    const glm::vec3 cTimber(0.36f, 0.23f, 0.13f);
    const glm::vec3 cPlaster(0.76f, 0.72f, 0.63f);
    const glm::vec3 cRoofRed(0.56f, 0.21f, 0.14f);
    const glm::vec3 cRoofSlate(0.22f, 0.25f, 0.30f);
    const glm::vec3 cSteel(0.30f, 0.33f, 0.36f);
    const glm::vec3 cSand(0.62f, 0.36f, 0.21f);
    const glm::vec3 cWarmGlow(1.0f, 0.72f, 0.30f);
    const glm::vec3 cMossStone(0.34f, 0.38f, 0.30f);
    const glm::vec3 cWaterFoam(0.85f, 0.93f, 0.98f);

    // 0: Village Cottage
    m_modelMeshes[0].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-3.2f, -1.8f, -2.6f}, {3.2f, 0.45f, 2.6f}, cStone, 0.0f);
    addBox({-2.9f, 0.45f, -2.3f}, {2.9f, 3.2f, 2.3f}, cPlaster, 1.0f);
    addGableRoof({-3.3f, 3.1f, -2.65f}, {3.3f, 3.1f, 2.65f}, 5.2f, cRoofRed, 2.0f);
    addBox({1.3f, 3.1f, -0.8f}, {2.1f, 5.7f, 0.0f}, cDarkStone, 0.0f); // Chimney
    addBox({-0.55f, 0.45f, 2.28f}, {0.55f, 2.2f, 2.42f}, cTimber, 1.0f); // Front door
    addBox({-2.1f, 1.3f, 2.28f}, {-1.2f, 2.2f, 2.42f}, cWarmGlow, 5.0f); // Window L
    addBox({1.2f, 1.3f, 2.28f}, {2.1f, 2.2f, 2.42f}, cWarmGlow, 5.0f);  // Window R
    addBox({-2.1f, 1.3f, -2.42f}, {-1.2f, 2.2f, -2.28f}, cWarmGlow, 5.0f);
    m_modelMeshes[0].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[0].firstIndex;

    // 1: Town Hall / 2-Story Building
    m_modelMeshes[1].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-5.2f, -1.8f, -3.8f}, {5.2f, 3.1f, 3.8f}, cStone, 0.0f);
    addBox({-5.5f, 3.1f, -4.1f}, {5.5f, 6.2f, 4.1f}, cPlaster, 1.0f);
    addGableRoof({-5.9f, 6.1f, -4.4f}, {5.9f, 6.1f, 4.4f}, 9.1f, cRoofSlate, 2.0f);
    addBox({-1.1f, 7.6f, -1.1f}, {1.1f, 10.6f, 1.1f}, cTimber, 1.0f);
    addConeRoof({0.0f, 10.6f, 0.0f}, 1.5f, 2.5f, 6, cRoofSlate, 2.0f);
    addBox({-0.8f, 0.0f, 3.78f}, {0.8f, 2.4f, 3.98f}, cTimber, 1.0f);
    for (int wx = -3; wx <= 3; wx += 2) {
        addBox({wx - 0.35f, 3.8f, 4.05f}, {wx + 0.35f, 4.9f, 4.18f}, cWarmGlow, 5.0f);
        addBox({wx - 0.35f, 3.8f, -4.18f}, {wx + 0.35f, 4.9f, -4.05f}, cWarmGlow, 5.0f);
    }
    m_modelMeshes[1].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[1].firstIndex;

    // 2: Farm Barn & Grain Silo
    m_modelMeshes[2].firstIndex = static_cast<uint32_t>(indices.size());
    glm::vec3 cBarnRed(0.54f, 0.14f, 0.11f);
    addBox({-4.6f, -1.6f, -3.5f}, {3.2f, 0.35f, 3.5f}, cStone, 0.0f);
    addBox({-4.4f, 0.35f, -3.3f}, {3.0f, 4.3f, 3.3f}, cBarnRed, 1.0f);
    addGableRoof({-4.7f, 4.2f, -3.6f}, {3.3f, 4.2f, 3.6f}, 7.1f, cDarkStone, 2.0f);
    addCylinder({4.8f, -1.5f, 0.0f}, 1.55f, 1.50f, 7.2f, 10, cSteel, 3.0f, false);
    addConeRoof({4.8f, 5.7f, 0.0f}, 1.65f, 1.8f, 10, cSteel, 3.0f);
    m_modelMeshes[2].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[2].firstIndex;

    // 3: Windmill
    m_modelMeshes[3].firstIndex = static_cast<uint32_t>(indices.size());
    addCylinder({0.0f, -1.8f, 0.0f}, 2.8f, 1.6f, 10.2f, 8, cPlaster, 0.0f, true);
    addConeRoof({0.0f, 8.4f, 0.0f}, 2.0f, 2.4f, 8, cRoofSlate, 2.0f);
    addBox({-0.35f, 7.1f, 1.5f}, {0.35f, 7.8f, 2.4f}, cTimber, 1.0f); // Hub
    glm::vec3 cSailCloth(0.84f, 0.80f, 0.72f);
    for (int s = 0; s < 4; ++s) {
        float ang = static_cast<float>(s) * (3.1415926f * 0.5f) + 0.35f;
        glm::vec3 dir(std::cos(ang), std::sin(ang), 0.0f);
        glm::vec3 perp(-dir.y, dir.x, 0.0f);
        glm::vec3 hub(0.0f, 7.45f, 2.25f);
        glm::vec3 tip = hub + dir * 4.8f;
        addQuad(hub - perp * 0.14f, hub + perp * 0.14f, tip + perp * 0.14f, tip - perp * 0.14f, cTimber, 1.0f);
        addQuad(hub + dir * 0.9f, hub + dir * 0.9f + perp * 0.95f, tip + perp * 0.95f, tip, cSailCloth, 2.0f);
    }
    m_modelMeshes[3].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[3].firstIndex;

    // 4: Stone/Timber Arch Bridge (walkable flat deck at y = +2.6m)
    m_modelMeshes[4].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-8.2f, 1.9f, -2.2f}, {8.2f, 2.6f, 2.2f}, cStone, 0.0f); // Main walkable deck
    addBox({-8.2f, 2.6f, -2.2f}, {8.2f, 3.35f, -1.9f}, cDarkStone, 0.0f); // Parapet N
    addBox({-8.2f, 2.6f, 1.9f}, {8.2f, 3.35f, 2.2f}, cDarkStone, 0.0f);  // Parapet S
    addBox({-8.4f, -3.5f, -2.2f}, {-5.6f, 2.1f, 2.2f}, cDarkStone, 0.0f); // Abutment L
    addBox({-1.6f, -4.0f, -2.1f}, {1.6f, 2.0f, 2.1f}, cDarkStone, 0.0f);  // Mid pier
    addBox({5.6f, -3.5f, -2.2f}, {8.4f, 2.1f, 2.2f}, cDarkStone, 0.0f);   // Abutment R
    addBox({-10.2f, 0.1f, -2.0f}, {-8.0f, 2.6f, 2.0f}, cStone, 0.0f);    // Ramp skirt L
    addBox({8.0f, 0.1f, -2.0f}, {10.2f, 2.6f, 2.0f}, cStone, 0.0f);      // Ramp skirt R
    m_modelMeshes[4].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[4].firstIndex;

    // 5: Cobblestone Road / Boardwalk Segment (walkable at y = +0.28m)
    m_modelMeshes[5].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-7.5f, -0.8f, -1.9f}, {7.5f, 0.28f, 1.9f}, cStone, 0.0f);
    addBox({-7.5f, 0.0f, -2.1f}, {7.5f, 0.42f, -1.85f}, cDarkStone, 0.0f);
    addBox({-7.5f, 0.0f, 1.85f}, {7.5f, 0.42f, 2.1f}, cDarkStone, 0.0f);
    m_modelMeshes[5].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[5].firstIndex;

    // 6: Railway Track Segment (walkable ballast at y = +0.35m)
    m_modelMeshes[6].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-8.0f, -0.8f, -1.75f}, {8.0f, 0.35f, 1.75f}, cDarkStone, 0.0f);
    for (int t = -7; t <= 7; t += 2) {
        addBox({static_cast<float>(t) - 0.18f, 0.30f, -1.4f}, {static_cast<float>(t) + 0.18f, 0.46f, 1.4f}, cTimber, 1.0f);
    }
    addBox({-8.0f, 0.44f, -0.85f}, {8.0f, 0.60f, -0.68f}, cSteel, 3.0f); // Rail L
    addBox({-8.0f, 0.44f, 0.68f}, {8.0f, 0.60f, 0.85f}, cSteel, 3.0f);   // Rail R
    m_modelMeshes[6].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[6].firstIndex;

    // 7: Steel Power-Line Pylon + Overhead Wire Span
    m_modelMeshes[7].firstIndex = static_cast<uint32_t>(indices.size());
    addCylinder({0.0f, -1.5f, 0.0f}, 1.35f, 0.35f, 14.5f, 4, cSteel, 3.0f, true);
    addBox({-0.25f, 9.8f, -3.2f}, {0.25f, 10.25f, 3.2f}, cSteel, 3.0f);  // Cross-arm 1
    addBox({-0.22f, 12.6f, -2.4f}, {0.22f, 13.0f, 2.4f}, cSteel, 3.0f);  // Cross-arm 2
    addBox({0.0f, 9.5f, -3.1f}, {22.0f, 9.65f, -2.98f}, cSteel, 3.0f);   // Power cable 1
    addBox({0.0f, 9.5f, 2.98f}, {22.0f, 9.65f, 3.1f}, cSteel, 3.0f);     // Power cable 2
    addBox({0.0f, 12.3f, -2.3f}, {22.0f, 12.45f, -2.18f}, cSteel, 3.0f); // Power cable 3
    m_modelMeshes[7].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[7].firstIndex;

    // 8: Ancient Stepped Temple (walkable terraces)
    m_modelMeshes[8].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-7.2f, -2.0f, -7.2f}, {7.2f, 1.3f, 7.2f}, cMossStone, 0.0f);
    addBox({-5.2f, 1.3f, -5.2f}, {5.2f, 2.6f, 5.2f}, cMossStone, 0.0f);
    addBox({-3.3f, 2.6f, -3.3f}, {3.3f, 3.9f, 3.3f}, cStone, 0.0f);
    const float px[4] = {-2.5f, 2.5f, -2.5f, 2.5f};
    const float pz[4] = {-2.5f, -2.5f, 2.5f, 2.5f};
    for (int i = 0; i < 4; ++i) {
        addCylinder({px[i], 3.9f, pz[i]}, 0.42f, 0.36f, 3.6f, 6, cStone, 0.0f);
    }
    addBox({-3.1f, 7.4f, -3.1f}, {3.1f, 8.2f, 3.1f}, cDarkStone, 0.0f);
    addBox({-0.55f, 3.9f, -0.55f}, {0.55f, 4.9f, 0.55f}, cWarmGlow, 5.0f); // Altar flame
    m_modelMeshes[8].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[8].firstIndex;

    // 9: Ruined Colonnade / Broken Archway
    m_modelMeshes[9].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-5.4f, -1.6f, -2.0f}, {5.4f, 0.6f, 2.0f}, cMossStone, 0.0f);
    addCylinder({-4.0f, 0.6f, 0.0f}, 0.55f, 0.48f, 5.0f, 6, cMossStone, 0.0f);
    addCylinder({-1.3f, 0.6f, 0.0f}, 0.55f, 0.48f, 5.0f, 6, cMossStone, 0.0f);
    addCylinder({1.4f, 0.6f, 0.0f}, 0.55f, 0.48f, 2.8f, 6, cMossStone, 0.0f); // Broken column
    addCylinder({4.0f, 0.6f, 0.0f}, 0.55f, 0.48f, 4.4f, 6, cMossStone, 0.0f);
    addBox({-4.6f, 5.5f, -0.7f}, {-0.6f, 6.4f, 0.7f}, cMossStone, 0.0f); // Remaining lintel
    addBox({0.8f, 0.6f, 0.8f}, {2.4f, 1.5f, 1.9f}, cDarkStone, 0.0f);    // Fallen block
    m_modelMeshes[9].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[9].firstIndex;

    // 10: Natural Stone Arch & Canyon Hoodoo
    m_modelMeshes[10].firstIndex = static_cast<uint32_t>(indices.size());
    addCylinder({-5.0f, -2.5f, 0.0f}, 2.3f, 1.5f, 7.5f, 7, cSand, 4.0f);
    addCylinder({5.0f, -2.5f, 0.0f}, 2.3f, 1.5f, 7.5f, 7, cSand, 4.0f);
    addBox({-5.6f, 6.5f, -1.4f}, {5.6f, 8.9f, 1.4f}, cSand, 4.0f);
    addBox({-3.2f, 8.7f, -1.1f}, {3.2f, 10.4f, 1.1f}, cSand * 0.92f, 4.0f);
    addCylinder({8.5f, -2.5f, -1.5f}, 1.4f, 0.85f, 9.2f, 7, cSand, 4.0f); // Hoodoo spire
    addCylinder({8.5f, 6.7f, -1.5f}, 1.6f, 1.2f, 1.4f, 7, cSand * 0.85f, 4.0f); // Caprock
    m_modelMeshes[10].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[10].firstIndex;

    // 11: Cave Portal & Timber Mine Tunnel (hollow passable entrance along +Z -> -Z)
    m_modelMeshes[11].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-4.2f, -1.8f, -7.5f}, {4.2f, 0.15f, 3.2f}, cDarkStone, 0.0f); // Walkable floor
    addBox({-4.4f, 0.0f, -7.5f}, {-2.6f, 4.4f, 2.8f}, cDarkStone, 4.0f); // Left cavern wall
    addBox({2.6f, 0.0f, -7.5f}, {4.4f, 4.4f, 2.8f}, cDarkStone, 4.0f);  // Right cavern wall
    addBox({-4.6f, 4.0f, -7.5f}, {4.6f, 6.2f, 3.0f}, cDarkStone, 4.0f);  // Cave roof boulder shell
    addBox({-2.7f, 0.15f, -7.5f}, {2.7f, 4.1f, -6.9f}, glm::vec3(0.05f), 7.0f); // Dark tunnel back
    for (int bz = 2; bz >= -4; bz -= 3) {
        float z = static_cast<float>(bz);
        addBox({-2.55f, 0.1f, z - 0.25f}, {-2.15f, 3.85f, z + 0.25f}, cTimber, 1.0f);
        addBox({2.15f, 0.1f, z - 0.25f}, {2.55f, 3.85f, z + 0.25f}, cTimber, 1.0f);
        addBox({-2.6f, 3.65f, z - 0.25f}, {2.6f, 4.1f, z + 0.25f}, cTimber, 1.0f);
    }
    addBox({-0.25f, 3.15f, 2.0f}, {0.25f, 3.65f, 2.5f}, cWarmGlow, 5.0f); // Hanging lantern
    m_modelMeshes[11].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[11].firstIndex;

    // 12: Alpine Watchtower / Mountain Beacon
    m_modelMeshes[12].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-2.6f, -2.5f, -2.6f}, {2.6f, 7.2f, 2.6f}, cStone, 0.0f);
    addBox({-3.1f, 7.0f, -3.1f}, {3.1f, 7.6f, 3.1f}, cTimber, 1.0f); // Lookout deck
    for (int px = -1; px <= 1; px += 2) {
        for (int pz = -1; pz <= 1; pz += 2) {
            addBox({px * 2.5f - 0.2f, 7.6f, pz * 2.5f - 0.2f}, {px * 2.5f + 0.2f, 10.2f, pz * 2.5f + 0.2f}, cTimber, 1.0f);
        }
    }
    addConeRoof({0.0f, 10.2f, 0.0f}, 3.6f, 2.6f, 4, cRoofSlate, 2.0f);
    addBox({-0.6f, 7.6f, -0.6f}, {0.6f, 8.6f, 0.6f}, cWarmGlow, 5.0f); // Beacon brazier
    m_modelMeshes[12].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[12].firstIndex;

    // 13: Shoreline Wooden Dock / Pier (walkable deck at y = +1.1m)
    m_modelMeshes[13].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-1.8f, 0.85f, -6.5f}, {1.8f, 1.15f, 6.5f}, cTimber, 1.0f);
    for (int z = -5; z <= 5; z += 5) {
        addCylinder({-1.5f, -4.5f, static_cast<float>(z)}, 0.22f, 0.20f, 6.0f, 5, cTimber * 0.75f, 1.0f);
        addCylinder({ 1.5f, -4.5f, static_cast<float>(z)}, 0.22f, 0.20f, 6.0f, 5, cTimber * 0.75f, 1.0f);
    }
    addBox({1.35f, 1.15f, 5.6f}, {1.65f, 3.1f, 5.9f}, cTimber, 1.0f);
    addBox({1.25f, 2.75f, 5.5f}, {1.75f, 3.25f, 6.0f}, cWarmGlow, 5.0f);
    m_modelMeshes[13].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[13].firstIndex;

    // 14: Terraced Rice Paddy / Farm Plot (walkable stepped berms)
    m_modelMeshes[14].firstIndex = static_cast<uint32_t>(indices.size());
    glm::vec3 cMudBerm(0.32f, 0.26f, 0.16f);
    glm::vec3 cPaddyGreen(0.18f, 0.36f, 0.11f);
    addBox({-8.0f, -1.6f, -6.0f}, {8.0f, 0.35f, 6.0f}, cMudBerm, 0.0f);
    addBox({-7.4f, 0.30f, -5.4f}, {7.4f, 0.48f, -1.9f}, cPaddyGreen, 2.0f);
    addBox({-7.4f, 0.65f, -1.4f}, {7.4f, 0.85f, 2.0f}, cMudBerm, 0.0f);
    addBox({-7.0f, 0.80f, -1.1f}, {7.0f, 0.96f, 1.7f}, cPaddyGreen * 1.1f, 2.0f);
    addBox({-7.0f, 1.05f, 2.3f}, {7.0f, 1.35f, 5.5f}, cMudBerm, 0.0f);
    m_modelMeshes[14].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[14].firstIndex;

    // 15: Wetland Stilt Shack (walkable deck at y = +1.6m)
    m_modelMeshes[15].firstIndex = static_cast<uint32_t>(indices.size());
    addBox({-3.0f, 1.35f, -3.2f}, {3.0f, 1.65f, 3.4f}, cTimber, 1.0f); // Stilted porch deck
    for (int px = -1; px <= 1; px += 2) {
        for (int pz = -1; pz <= 1; pz += 2) {
            addCylinder({px * 2.5f, -3.6f, pz * 2.7f}, 0.22f, 0.20f, 5.2f, 5, cTimber * 0.7f, 1.0f);
        }
    }
    addBox({-2.2f, 1.65f, -2.5f}, {2.2f, 4.1f, 1.3f}, cTimber * 1.1f, 1.0f);
    addGableRoof({-2.6f, 4.0f, -2.9f}, {2.6f, 4.0f, 2.0f}, 5.8f, cSand, 2.0f);
    addBox({-0.6f, 2.2f, 1.28f}, {0.5f, 3.1f, 1.42f}, cWarmGlow, 5.0f);
    m_modelMeshes[15].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[15].firstIndex;

    // 16: Cliffside Waterfall Plume (cascading water sheet + frothy plunge splash)
    m_modelMeshes[16].firstIndex = static_cast<uint32_t>(indices.size());
    addQuad({-3.2f, 14.0f, -1.8f}, {3.2f, 14.0f, -1.8f}, {3.6f, 5.0f, 0.4f}, {-3.6f, 5.0f, 0.4f}, cWaterFoam, 6.0f, 1.0f, 1.0f);
    addQuad({-3.6f, 5.0f, 0.4f}, {3.6f, 5.0f, 0.4f}, {4.2f, -10.0f, 1.8f}, {-4.2f, -10.0f, 1.8f}, cWaterFoam, 6.0f, 1.0f, 2.0f);
    addCylinder({0.0f, -10.0f, 1.8f}, 5.2f, 3.4f, 1.6f, 8, cWaterFoam, 6.0f, true);
    m_modelMeshes[16].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[16].firstIndex;

    // 17: Forest Giant Fallen Log & Stone Waystone Shrine
    m_modelMeshes[17].firstIndex = static_cast<uint32_t>(indices.size());
    // Horizontal fallen cylinder along X
    const int logSides = 7;
    for (int i = 0; i < logSides; ++i) {
        float a0 = static_cast<float>(i) / static_cast<float>(logSides) * 6.283185f;
        float a1 = static_cast<float>(i + 1) / static_cast<float>(logSides) * 6.283185f;
        float r = 0.85f;
        glm::vec3 p0(-4.5f, 0.55f + std::sin(a0) * r, std::cos(a0) * r);
        glm::vec3 p1(4.5f,  0.55f + std::sin(a0) * r, std::cos(a0) * r);
        glm::vec3 p2(4.5f,  0.55f + std::sin(a1) * r, std::cos(a1) * r);
        glm::vec3 p3(-4.5f, 0.55f + std::sin(a1) * r, std::cos(a1) * r);
        addQuad(p0, p1, p2, p3, cTimber * 0.85f, 1.0f, 2.0f, 1.0f);
    }
    addBox({-0.8f, -0.5f, 2.2f}, {0.8f, 1.8f, 3.6f}, cMossStone, 0.0f);
    addBox({-0.3f, 1.8f, 2.55f}, {0.3f, 2.35f, 3.25f}, cWarmGlow, 5.0f);
    m_modelMeshes[17].indexCount = static_cast<uint32_t>(indices.size()) - m_modelMeshes[17].firstIndex;

    m_vertexCount = static_cast<uint32_t>(vertices.size());
    size_t vSize = sizeof(StructureVertex) * vertices.size();
    m_vertexBuffer = device.createBuffer(
        vSize,
        rhi::BufferUsage::Vertex | rhi::BufferUsage::TransferDst | rhi::BufferUsage::AccelerationStructureInput,
        rhi::MemoryUsage::GpuOnly
    );
    device.uploadBuffer(*m_vertexBuffer, vertices.data(), vSize);

    size_t iSize = sizeof(uint32_t) * indices.size();
    m_indexBuffer = device.createBuffer(
        iSize,
        rhi::BufferUsage::Index | rhi::BufferUsage::TransferDst | rhi::BufferUsage::AccelerationStructureInput,
        rhi::MemoryUsage::GpuOnly
    );
    device.uploadBuffer(*m_indexBuffer, indices.data(), iSize);
}

void StructureRenderer::createPipeline(rhi::RHIDevice& device) {
    rhi::GraphicsPipelineDesc desc{};
    desc.vertexShader = "structure.vert";
    desc.fragmentShader = "structure.frag";
    desc.vertexBindings = {
        {0, sizeof(StructureVertex), rhi::VertexInputRate::Vertex},
        {1, sizeof(StructureInstance), rhi::VertexInputRate::Instance}
    };
    desc.vertexAttributes = {
        {0, 0, rhi::Format::RGB32F, static_cast<uint32_t>(offsetof(StructureVertex, pos))},
        {1, 0, rhi::Format::RGB32F, static_cast<uint32_t>(offsetof(StructureVertex, normal))},
        {2, 0, rhi::Format::RGB32F, static_cast<uint32_t>(offsetof(StructureVertex, color))},
        {3, 1, rhi::Format::RGBA32F, static_cast<uint32_t>(offsetof(StructureInstance, posScale))},
        {4, 1, rhi::Format::RGBA32F, static_cast<uint32_t>(offsetof(StructureInstance, params))},
        {5, 0, rhi::Format::RG32F, static_cast<uint32_t>(offsetof(StructureVertex, uv))},
        {6, 0, rhi::Format::R32F, static_cast<uint32_t>(offsetof(StructureVertex, matId))}
    };
    desc.cullMode = rhi::CullMode::None;
    desc.depthTestEnable = true;
    desc.depthWriteEnable = true;
    desc.depthCompareOp = rhi::CompareOp::LessOrEqual;
    desc.blendEnable = false;
    desc.colorFormat = rhi::Format::RGBA16F;
    desc.colorAttachmentCount = 3;
    desc.colorFormats = {rhi::Format::RGBA16F, rhi::Format::RG16F, rhi::Format::R8_UNORM};
    desc.depthFormat = rhi::Format::D32F;
    desc.hasDepth = true;
    desc.usesUniformBuffer = true;
    desc.usesStorageBuffer = false;
    desc.numSampledTextures = 4; // ShadowAtlas, SkyViewLUT, MaterialAlbedo, MaterialNormalORM

    m_pipeline = device.createGraphicsPipeline(desc);
}

uint64_t StructureRenderer::packChunkKey(glm::vec2 origin) const {
    int32_t cx = static_cast<int32_t>(std::round(origin.x / CHUNK_SIZE));
    int32_t cz = static_cast<int32_t>(std::round(origin.y / CHUNK_SIZE));
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint64_t>(static_cast<uint32_t>(cz));
}

void StructureRenderer::generateStructuresForChunk(glm::vec2 chunkOrigin, const TerrainConfig& config, ChunkStructureData& outData) {
    if (!config.showStructures || config.structureDensity <= 0.001f || config.structureCategoryMask == 0u) return;

    auto catEnabled = [&](StructureCategory c) -> bool {
        return (config.structureCategoryMask & (1u << static_cast<uint32_t>(c))) != 0u;
    };

    uint32_t cxSeed = static_cast<uint32_t>(std::abs(chunkOrigin.x * 73856093.0f + chunkOrigin.y * 19349663.0f)) ^ (config.seed * 2654435761u);
    std::mt19937 gen(cxSeed);
    std::uniform_real_distribution<float> rnd01(0.0f, 1.0f);

    glm::vec2 centerXZ = chunkOrigin + glm::vec2(CHUNK_SIZE * 0.5f);
    float centerH = TerrainNoiseCPU::sampleHeight(centerXZ, config);
    glm::vec3 centerN = TerrainNoiseCPU::sampleNormal(centerXZ, config);
    float centerSlope = 1.0f - glm::clamp(centerN.y, 0.0f, 1.0f);
    float relH = (centerH - config.waterHeight) / std::max(config.amplitude, 1.0f);
    uint32_t biome = TerrainNoiseCPU::sampleEffectiveBiome(centerXZ, config);

    auto pushStructure = [&](uint32_t modelId, uint32_t cat, glm::vec3 worldPos, float yaw, float scale,
                             glm::vec3 halfExtents, float localDeckY, bool walkable, bool hollowPassage, bool blocksFoliage = true) {
        StructureInstance inst{};
        inst.posScale = glm::vec4(worldPos, scale);
        inst.params = glm::vec4(yaw, static_cast<float>(modelId), (rnd01(gen) - 0.5f) * 0.4f, static_cast<float>(cat));
        outData.instances.push_back(inst);

        StructureCollider col{};
        col.pos = worldPos;
        col.yaw = yaw;
        col.halfExtents = halfExtents * scale;
        col.deckTopY = worldPos.y + localDeckY * scale;
        col.isWalkableDeck = walkable;
        col.isHollowPassage = hollowPassage;
        col.blocksFoliage = blocksFoliage;
        col.category = cat;
        outData.colliders.push_back(col);
    };

    auto tryPlaceOnDryGround = [&](glm::vec2 xz, float maxSlope, float minAboveWater, float& outY, glm::vec3& outN) -> bool {
        outY = TerrainNoiseCPU::sampleHeight(xz, config);
        outN = TerrainNoiseCPU::sampleNormal(xz, config);
        float slope = 1.0f - glm::clamp(outN.y, 0.0f, 1.0f);
        return (outY >= config.waterHeight + minAboveWater) && (slope <= maxSlope);
    };

    float densityProb = std::clamp(config.structureDensity, 0.0f, 2.0f);
    int32_t cx = static_cast<int32_t>(std::round(chunkOrigin.x / CHUNK_SIZE));
    int32_t cz = static_cast<int32_t>(std::round(chunkOrigin.y / CHUNK_SIZE));

    // 1. Infrastructure Corridor: continuous Rail / Road / Power Pylon across aligned chunks
    if (catEnabled(STRUCT_CAT_INFRA) && ((std::abs(cz) % 4 == 0) || (std::abs(cx) % 5 == 0)) && rnd01(gen) < 0.72f * densityProb) {
        bool eastWest = (std::abs(cz) % 4 == 0);
        float yaw = eastWest ? 0.0f : 1.5707963f;
        glm::vec2 baseXZ = eastWest
            ? glm::vec2(chunkOrigin.x + 64.0f, chunkOrigin.y + 64.0f)
            : glm::vec2(chunkOrigin.x + 64.0f, chunkOrigin.y + 64.0f);

        float h0 = TerrainNoiseCPU::sampleHeight(baseXZ, config);
        if (h0 < config.waterHeight + 0.5f && h0 > config.waterHeight - 6.0f && centerSlope < 0.35f) {
            // Arch Bridge over shallow water or stream
            glm::vec3 pos(baseXZ.x, config.waterHeight - 0.8f, baseXZ.y);
            pushStructure(4u, STRUCT_CAT_INFRA, pos, yaw, 1.0f, {9.8f, 3.6f, 2.3f}, 2.6f, true, false);
        } else if (h0 >= config.waterHeight + 0.5f && centerSlope < 0.26f) {
            // Place Railway or Cobblestone Road + Power Pylon
            if ((std::abs(cz) % 8 == 0)) {
                pushStructure(6u, STRUCT_CAT_INFRA, {baseXZ.x, h0, baseXZ.y}, yaw, 1.0f, {8.0f, 1.2f, 1.85f}, 0.35f, true, false);
            } else {
                pushStructure(5u, STRUCT_CAT_INFRA, {baseXZ.x, h0, baseXZ.y}, yaw, 1.0f, {7.5f, 1.0f, 2.1f}, 0.28f, true, false);
            }
            if ((std::abs(cx + cz) % 2 == 0)) {
                glm::vec2 pylonXZ = baseXZ + (eastWest ? glm::vec2(0.0f, 14.0f) : glm::vec2(14.0f, 0.0f));
                float hp = TerrainNoiseCPU::sampleHeight(pylonXZ, config);
                if (hp >= config.waterHeight + 0.4f) {
                    pushStructure(7u, STRUCT_CAT_INFRA, {pylonXZ.x, hp, pylonXZ.y}, yaw, 1.0f, {1.8f, 14.5f, 1.8f}, 0.0f, false, false);
                }
            }
        }
    }

    // 2. Human Settlements (Villages, Town Hall + Cottages + Roads) in gentler lowland biomes
    if (catEnabled(STRUCT_CAT_SETTLEMENTS) && (biome == 1u || biome == 5u || biome == 7u || biome == 3u || biome == 8u) &&
        centerSlope < 0.24f && relH < 0.40f && rnd01(gen) < 0.42f * densityProb) {
        glm::vec2 townXZ = chunkOrigin + glm::vec2(40.0f + rnd01(gen) * 48.0f, 40.0f + rnd01(gen) * 48.0f);
        float ty = 0.0f; glm::vec3 tn;
        if (tryPlaceOnDryGround(townXZ, 0.22f, 1.2f, ty, tn)) {
            float townYaw = rnd01(gen) * 6.28318f;
            pushStructure(1u, STRUCT_CAT_SETTLEMENTS, {townXZ.x, ty, townXZ.y}, townYaw, 1.0f, {5.5f, 9.5f, 4.1f}, 0.0f, false, false);
            outData.zones.push_back({townXZ, 26.0f, 5, 0.4f});

            int numCottages = std::min(5, 2 + static_cast<int>(rnd01(gen) * 3.0f * densityProb));
            for (int c = 0; c < numCottages; ++c) {
                float ang = townYaw + static_cast<float>(c) * 1.45f;
                float dist = 14.0f + rnd01(gen) * 14.0f;
                glm::vec2 cXZ = townXZ + glm::vec2(std::cos(ang), std::sin(ang)) * dist;
                float cy = 0.0f; glm::vec3 cn;
                if (tryPlaceOnDryGround(cXZ, 0.24f, 0.9f, cy, cn)) {
                    pushStructure(0u, STRUCT_CAT_SETTLEMENTS, {cXZ.x, cy, cXZ.y}, ang + 1.57f, 0.95f + 0.15f * rnd01(gen), {3.3f, 5.5f, 2.6f}, 0.0f, false, false);
                }
            }
        }
    }

    // 3. Agricultural Land (Barns, Windmills, Rice Paddies & Orchard foliage zones)
    if (catEnabled(STRUCT_CAT_AGRICULTURE) && (biome == 1u || biome == 7u || biome == 8u || biome == 5u) &&
        centerSlope < 0.25f && rnd01(gen) < 0.40f * densityProb) {
        glm::vec2 farmXZ = chunkOrigin + glm::vec2(32.0f + rnd01(gen) * 64.0f, 32.0f + rnd01(gen) * 64.0f);
        float fy = 0.0f; glm::vec3 fn;
        if (tryPlaceOnDryGround(farmXZ, 0.23f, 1.0f, fy, fn)) {
            float yaw = rnd01(gen) * 3.14159f;
            if (biome == 8u) {
                pushStructure(14u, STRUCT_CAT_AGRICULTURE, {farmXZ.x, fy, farmXZ.y}, yaw, 1.0f, {8.0f, 1.4f, 6.0f}, 0.9f, true, false);
            } else {
                pushStructure(2u, STRUCT_CAT_AGRICULTURE, {farmXZ.x, fy, farmXZ.y}, yaw, 1.0f, {5.5f, 7.2f, 3.6f}, 0.0f, false, false);
                glm::vec2 millXZ = farmXZ + glm::vec2(14.0f, 8.0f);
                float my = 0.0f; glm::vec3 mn;
                if (tryPlaceOnDryGround(millXZ, 0.28f, 0.8f, my, mn)) {
                    pushStructure(3u, STRUCT_CAT_AGRICULTURE, {millXZ.x, my, millXZ.y}, yaw, 1.0f, {2.8f, 10.5f, 2.8f}, 0.0f, false, false);
                }
            }
            outData.zones.push_back({farmXZ + glm::vec2(-18.0f, 12.0f), 22.0f, 2, 1.4f}); // Orchard row foliage zone
        }
    }

    // 4. Water Bodies: Shoreline Docks & Cliffside Waterfalls
    if (catEnabled(STRUCT_CAT_WATER_BODIES) && rnd01(gen) < 0.65f * densityProb) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            glm::vec2 probe = chunkOrigin + glm::vec2(16.0f + rnd01(gen) * 96.0f, 16.0f + rnd01(gen) * 96.0f);
            float h = TerrainNoiseCPU::sampleHeight(probe, config);
            glm::vec3 n = TerrainNoiseCPU::sampleNormal(probe, config);
            float slope = 1.0f - glm::clamp(n.y, 0.0f, 1.0f);
            // Shoreline dock right at water's edge
            if (h >= config.waterHeight - 0.6f && h <= config.waterHeight + 1.5f && slope < 0.28f) {
                float yaw = std::atan2(n.x, n.z);
                pushStructure(13u, STRUCT_CAT_WATER_BODIES, {probe.x, config.waterHeight - 0.1f, probe.y}, yaw, 1.0f, {1.9f, 2.0f, 6.6f}, 1.15f, true, false);
                break;
            }
            // Cliffside waterfall dropping toward lower valley/water
            if (h > config.waterHeight + 12.0f && slope > 0.34f && slope < 0.72f) {
                float yaw = std::atan2(n.x, n.z);
                pushStructure(16u, STRUCT_CAT_WATER_BODIES, {probe.x, h - 11.0f, probe.y}, yaw, 1.0f, {4.5f, 14.0f, 3.0f}, 0.0f, false, false);
                break;
            }
        }
    }

    // 5. Wetlands: Stilt Shack + Wetland Reeds/Mangrove Foliage Boost Zone
    if (catEnabled(STRUCT_CAT_WETLANDS) && (biome == 1u || biome == 3u || biome == 7u || biome == 8u) && rnd01(gen) < 0.50f * densityProb) {
        glm::vec2 marshXZ = chunkOrigin + glm::vec2(24.0f + rnd01(gen) * 80.0f, 24.0f + rnd01(gen) * 80.0f);
        float mh = TerrainNoiseCPU::sampleHeight(marshXZ, config);
        if (mh >= config.waterHeight - 1.4f && mh <= config.waterHeight + 1.2f) {
            float yaw = rnd01(gen) * 6.28318f;
            pushStructure(15u, STRUCT_CAT_WETLANDS, {marshXZ.x, std::max(mh, config.waterHeight - 0.2f), marshXZ.y}, yaw, 1.0f, {3.1f, 5.8f, 3.4f}, 1.65f, true, false);
            outData.zones.push_back({marshXZ, 28.0f, 3, 1.5f});
        }
    }

    // 6. Caves & Underground Systems (Cave Portal & Timber Mine Tunnel on hillsides)
    if (catEnabled(STRUCT_CAT_CAVES) && rnd01(gen) < 0.45f * densityProb) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            glm::vec2 caveXZ = chunkOrigin + glm::vec2(22.0f + rnd01(gen) * 84.0f, 22.0f + rnd01(gen) * 84.0f);
            float ch = TerrainNoiseCPU::sampleHeight(caveXZ, config);
            glm::vec3 cn = TerrainNoiseCPU::sampleNormal(caveXZ, config);
            float slope = 1.0f - glm::clamp(cn.y, 0.0f, 1.0f);
            if (ch > config.waterHeight + 2.5f && slope >= 0.22f && slope <= 0.56f) {
                float yaw = std::atan2(cn.x, cn.z);
                pushStructure(11u, STRUCT_CAT_CAVES, {caveXZ.x, ch - 0.2f, caveXZ.y}, yaw, 1.0f, {4.4f, 6.0f, 5.5f}, 0.15f, true, true);
                break;
            }
        }
    }

    // 7. Mountains & Hills: Alpine Watchtower / Mountain Beacon on ridges
    if (catEnabled(STRUCT_CAT_MOUNTAINS) && (biome == 0u || biome == 5u || biome == 6u || biome == 7u) && rnd01(gen) < 0.42f * densityProb) {
        glm::vec2 peakXZ = chunkOrigin + glm::vec2(28.0f + rnd01(gen) * 72.0f, 28.0f + rnd01(gen) * 72.0f);
        float py = 0.0f; glm::vec3 pn;
        if (tryPlaceOnDryGround(peakXZ, 0.34f, 6.0f, py, pn)) {
            pushStructure(12u, STRUCT_CAT_MOUNTAINS, {peakXZ.x, py, peakXZ.y}, rnd01(gen) * 6.28318f, 1.0f, {3.0f, 12.0f, 3.0f}, 0.0f, false, false);
        }
    }

    // 8. Rock & Desert Formations: Natural Stone Arch & Canyon Hoodoo
    if (catEnabled(STRUCT_CAT_ROCK_DESERT) && (biome == 2u || biome == 0u || biome == 6u || biome == 8u) && rnd01(gen) < 0.48f * densityProb) {
        glm::vec2 rockXZ = chunkOrigin + glm::vec2(26.0f + rnd01(gen) * 76.0f, 26.0f + rnd01(gen) * 76.0f);
        float ry = 0.0f; glm::vec3 rn;
        if (tryPlaceOnDryGround(rockXZ, 0.36f, 2.0f, ry, rn)) {
            pushStructure(10u, STRUCT_CAT_ROCK_DESERT, {rockXZ.x, ry, rockXZ.y}, rnd01(gen) * 6.28318f, 0.9f + 0.35f * rnd01(gen), {6.5f, 10.5f, 2.5f}, 0.0f, false, true);
        }
    }

    // 9. Ruins & Abandoned Structures: Ancient Stepped Temple or Broken Colonnade
    if (catEnabled(STRUCT_CAT_RUINS) && rnd01(gen) < 0.38f * densityProb) {
        glm::vec2 ruinXZ = chunkOrigin + glm::vec2(28.0f + rnd01(gen) * 72.0f, 28.0f + rnd01(gen) * 72.0f);
        float uy = 0.0f; glm::vec3 un;
        if (tryPlaceOnDryGround(ruinXZ, 0.25f, 2.5f, uy, un)) {
            bool isTemple = (rnd01(gen) < 0.5f);
            uint32_t mId = isTemple ? 8u : 9u;
            glm::vec3 ext = isTemple ? glm::vec3(7.2f, 8.2f, 7.2f) : glm::vec3(5.4f, 6.4f, 2.0f);
            float deck = isTemple ? 1.3f : 0.6f;
            pushStructure(mId, STRUCT_CAT_RUINS, {ruinXZ.x, uy, ruinXZ.y}, rnd01(gen) * 6.28318f, 1.0f, ext, deck, true, false);
            outData.zones.push_back({ruinXZ, 20.0f, 4, 1.15f});
        }
    }

    // 10. Forests: Giant Fallen Log, Waystone Shrine & Dense Forest Canopy Boost Zone
    if (catEnabled(STRUCT_CAT_FORESTS) && (biome == 0u || biome == 1u || biome == 3u || biome == 5u || biome == 7u || biome == 8u) &&
        centerSlope < 0.30f && rnd01(gen) < 0.55f * densityProb) {
        glm::vec2 fXZ = chunkOrigin + glm::vec2(24.0f + rnd01(gen) * 80.0f, 24.0f + rnd01(gen) * 80.0f);
        float fy = 0.0f; glm::vec3 fn;
        if (tryPlaceOnDryGround(fXZ, 0.28f, 1.2f, fy, fn)) {
            pushStructure(17u, STRUCT_CAT_FORESTS, {fXZ.x, fy, fXZ.y}, rnd01(gen) * 6.28318f, 1.0f, {4.5f, 2.4f, 1.5f}, 1.3f, true, false, true);
            outData.zones.push_back({fXZ, 30.0f, 1, 1.65f});
        }
    }
}

void StructureRenderer::updateInstances(const std::vector<glm::vec2>& chunkOrigins, const TerrainConfig& config) {
    for (size_t i = 0; i < NUM_MODELS; ++i) {
        m_instancesByType[i].clear();
    }

    StructureScatterKey key{
        config.seed, config.presetType, config.waterHeight, config.structureDensity,
        config.showStructures, config.structureCategoryMask,
        config.amplitude, config.frequency, config.warpStrength, config.mountainPower
    };
    if (!(key == m_cachedKey)) {
        m_chunkCache.clear();
        m_cachedKey = key;
    }

    if (!config.showStructures || config.structureDensity <= 0.001f || config.structureCategoryMask == 0u) {
        m_instanceCounts.fill(0);
        m_frameBufferDirty.fill(true);
        return;
    }

    std::unordered_set<uint64_t> activeKeys;
    activeKeys.reserve(chunkOrigins.size() * 2);

    for (const auto& origin : chunkOrigins) {
        uint64_t cKey = packChunkKey(origin);
        activeKeys.insert(cKey);
        auto it = m_chunkCache.find(cKey);
        if (it == m_chunkCache.end()) {
            ChunkStructureData data;
            generateStructuresForChunk(origin, config, data);
            it = m_chunkCache.emplace(cKey, std::move(data)).first;
        }
        for (const auto& inst : it->second.instances) {
            uint32_t mId = static_cast<uint32_t>(inst.params.y);
            if (mId < NUM_MODELS) {
                m_instancesByType[mId].push_back(inst);
            }
        }
    }

    for (auto it = m_chunkCache.begin(); it != m_chunkCache.end(); ) {
        if (activeKeys.find(it->first) == activeKeys.end()) {
            it = m_chunkCache.erase(it);
        } else {
            ++it;
        }
    }

    for (uint32_t i = 0; i < NUM_MODELS; ++i) {
        m_instanceCounts[i] = static_cast<uint32_t>(m_instancesByType[i].size());
    }
    m_frameBufferDirty.fill(true);
}

void StructureRenderer::ensureFrameBuffersUploaded(rhi::RHIDevice& device, uint32_t frameIndex) {
    if (frameIndex >= MAX_FRAMES_IN_FLIGHT || !m_frameBufferDirty[frameIndex]) {
        return;
    }

    for (uint32_t i = 0; i < NUM_MODELS; ++i) {
        uint32_t count = m_instanceCounts[i];
        if (count == 0) continue;

        size_t bufferSize = sizeof(StructureInstance) * count;
        auto& buffer = m_instanceBuffers[i][frameIndex];
        if (!buffer || buffer->getSize() < bufferSize) {
            buffer = device.createBuffer(bufferSize, rhi::BufferUsage::Vertex, rhi::MemoryUsage::CpuToGpu);
        }
        buffer->copyFromHost(m_instancesByType[i].data(), bufferSize);
    }

    m_frameBufferDirty[frameIndex] = false;
}

void StructureRenderer::recordRenderCommands(const FrameContext& frame) {
    bool hasAny = false;
    for (uint32_t c : m_instanceCounts) {
        if (c > 0) { hasAny = true; break; }
    }
    if (!hasAny) return;

    rhi::RHICommandList& cmd = *frame.cmd;
    uint32_t frameIndex = frame.frameIndex;

    cmd.bindGraphicsPipeline(*m_pipeline);
    cmd.bindUniformBuffer(0, *frame.globalUBO);
    if (frame.shadows) {
        cmd.bindTexture(0, frame.shadows->getShadowAtlas(), frame.shadows->getShadowSampler());
    }
    if (frame.atmosphere) {
        cmd.bindTexture(1, frame.atmosphere->getSkyViewLUT(), frame.atmosphere->getLinearSampler());
    }
    if (frame.materials) {
        cmd.bindTexture(2, frame.materials->getAlbedoHeightArray(), frame.materials->getMaterialSampler());
        cmd.bindTexture(3, frame.materials->getNormalORMArray(), frame.materials->getMaterialSampler());
    }
    cmd.bindIndexBuffer(*m_indexBuffer);
    cmd.bindVertexBuffer(0, *m_vertexBuffer);

    for (uint32_t i = 0; i < NUM_MODELS; ++i) {
        if (m_instanceCounts[i] == 0) continue;
        cmd.bindVertexBuffer(1, *m_instanceBuffers[i][frameIndex]);
        const auto& mesh = m_modelMeshes[i];
        cmd.drawIndexed(mesh.indexCount, m_instanceCounts[i], mesh.firstIndex);
    }
}

void StructureRenderer::recordShadowCommands(rhi::RHICommandList& cmd, uint32_t frameIndex, uint32_t cascadeIndex) {
    bool hasAny = false;
    for (uint32_t c : m_instanceCounts) {
        if (c > 0) { hasAny = true; break; }
    }
    if (!hasAny) return;

    ShadowPushConstants pc{};
    pc.cascadeInfo = glm::uvec4(cascadeIndex, 0u, 0u, 0u);
    cmd.pushConstants(rhi::ShaderStage::Vertex, &pc, sizeof(ShadowPushConstants));

    cmd.bindIndexBuffer(*m_indexBuffer);
    cmd.bindVertexBuffer(0, *m_vertexBuffer);

    for (uint32_t i = 0; i < NUM_MODELS; ++i) {
        if (m_instanceCounts[i] == 0) continue;
        cmd.bindVertexBuffer(1, *m_instanceBuffers[i][frameIndex]);
        const auto& mesh = m_modelMeshes[i];
        cmd.drawIndexed(mesh.indexCount, m_instanceCounts[i], mesh.firstIndex);
    }
}

FoliageSiteHint StructureRenderer::queryFoliageHint(glm::vec2 worldXZ) const {
    FoliageSiteHint hint{};
    if (m_chunkCache.empty()) return hint;

    int32_t cx = static_cast<int32_t>(std::floor(worldXZ.x / CHUNK_SIZE));
    int32_t cz = static_cast<int32_t>(std::floor(worldXZ.y / CHUNK_SIZE));

    for (int32_t dz = -1; dz <= 1; ++dz) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
            uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(cx + dx)) << 32) |
                           static_cast<uint64_t>(static_cast<uint32_t>(cz + dz));
            auto it = m_chunkCache.find(key);
            if (it == m_chunkCache.end()) continue;

            for (const auto& col : it->second.colliders) {
                if (!col.blocksFoliage) continue;
                glm::vec2 d = worldXZ - glm::vec2(col.pos.x, col.pos.z);
                float c = std::cos(-col.yaw);
                float s = std::sin(-col.yaw);
                glm::vec2 local(d.x * c - d.y * s, d.x * s + d.y * c);
                if (std::abs(local.x) <= col.halfExtents.x + 1.8f &&
                    std::abs(local.y) <= col.halfExtents.z + 1.8f) {
                    hint.blocked = true;
                    return hint;
                }
            }

            for (const auto& zone : it->second.zones) {
                float dist = glm::length(worldXZ - zone.center);
                if (dist <= zone.radius) {
                    hint.preferredZone = zone.preferredZone;
                    hint.densityBoost = std::max(hint.densityBoost, zone.densityBoost);
                }
            }
        }
    }
    return hint;
}

void StructureRenderer::resolvePlayerCollision(
    glm::vec3& feetPos,
    float playerRadius,
    float stepHeight,
    float& outDeckY,
    bool& outOnStructure
) const {
    if (m_chunkCache.empty()) return;

    int32_t cx = static_cast<int32_t>(std::floor(feetPos.x / CHUNK_SIZE));
    int32_t cz = static_cast<int32_t>(std::floor(feetPos.z / CHUNK_SIZE));

    for (int32_t dz = -1; dz <= 1; ++dz) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
            uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(cx + dx)) << 32) |
                           static_cast<uint64_t>(static_cast<uint32_t>(cz + dz));
            auto it = m_chunkCache.find(key);
            if (it == m_chunkCache.end()) continue;

            for (const auto& col : it->second.colliders) {
                glm::vec2 d = glm::vec2(feetPos.x, feetPos.z) - glm::vec2(col.pos.x, col.pos.z);
                float c = std::cos(-col.yaw);
                float s = std::sin(-col.yaw);
                glm::vec2 local(d.x * c - d.y * s, d.x * s + d.y * c);

                bool insideDeckXZ = (std::abs(local.x) <= col.halfExtents.x) && (std::abs(local.y) <= col.halfExtents.z);
                if (col.isWalkableDeck && insideDeckXZ) {
                    if (feetPos.y + stepHeight >= col.deckTopY) {
                        if (col.deckTopY > outDeckY) {
                            outDeckY = col.deckTopY;
                            outOnStructure = true;
                        }
                        continue;
                    }
                }

                if (col.isHollowPassage) {
                    // Cave portal / natural arch: allow walking down central passage, block side walls
                    if (std::abs(local.x) < col.halfExtents.x * 0.45f) {
                        continue;
                    }
                }

                // Vertical overlap check for solid obstacles
                float minY = col.pos.y - 2.0f;
                float maxY = col.pos.y + col.halfExtents.y;
                if (feetPos.y + 1.75f < minY || feetPos.y > maxY) {
                    continue;
                }

                // Push player cleanly out of expanded 2D OBB in local space
                float ex = col.halfExtents.x + playerRadius;
                float ez = col.halfExtents.z + playerRadius;
                if (std::abs(local.x) < ex && std::abs(local.y) < ez) {
                    float penX = ex - std::abs(local.x);
                    float penZ = ez - std::abs(local.y);
                    glm::vec2 pushLocal(0.0f);
                    if (penX < penZ) {
                        pushLocal.x = (local.x >= 0.0f) ? penX : -penX;
                    } else {
                        pushLocal.y = (local.y >= 0.0f) ? penZ : -penZ;
                    }
                    float cw = std::cos(col.yaw);
                    float sw = std::sin(col.yaw);
                    feetPos.x += pushLocal.x * cw - pushLocal.y * sw;
                    feetPos.z += pushLocal.x * sw + pushLocal.y * cw;
                }
            }
        }
    }
}
