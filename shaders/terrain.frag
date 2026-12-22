#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in float inHeight;
layout(location = 3) in float inSlope;
layout(location = 4) in vec2 inUV;
layout(location = 5) flat in uint inLOD;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;
layout(location = 2) out float outReactive;

layout(set = 0, binding = 0) uniform GlobalUBO {
    mat4 viewProj;
    mat4 view;
    mat4 proj;
    mat4 invViewProj;
    mat4 invProj;
    vec4 cameraPos;
    vec4 sunDir;
    vec4 sunColor;
    vec4 skyColorZenith;
    vec4 skyColorHorizon;
    vec4 terrainParams;
    vec4 biomeParams;
    vec4 postParams;
    vec4 atmosphereParams;
    mat4 lightSpaceMatrices[4];
    vec4 cascadeSplits;
    vec4 shadowParams;
    vec4 weatherParams;
    vec4 weatherParams2;
    vec4 tracingParams;
    vec4 materialParams;
    mat4 prevViewProj;
    mat4 unjitteredViewProj;
    mat4 prevUnjitteredViewProj;
    vec4 jitterParams;
} ubo;

layout(set = 2, binding = 0) uniform sampler2D uShadowAtlas;
layout(set = 2, binding = 1) uniform sampler2DArray uMaterialAlbedo;
layout(set = 2, binding = 2) uniform sampler2DArray uMaterialNormalORM;
layout(set = 2, binding = 3) uniform sampler2D uSkyViewLUT;

const float PI = 3.14159265359;

vec2 dirToSkyViewUV(vec3 dir) {
    float azimuth = atan(dir.z, dir.x);
    float u = azimuth / (2.0 * PI) + 0.5;
    float lat = asin(clamp(dir.y, -1.0, 1.0));
    float v = 0.5 + 0.5 * sign(lat) * sqrt(abs(lat) / (PI * 0.5));
    return vec2(u, clamp(v, 0.002, 0.998));
}

float D_GGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-6);
}

float G_SchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) * 0.125;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-6);
}

float G_Smith(float NdotV, float NdotL, float roughness) {
    return G_SchlickGGX(NdotV, roughness) * G_SchlickGGX(NdotL, roughness);
}

vec3 F_Schlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec2 hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return -1.0 + 2.0 * fract((p3.xx + p3.yz) * p3.zy);
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float gradientNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);

    float n00 = dot(hash22(i + vec2(0.0, 0.0)), f - vec2(0.0, 0.0));
    float n10 = dot(hash22(i + vec2(1.0, 0.0)), f - vec2(1.0, 0.0));
    float n01 = dot(hash22(i + vec2(0.0, 1.0)), f - vec2(0.0, 1.0));
    float n11 = dot(hash22(i + vec2(1.0, 1.0)), f - vec2(1.0, 1.0));

    return mix(mix(n00, n10, u.x), mix(n01, n11, u.x), u.y);
}

float fbm(vec2 p, int octaves) {
    float sum = 0.0;
    float amp = 0.5;
    float freq = 1.0;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * gradientNoise(p * freq);
        freq *= 2.05;
        amp *= 0.48;
    }
    return sum;
}

// 3-tap Hex-Grid Stochastic Tiling with derivative-preserving textureGrad
void sampleHexLayer(float layer, vec2 uv, vec2 dx, vec2 dy, out vec4 albedoH, out vec4 normORM) {

    const float s = 1.7320508; // sqrt(3)
    mat2 skew = mat2(1.0, -0.57735027, 0.0, 1.15470054);
    vec2 p = skew * (uv * 0.55);
    vec2 pi = floor(p);
    vec2 pf = fract(p);

    vec3 w;
    vec2 v1 = pi;
    vec2 v2, v3;
    if (pf.x > pf.y) {
        v2 = pi + vec2(1.0, 0.0);
        v3 = pi + vec2(1.0, 1.0);
        w = vec3(1.0 - pf.x, pf.x - pf.y, pf.y);
    } else {
        v2 = pi + vec2(0.0, 1.0);
        v3 = pi + vec2(1.0, 1.0);
        w = vec3(1.0 - pf.y, pf.y - pf.x, pf.x);
    }

    w = pow(max(w, vec3(0.0)), vec3(4.0));
    w /= max(w.x + w.y + w.z, 1e-4);

    vec2 off1 = hash22(v1 + layer * 13.7);
    vec2 off2 = hash22(v2 + layer * 13.7);
    vec2 off3 = hash22(v3 + layer * 13.7);

    vec4 a1 = textureGrad(uMaterialAlbedo, vec3(uv + off1, layer), dx, dy);
    vec4 a2 = textureGrad(uMaterialAlbedo, vec3(uv + off2, layer), dx, dy);
    vec4 a3 = textureGrad(uMaterialAlbedo, vec3(uv + off3, layer), dx, dy);

    vec4 n1 = textureGrad(uMaterialNormalORM, vec3(uv + off1, layer), dx, dy);
    vec4 n2 = textureGrad(uMaterialNormalORM, vec3(uv + off2, layer), dx, dy);
    vec4 n3 = textureGrad(uMaterialNormalORM, vec3(uv + off3, layer), dx, dy);

    albedoH = a1 * w.x + a2 * w.y + a3 * w.z;
    normORM = n1 * w.x + n2 * w.y + n3 * w.z;
}

// Legacy 2-tap Stochastic UV tiling fallback
void sampleStochasticLayer(float layer, vec2 uv, vec2 dx, vec2 dy, out vec4 albedoH, out vec4 normORM) {
    if (ubo.materialParams.z > 0.5) {
        sampleHexLayer(layer, uv, dx, dy, albedoH, normORM);
        return;
    }
    vec2 cell = floor(uv * 0.5);
    float rnd = hash12(cell);
    vec2 off = hash22(cell) * 0.5;
    float ang = rnd * 6.2831853;
    float c = cos(ang), s = sin(ang);
    vec2 uvA = mat2(c, -s, s, c) * (uv - cell * 2.0) + off;
    vec2 uvB = uv * 0.73 + vec2(0.37, 0.61);

    float mask = smoothstep(-0.25, 0.25, gradientNoise(uv * 0.45));
    vec4 a1 = textureGrad(uMaterialAlbedo, vec3(uvA, layer), dx, dy);
    vec4 a2 = textureGrad(uMaterialAlbedo, vec3(uvB, layer), dx, dy);
    vec4 n1 = textureGrad(uMaterialNormalORM, vec3(uvA, layer), dx, dy);
    vec4 n2 = textureGrad(uMaterialNormalORM, vec3(uvB, layer), dx, dy);

    albedoH = mix(a1, a2, mask);
    normORM = mix(n1, n2, mask);
}

// Parallax Occlusion Mapping for near-camera relief
vec2 computePOM(float layer, vec2 uv, vec3 viewTS, float scale, out float pomSelfShadow, vec3 lightTS) {
    pomSelfShadow = 1.0;
    if (scale <= 0.0005 || abs(viewTS.z) < 0.08) return uv;

    const int numLayers = 8;
    float layerDepth = 1.0 / float(numLayers);
    vec2 deltaUV = (viewTS.xy / max(abs(viewTS.z), 0.22)) * scale / float(numLayers);

    vec2 currUV = uv;
    float currDepthMap = 1.0 - textureLod(uMaterialAlbedo, vec3(currUV, layer), 0.0).a;
    float currLayerDepth = 0.0;

    for (int i = 0; i < numLayers; ++i) {
        if (currLayerDepth >= currDepthMap) break;
        currUV -= deltaUV;
        currDepthMap = 1.0 - textureLod(uMaterialAlbedo, vec3(currUV, layer), 0.0).a;
        currLayerDepth += layerDepth;
    }

    // 3 binary refinement steps
    vec2 stepUV = deltaUV * 0.5;
    float stepDepth = layerDepth * 0.5;
    for (int i = 0; i < 3; ++i) {
        currLayerDepth -= stepDepth;
        currUV += stepUV;
        float d = 1.0 - textureLod(uMaterialAlbedo, vec3(currUV, layer), 0.0).a;
        if (currLayerDepth < d) {
            currLayerDepth += stepDepth;
            currUV -= stepUV;
        }
        stepUV *= 0.5;
        stepDepth *= 0.5;
    }

    // Subtle 4-tap POM micro self-shadowing
    if (lightTS.z > 0.1) {
        float hAtHit = 1.0 - currLayerDepth;
        vec2 sDelta = (lightTS.xy / max(lightTS.z, 0.25)) * scale * 0.25;
        float occ = 0.0;
        for (int i = 1; i <= 4; ++i) {
            float sampleH = textureLod(uMaterialAlbedo, vec3(currUV + sDelta * float(i), layer), 0.0).a;
            float rayH = hAtHit + float(i) * 0.12;
            occ = max(occ, (sampleH - rayH));
        }
        pomSelfShadow = clamp(1.0 - occ * 2.2, 0.35, 1.0);
    }

    return currUV;
}

// Triplanar projection for steep cliffs
void sampleTriplanarLayer(float layer, vec3 worldPos, vec3 N,
                          vec2 dxX, vec2 dyX, vec2 dxY, vec2 dyY, vec2 dxZ, vec2 dyZ,
                          out vec4 albedoH, out vec4 normORM) {
    vec3 w = pow(abs(N), vec3(4.0));
    w /= max(w.x + w.y + w.z, 1e-4);

    vec2 uvX = worldPos.zy * 0.085;
    vec2 uvY = worldPos.xz * 0.085;
    vec2 uvZ = worldPos.xy * 0.085;

    vec4 ax = textureGrad(uMaterialAlbedo, vec3(uvX, layer), dxX, dyX);
    vec4 ay = textureGrad(uMaterialAlbedo, vec3(uvY, layer), dxY, dyY);
    vec4 az = textureGrad(uMaterialAlbedo, vec3(uvZ, layer), dxZ, dyZ);
    albedoH = ax * w.x + ay * w.y + az * w.z;

    vec4 nx = textureGrad(uMaterialNormalORM, vec3(uvX, layer), dxX, dyX);
    vec4 ny = textureGrad(uMaterialNormalORM, vec3(uvY, layer), dxY, dyY);
    vec4 nz = textureGrad(uMaterialNormalORM, vec3(uvZ, layer), dxZ, dyZ);
    normORM = nx * w.x + ny * w.y + nz * w.z;
}

float sampleTerrainShadow(vec3 worldPos, vec3 N, vec3 L, float viewDepth) {
    float strength = ubo.shadowParams.x;
    if (strength <= 0.001) return 1.0;

    int cascade = 3;
    if (viewDepth < ubo.cascadeSplits.x) cascade = 0;
    else if (viewDepth < ubo.cascadeSplits.y) cascade = 1;
    else if (viewDepth < ubo.cascadeSplits.z) cascade = 2;

    float normalOffset = 0.08 * float(cascade + 1) * (1.0 - clamp(dot(N, L), 0.0, 1.0) * 0.5);
    vec4 lsPos = ubo.lightSpaceMatrices[cascade] * vec4(worldPos + N * normalOffset, 1.0);
    vec3 proj = lsPos.xyz / lsPos.w;
    vec2 tileUV = proj.xy * 0.5 + 0.5;
    if (any(lessThan(tileUV, vec2(0.01))) || any(greaterThan(tileUV, vec2(0.99))) || proj.z > 1.0) {
        return 1.0;
    }

    vec2 tileOffset = vec2(float(cascade % 2), float(cascade / 2)) * 0.5;
    vec2 atlasUV = tileOffset + tileUV * 0.5;
    float bias = ubo.shadowParams.y * float(cascade + 1) * (1.0 + (1.0 - max(dot(N, L), 0.0)) * 1.5);

    vec2 texel = vec2(1.0 / 4096.0);
    float shadow = 0.0;

    if (cascade <= 1) {
        vec2 poisson[8] = vec2[8](
            vec2(-0.707, -0.707), vec2(0.707, -0.707), vec2(-0.707, 0.707), vec2(0.707, 0.707),
            vec2(-0.95, 0.15),   vec2(0.95, -0.15),  vec2(0.15, 0.95),   vec2(-0.15, -0.95)
        );
        float angle = hash12(floor(worldPos.xz * 8.0)) * 6.2831853;
        float ca = cos(angle), sa = sin(angle);
        mat2 rot = mat2(ca, -sa, sa, ca);
        float spread = (cascade == 0) ? 1.8 : 2.2;
        for (int i = 0; i < 8; ++i) {
            vec2 suv = atlasUV + (rot * poisson[i]) * texel * spread;
            float d = textureLod(uShadowAtlas, suv, 0.0).r;
            shadow += ((proj.z - bias) <= d) ? 1.0 : 0.0;
        }
        shadow *= 0.125;
    } else {
        vec2 offs[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
        for (int i = 0; i < 4; ++i) {
            float d = textureLod(uShadowAtlas, atlasUV + offs[i] * texel * 1.5, 0.0).r;
            shadow += ((proj.z - bias) <= d) ? 1.0 : 0.0;
        }
        shadow *= 0.25;
    }

    float distFade = 1.0 - smoothstep(ubo.cascadeSplits.w * 0.80, ubo.cascadeSplits.w, viewDepth);
    return mix(1.0, shadow, strength * distFade);
}

void main() {
    vec4 currClipT = ubo.unjitteredViewProj * vec4(inWorldPos, 1.0);
    vec4 prevClipT = ubo.prevUnjitteredViewProj * vec4(inWorldPos, 1.0);
    vec2 currUVT = (currClipT.xy / max(currClipT.w, 1e-5)) * 0.5 + 0.5;
    vec2 prevUVT = (prevClipT.xy / max(prevClipT.w, 1e-5)) * 0.5 + 0.5;
    outMotion = currUVT - prevUVT;
    outReactive = 0.0;

    vec3 N = normalize(inNormal);
    vec3 L = normalize(ubo.sunDir.xyz);
    vec3 D = normalize(inWorldPos - ubo.cameraPos.xyz);
    vec3 V = -D;
    vec3 H = normalize(L + V);

    float waterHeight = ubo.terrainParams.x;
    int debugMode = int(ubo.terrainParams.w);
    float amplitude = max(ubo.biomeParams.x, 15.0);
    uint preset = uint(ubo.biomeParams.y);

    if (debugMode == 1) {
        vec3 lodColors[4] = vec3[4](
            vec3(0.08, 0.85, 0.18),
            vec3(0.88, 0.75, 0.08),
            vec3(0.88, 0.38, 0.08),
            vec3(0.82, 0.08, 0.08)
        );
        vec3 col = lodColors[clamp(inLOD, 0u, 3u)];
        float ndotl = max(dot(N, L), 0.25);
        outColor = vec4(col * ndotl, 1.0);
        return;
    } else if (debugMode == 2) {
        outColor = vec4(N * 0.5 + 0.5, 1.0);
        return;
    } else if (debugMode == 3) {
        outColor = vec4(vec3(inSlope), 1.0);
        return;
    }

    float h = inHeight;
    float relH = (h - waterHeight) / amplitude;
    float slope = inSlope;

    float slopeNoise = gradientNoise(inWorldPos.xz * 0.35) * 0.12;
    float cliffFactor = smoothstep(0.28, 0.55, slope + slopeNoise);
    float talusMask = smoothstep(0.18, 0.34, slope + slopeNoise * 0.5) * (1.0 - cliffFactor);

    // 16 Material Layers:
    // 0:Grass, 1:Granite, 2:Sand, 3:Snow, 4:Sandstone, 5:Limestone, 6:AutumnLeaves, 7:Tundra
    // 8:TalusScree, 9:WetCobbles, 10:PineNeedles, 11:HeatherPeat, 12:GlacialIce, 13:Basalt, 14:CliffMoss
    float weights[15];
    for (int i = 0; i < 15; ++i) weights[i] = 0.0;
    float isSnow = 0.0;

    float shoreCobble = smoothstep(0.01, 0.06, relH) * (1.0 - smoothstep(0.06, 0.14, relH)) * (1.0 - cliffFactor);

    if (preset == 0u) { // Mountains
        float sandToGrass = smoothstep(-0.02, 0.08, relH);
        float grassToRock = smoothstep(0.35, 0.65, relH);
        weights[2] = (1.0 - sandToGrass) * (1.0 - shoreCobble * 0.5);
        weights[9] = shoreCobble * 0.65;
        weights[0] = sandToGrass * (1.0 - grassToRock) * (1.0 - cliffFactor) * (1.0 - talusMask * 0.65);
        weights[8] = sandToGrass * (1.0 - grassToRock * 0.5) * talusMask * 0.85;
        weights[1] = clamp(grassToRock + cliffFactor, 0.0, 1.0) * (1.0 - weights[2] * 0.5);
        float snowAlt = smoothstep(0.55, 0.75, relH + slopeNoise);
        float snowSlope = 1.0 - smoothstep(0.25, 0.55, slope);
        weights[3] = clamp(snowAlt * snowSlope * 1.2, 0.0, 1.0);
        weights[12] = clamp(snowAlt * (1.0 - snowSlope) * 0.45, 0.0, 0.55);
        float cov = clamp(weights[3] + weights[12], 0.0, 1.0);
        weights[0] *= (1.0 - cov);
        weights[1] *= (1.0 - cov);
        weights[2] *= (1.0 - cov);
        weights[8] *= (1.0 - cov);
        isSnow = cov;
    } else if (preset == 1u) { // Hills
        float sandToGrass = smoothstep(-0.03, 0.06, relH);
        weights[2] = 1.0 - sandToGrass;
        weights[9] = shoreCobble * 0.55;
        weights[0] = sandToGrass * (1.0 - cliffFactor * 0.85);
        weights[1] = sandToGrass * cliffFactor * 0.85;
    } else if (preset == 2u) { // Canyons
        float sandToRock = smoothstep(0.0, 0.08, relH);
        float topGrass = smoothstep(0.70, 0.95, relH) * (1.0 - cliffFactor);
        weights[2] = 1.0 - sandToRock;
        weights[0] = topGrass;
        weights[4] = sandToRock * (1.0 - topGrass);
        weights[8] = sandToRock * talusMask * 0.45;
    } else if (preset == 3u) { // Islands
        float beachToJungle = smoothstep(0.01, 0.10, relH);
        float basaltAlt = smoothstep(0.50, 0.90, relH);
        float basaltMask = clamp(basaltAlt + cliffFactor * 0.90, 0.0, 1.0);
        weights[2] = 1.0 - beachToJungle;
        weights[0] = beachToJungle * (1.0 - basaltMask);
        weights[13] = beachToJungle * basaltMask;
    } else if (preset == 5u) { // Alpine Emerald Valley
        float sandToGrass = smoothstep(-0.01, 0.07, relH);
        float grassToRock = smoothstep(0.28, 0.52, relH);
        float pineFloor = smoothstep(0.10, 0.35, relH) * (1.0 - grassToRock) * (1.0 - cliffFactor) *
                          smoothstep(-0.1, 0.3, fbm(inWorldPos.xz * 0.022, 2));
        weights[2] = 1.0 - sandToGrass;
        weights[9] = shoreCobble * 0.70;
        weights[0] = sandToGrass * (1.0 - grassToRock) * (1.0 - cliffFactor) * (1.0 - pineFloor * 0.75);
        weights[10] = sandToGrass * pineFloor * 0.75;
        weights[8] = sandToGrass * talusMask * 0.65;
        weights[1] = clamp(grassToRock + cliffFactor, 0.0, 1.0) * (1.0 - weights[2] * 0.5);
        float snowAlt = smoothstep(0.50, 0.72, relH + slopeNoise);
        float snowSlope = 1.0 - smoothstep(0.26, 0.56, slope);
        weights[3] = clamp(snowAlt * snowSlope * 1.2, 0.0, 1.0);
        weights[12] = clamp(snowAlt * (1.0 - snowSlope) * 0.5, 0.0, 0.6);
        float cov = clamp(weights[3] + weights[12], 0.0, 1.0);
        weights[0] *= (1.0 - cov);
        weights[1] *= (1.0 - cov);
        weights[2] *= (1.0 - cov);
        weights[8] *= (1.0 - cov);
        weights[10] *= (1.0 - cov);
        isSnow = cov;
    } else if (preset == 6u) { // Arctic Tundra & Fjords
        float snowMask = smoothstep(0.28, 0.62, relH + slopeNoise * 1.4) * (1.0 - smoothstep(0.32, 0.62, slope));
        float iceMask = smoothstep(0.45, 0.75, relH) * cliffFactor;
        weights[1] = cliffFactor * 0.65 * (1.0 - iceMask);
        weights[12] = iceMask * 0.85;
        weights[7] = (1.0 - cliffFactor * 0.85) * (1.0 - snowMask);
        weights[3] = (1.0 - cliffFactor * 0.85) * snowMask;
        isSnow = clamp(weights[3] + weights[12], 0.0, 1.0);
    } else if (preset == 7u) { // Autumn Highlands
        float shoreSand = 1.0 - smoothstep(-0.02, 0.06, relH);
        float rockMask = clamp(smoothstep(0.55, 0.85, relH) + cliffFactor * 0.90, 0.0, 1.0);
        float autPatch = smoothstep(-0.20, 0.35, fbm(inWorldPos.xz * 0.018, 2));
        float heatherPatch = smoothstep(0.05, 0.45, fbm(inWorldPos.xz * 0.032 + vec2(9.1, 4.3), 2));
        weights[2] = shoreSand;
        weights[9] = shoreCobble * 0.60;
        weights[1] = (1.0 - shoreSand) * rockMask;
        weights[6] = (1.0 - shoreSand) * (1.0 - rockMask) * mix(0.35, 0.75, autPatch) * (1.0 - heatherPatch * 0.5);
        weights[11] = (1.0 - shoreSand) * (1.0 - rockMask) * heatherPatch * 0.65;
        weights[0] = (1.0 - shoreSand) * (1.0 - rockMask) * (1.0 - mix(0.45, 0.95, autPatch)) * (1.0 - heatherPatch * 0.5);
    } else if (preset == 8u) { // Karst Peaks & Bamboo
        float sandMask = 1.0 - smoothstep(-0.02, 0.06, relH);
        float karstWall = smoothstep(0.24, 0.50, slope + slopeNoise * 0.8);
        float dampMoss = smoothstep(0.1, 0.45, fbm(inWorldPos.xz * 0.03, 2)) * karstWall;
        weights[2] = sandMask;
        weights[5] = (1.0 - sandMask) * (karstWall - dampMoss * 0.55);
        weights[14] = (1.0 - sandMask) * dampMoss * 0.55;
        weights[0] = (1.0 - sandMask) * (1.0 - karstWall);
    } else { // Multi-Biome World
        vec2 macroP = inWorldPos.xz * 0.00045;
        float continent = fbm(macroP, 3);
        float moisture  = fbm(macroP + vec2(12.3, 45.6), 3);
        float temp      = fbm(macroP + vec2(78.9, 13.4), 3);
        float wIsland   = smoothstep(0.05, -0.20, continent);
        float wHighland = smoothstep(-0.10, 0.25, continent);
        float wMid      = 1.0 - max(wIsland, wHighland);
        float coldMask  = smoothstep(0.05, -0.22, temp);
        float humidMask = smoothstep(-0.05, 0.22, moisture);

        float sandMask = 1.0 - smoothstep(-0.02, 0.08, relH);
        weights[2] = sandMask;
        weights[9] = shoreCobble * 0.55;
        float rem = 1.0 - weights[2];
        weights[0] = rem * (wMid * (1.0 - smoothstep(-0.05, 0.20, temp)) + wIsland) * (1.0 - cliffFactor);
        weights[6] = rem * wMid * smoothstep(-0.05, 0.20, temp) * (1.0 - cliffFactor);
        weights[7] = rem * wHighland * coldMask * (1.0 - cliffFactor * 0.8);
        weights[5] = rem * wHighland * (1.0 - coldMask) * humidMask * cliffFactor;
        weights[0] += rem * wHighland * (1.0 - coldMask) * humidMask * (1.0 - cliffFactor);
        weights[1] = rem * cliffFactor * (1.0 - humidMask);
        weights[8] = rem * talusMask * 0.45;
        weights[4] = rem * wHighland * (1.0 - coldMask) * (1.0 - humidMask) * 0.45;
        isSnow = smoothstep(0.55, 0.80, relH) * coldMask * (1.0 - slope * 0.6);
        weights[3] = isSnow * 0.85;
    }

    vec3 surfaceAlbedo = vec3(0.0);
    vec3 tangentNorm = vec3(0.0, 0.0, 1.0);
    float surfaceRoughness = 0.85;
    float bakedAO = 1.0;
    float pomShadow = 1.0;

    float camDist = length(ubo.cameraPos.xyz - inWorldPos);
    vec3 upRef = (abs(N.y) < 0.99) ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(upRef, N));
    vec3 B = cross(N, T);

    vec2 uvBase = inWorldPos.xz * 0.14;
    vec2 uvDx = dFdx(uvBase);
    vec2 uvDy = dFdy(uvBase);
    vec2 triDxX = dFdx(inWorldPos.zy * 0.085);
    vec2 triDyX = dFdy(inWorldPos.zy * 0.085);
    vec2 triDxY = dFdx(inWorldPos.xz * 0.085);
    vec2 triDyY = dFdy(inWorldPos.xz * 0.085);
    vec2 triDxZ = dFdx(inWorldPos.xy * 0.085);
    vec2 triDyZ = dFdy(inWorldPos.xy * 0.085);

    if (ubo.shadowParams.w > 0.5) {
        vec2 uv = uvBase;

        // Near-camera POM using the dominant material layer
        float pomScale = ubo.materialParams.x * (1.0 - smoothstep(22.0, 38.0, camDist));
        if (pomScale > 0.0005 && slope < 0.55) {
            int domLayer = 0;
            float maxW = -1.0;
            for (int i = 0; i < 15; ++i) {
                if (weights[i] > maxW) {
                    maxW = weights[i];
                    domLayer = i;
                }
            }
            vec3 viewTS = vec3(dot(V, T), dot(V, B), dot(V, N));
            vec3 lightTS = vec3(dot(L, T), dot(L, B), dot(L, N));
            uv = computePOM(float(domLayer), uv, viewTS, pomScale, pomShadow, lightTS);
        }

        vec4 albedos[15];
        vec4 norms[15];
        float maxH = -1.0;

        for (int i = 0; i < 15; ++i) {
            if (weights[i] > 0.04) {
                if (camDist > 420.0) {
                    albedos[i] = textureGrad(uMaterialAlbedo, vec3(uv * 0.65, float(i)), uvDx * 0.65, uvDy * 0.65);
                    norms[i] = textureGrad(uMaterialNormalORM, vec3(uv * 0.65, float(i)), uvDx * 0.65, uvDy * 0.65);
                } else if (camDist < 220.0 && slope > 0.35 && (i == 1 || i == 4 || i == 5 || i == 13 || i == 14)) {
                    sampleTriplanarLayer(float(i), inWorldPos, N, triDxX, triDyX, triDxY, triDyY, triDxZ, triDyZ, albedos[i], norms[i]);
                } else {
                    sampleStochasticLayer(float(i), uv, uvDx, uvDy, albedos[i], norms[i]);
                }
                maxH = max(maxH, albedos[i].a + weights[i]);
            }
        }

        // Height-based splat blending
        float blendDepth = max(ubo.materialParams.y, 0.04);
        float hThreshold = maxH - blendDepth;
        float sumW = 0.0;
        vec3 accAlbedo = vec3(0.0);
        vec2 accNormXY = vec2(0.0);
        float accRough = 0.0;
        float accAO = 0.0;

        for (int i = 0; i < 15; ++i) {
            if (weights[i] > 0.04) {
                float hw = max(albedos[i].a + weights[i] - hThreshold, 0.0);
                hw = hw * weights[i];
                sumW += hw;
                accAlbedo += albedos[i].rgb * hw;
                accNormXY += (norms[i].xy * 2.0 - 1.0) * hw;
                accRough += norms[i].z * hw;
                accAO += norms[i].w * hw;
            }
        }

        float invW = 1.0 / max(sumW, 1e-4);
        // Dual-scale macro + micro albedo variation
        float macroTint = fbm(inWorldPos.xz * 0.025, 2) * 0.16 + 1.0;
        float microTint = fbm(inWorldPos.xz * 0.12, 2) * 0.08 + 1.0;
        surfaceAlbedo = accAlbedo * invW * macroTint * microTint;
        float nScale = (ubo.materialParams.w > 0.01) ? ubo.materialParams.w : 1.18;
        tangentNorm = normalize(vec3(accNormXY * invW * nScale, 1.0));
        surfaceRoughness = accRough * invW;
        bakedAO = accAO * invW;
    } else {
        vec3 colGrass  = vec3(0.11, 0.29, 0.06);
        vec3 colRock   = vec3(0.20, 0.21, 0.23);
        vec3 colSand   = vec3(0.58, 0.47, 0.29);
        vec3 colSnow   = vec3(0.88, 0.92, 0.97);
        vec3 colClay   = vec3(0.50, 0.22, 0.11);
        vec3 colBasalt = vec3(0.10, 0.11, 0.12);
        vec3 colSavanna = vec3(0.42, 0.34, 0.14);
        vec3 colTundra = vec3(0.22, 0.23, 0.16);
        float wSum = max(weights[0] + weights[1] + weights[2] + weights[3] + weights[4] + weights[5] + weights[6] + weights[7] + weights[8] + weights[9] + weights[10] + weights[11] + weights[12] + weights[13] + weights[14], 1e-4);
        surfaceAlbedo = (colGrass * weights[0] + colRock * weights[1] + colSand * weights[2] + colSnow * weights[3] +
                         colClay * weights[4] + colBasalt * weights[5] + colSavanna * weights[6] + colTundra * weights[7] +
                         colRock * (weights[8] + weights[9] + weights[13]) + colGrass * (weights[10] + weights[11] + weights[14]) +
                         colSnow * weights[12]) / wSum;
        surfaceRoughness = mix(0.85, 0.40, isSnow);
    }

    vec3 finalNormal = normalize(T * tangentNorm.x + B * tangentNorm.y + N * tangentNorm.z);
    float roughness = clamp(surfaceRoughness, 0.08, 0.98);

    if (debugMode == 4) {
        outColor = vec4(surfaceAlbedo, 1.0);
        return;
    } else if (debugMode == 5) {
        outColor = vec4(finalNormal * 0.5 + 0.5, 1.0);
        return;
    } else if (debugMode == 6) {
        outColor = vec4(roughness, bakedAO, pomShadow, 1.0);
        return;
    }

    // Dynamic Weather: Snow Accumulation & Rain Wetness / Puddles
    float cloudCoverage = clamp(ubo.weatherParams.x, 0.0, 1.0);
    float weatherWetness = clamp(ubo.weatherParams.y, 0.0, 1.0);
    float weatherSnow = clamp(ubo.weatherParams.z, 0.0, 1.0);
    float windSpeed = max(ubo.weatherParams2.x, 1.0);
    float fogMult = max(ubo.weatherParams2.y, 0.5);
    float lightning = ubo.weatherParams2.z;
    float timeVal = ubo.terrainParams.z;

    if (weatherSnow > 0.01 && h > waterHeight + 0.5) {
        float snowMask = smoothstep(0.35, 0.75, N.y + gradientNoise(inWorldPos.xz * 0.25) * 0.15) * weatherSnow;
        surfaceAlbedo = mix(surfaceAlbedo, vec3(0.88, 0.92, 0.97), snowMask * 0.92);
        roughness = mix(roughness, 0.36, snowMask);
        isSnow = max(isSnow, snowMask);
    }

    // Underwater, Shoreline Wetness & Rain Puddles
    if (h < waterHeight) {
        vec3 submergedSand = vec3(0.14, 0.12, 0.10);
        vec3 riverBed = vec3(0.10, 0.09, 0.08);
        vec3 underwaterAlbedo = mix(submergedSand, riverBed, smoothstep(0.0, 0.5, inSlope));
        float depth = waterHeight - h;
        surfaceAlbedo = mix(surfaceAlbedo * 0.65, underwaterAlbedo, smoothstep(0.2, 2.5, depth));
        roughness = 0.25;
    } else {
        float shoreWet = smoothstep(1.6, 0.0, h - waterHeight);
        float totalWet = clamp(max(shoreWet, weatherWetness), 0.0, 1.0);
        surfaceAlbedo = mix(surfaceAlbedo, surfaceAlbedo * 0.56, totalWet * 0.72);
        roughness = mix(roughness, 0.16, totalWet * 0.85);

        // Flat rain puddles with animated raindrop ripples
        if (weatherWetness > 0.25 && slope < 0.08) {
            float puddleNoise = fbm(inWorldPos.xz * 0.09, 2);
            float puddleMask = smoothstep(0.08, 0.28, puddleNoise + (weatherWetness - 0.5) * 0.35) * smoothstep(0.08, 0.02, slope);
            if (puddleMask > 0.01) {
                float r1 = sin(length(fract(inWorldPos.xz * 0.8) - 0.5) * 28.0 - timeVal * 10.0) * 0.04;
                vec3 puddleN = normalize(vec3(r1, 1.0, r1 * 0.7));
                finalNormal = normalize(mix(finalNormal, puddleN, puddleMask * 0.85));
                roughness = mix(roughness, 0.04, puddleMask);
                surfaceAlbedo = mix(surfaceAlbedo, surfaceAlbedo * 0.45, puddleMask * 0.7);
            }
        }
    }

    // Cook-Torrance PBR Direct Lighting + 4-Cascade CSM Shadow + Drifting Cloud Shadows
    float viewDepth = max(-(ubo.view * vec4(inWorldPos, 1.0)).z, 0.0);
    float shadow = sampleTerrainShadow(inWorldPos, N, L, viewDepth) * pomShadow;

    if (cloudCoverage > 0.10) {
        vec2 cloudProjXZ = inWorldPos.xz + L.xz / max(abs(L.y), 0.15) * 1200.0;
        vec2 cloudDrift = vec2(timeVal * windSpeed * 1.4, timeVal * windSpeed * 0.7);
        float cShadow = fbm((cloudProjXZ + cloudDrift) * 0.0012, 3) * 0.5 + 0.5;
        float cAtten = mix(1.0, 0.38, smoothstep(1.0 - cloudCoverage * 0.85, 1.0 - cloudCoverage * 0.85 + 0.30, cShadow));
        shadow *= cAtten;
    }

    float NdotL = max(dot(finalNormal, L), 0.0);
    float NdotV = max(dot(finalNormal, V), 0.001);
    float NdotH = max(dot(finalNormal, H), 0.0);
    float HdotV = max(dot(H, V), 0.0);

    vec3 F0 = mix(vec3(0.04), vec3(0.03), isSnow);
    float NDF = D_GGX(NdotH, roughness);
    float G = G_Smith(NdotV, NdotL, roughness);
    vec3 F = F_Schlick(HdotV, F0);

    vec3 numerator = NDF * G * F;
    float denominator = max(4.0 * NdotV * NdotL, 0.001);
    vec3 specularBRDF = numerator / denominator;
    vec3 kD = (vec3(1.0) - F);

    float sunIntensity = ubo.atmosphereParams.z;
    vec3 sunRadiance = ubo.sunColor.rgb * sunIntensity * mix(1.0, 0.45, smoothstep(0.65, 0.98, cloudCoverage));
    vec3 directPBR = (kD * (surfaceAlbedo / PI) + specularBRDF) * sunRadiance * NdotL * shadow;

    // Lightning flash illumination
    if (lightning > 0.01) {
        directPBR += (surfaceAlbedo / PI) * vec3(0.75, 0.85, 1.0) * lightning * 3.5 * clamp(N.y * 0.5 + 0.5, 0.2, 1.0);
    }

    // Soft wrap fill
    float wrapFill = pow(clamp(dot(finalNormal, L) * 0.35 + 0.65, 0.0, 1.0), 2.0) * 0.06;
    directPBR += surfaceAlbedo * sunRadiance * wrapFill * mix(0.25, 1.0, shadow);

    // Caustics on submerged floor
    if (h < waterHeight && L.y > -0.05) {
        vec2 cUV1 = inWorldPos.xz * 0.45 + vec2(timeVal * 0.4, timeVal * 0.25);
        vec2 cUV2 = inWorldPos.xz * 0.75 - vec2(timeVal * 0.3, -timeVal * 0.5);
        float c1 = abs(sin(cUV1.x * 3.14 + sin(cUV1.y * 2.5 + timeVal)));
        float c2 = abs(cos(cUV2.x * 2.7 + cos(cUV2.y * 3.2 - timeVal)));
        float caustic = pow(c1 * c2, 1.6) * 1.8;
        float depthAtten = clamp(1.0 - (waterHeight - h) * 0.12, 0.0, 1.0);
        directPBR += surfaceAlbedo * sunRadiance * caustic * depthAtten * 0.35 * max(L.y, 0.0) * shadow;
    }

    // Hemisphere Sky IBL & Ambient Occlusion
    float slopeAO = clamp(1.0 - inSlope * 0.25, 0.55, 1.0);
    float valleyAO = clamp(smoothstep(-10.0, 25.0, inHeight - waterHeight) * 0.25 + 0.75, 0.60, 1.0);
    float ao = slopeAO * valleyAO * bakedAO;

    float iblStrength = ubo.atmosphereParams.w;
    vec3 skyZenithLUT  = textureLod(uSkyViewLUT, dirToSkyViewUV(vec3(0.0, 0.85, 0.1)), 0.0).rgb;
    vec3 skyHorizonLUT = textureLod(uSkyViewLUT, dirToSkyViewUV(normalize(vec3(D.x, 0.06, D.z))), 0.0).rgb;
    vec3 skyAmb    = skyZenithLUT * 0.55 + ubo.skyColorZenith.rgb * ubo.skyColorZenith.a * 0.95 + vec3(0.015, 0.022, 0.038);
    vec3 groundAmb = skyHorizonLUT * 0.28 + ubo.skyColorHorizon.rgb * 0.25 * ubo.skyColorZenith.a + vec3(0.010, 0.012, 0.018);
    vec3 irradiance = mix(groundAmb, skyAmb, finalNormal.y * 0.5 + 0.5) * iblStrength;

    vec3 F_ibl = F_Schlick(NdotV, F0) * (1.0 - roughness * 0.75);
    vec3 reflDir = reflect(-V, finalNormal);
    vec3 envSpec = textureLod(uSkyViewLUT, dirToSkyViewUV(vec3(reflDir.x, max(reflDir.y, 0.02), reflDir.z)), 0.0).rgb * 0.45 * iblStrength;
    vec3 ambientPBR = (surfaceAlbedo * (1.0 - F_ibl) * irradiance + envSpec * F_ibl) * ao;

    vec3 litColor = ambientPBR + directPBR;

    // Atmospheric Distance Fog & Valley Mist matched to SkyView LUT
    float dist = camDist;
    float maxDist = max(ubo.biomeParams.w, 150.0);

    float distFactor = clamp((dist / maxDist) * fogMult, 0.0, 1.0);
    float expFog = 1.0 - exp(-pow(distFactor * 1.7, 2.0));
    float edgeFade = smoothstep(0.70, 0.94, clamp(dist / maxDist, 0.0, 1.0));
    float distFog = clamp(max(expFog, edgeFade), 0.0, 1.0);

    float heightHaze = exp(-max(inHeight - waterHeight, 0.0) * 0.035) * (0.22 * fogMult);
    float valleyFog = heightHaze * clamp(dist / (maxDist * 0.4), 0.0, 1.0);

    float fogFactor = clamp(distFog + valleyFog, 0.0, 1.0);

    vec3 fogDir = normalize(vec3(D.x, max(D.y, 0.015), D.z));
    vec3 skyFog = textureLod(uSkyViewLUT, dirToSkyViewUV(fogDir), 0.0).rgb;
    float stormDim = smoothstep(0.60, 0.98, cloudCoverage);
    vec3 stormTint = mix(vec3(0.06, 0.07, 0.09), vec3(0.28, 0.30, 0.34), ubo.sunColor.a);
    vec3 fogColor = mix(skyFog, stormTint, stormDim * 0.65);

    vec3 finalColor = mix(litColor, fogColor, fogFactor);
    outColor = vec4(max(finalColor, vec3(0.0)), 1.0);
}
