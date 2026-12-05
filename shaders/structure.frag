#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;
layout(location = 3) in vec3 inLocalPos;
layout(location = 4) in vec2 inUV;
layout(location = 5) in float inMatId;
layout(location = 6) in float inColorVar;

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
layout(set = 2, binding = 1) uniform sampler2D uSkyViewLUT;
layout(set = 2, binding = 2) uniform sampler2DArray uMaterialAlbedo;
layout(set = 2, binding = 3) uniform sampler2DArray uMaterialNormalORM;

const float PI = 3.14159265359;

vec2 dirToSkyViewUV(vec3 dir) {
    float azimuth = atan(dir.z, dir.x);
    float u = azimuth / (2.0 * PI) + 0.5;
    float lat = asin(clamp(dir.y, -1.0, 1.0));
    float v = 0.5 + 0.5 * sign(lat) * sqrt(abs(lat) / (PI * 0.5));
    return vec2(u, clamp(v, 0.002, 0.998));
}

float hash31S(vec3 p) {
    p = fract(p * vec3(443.897, 441.423, 437.195));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

float noise3DS(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);
    float n000 = hash31S(i + vec3(0,0,0)), n100 = hash31S(i + vec3(1,0,0));
    float n010 = hash31S(i + vec3(0,1,0)), n110 = hash31S(i + vec3(1,1,0));
    float n001 = hash31S(i + vec3(0,0,1)), n101 = hash31S(i + vec3(1,0,1));
    float n011 = hash31S(i + vec3(0,1,1)), n111 = hash31S(i + vec3(1,1,1));
    return mix(mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y),
               mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y), u.z);
}

float sampleShadow(vec3 worldPos, vec3 N, vec3 L, float viewDepth) {
    float strength = ubo.shadowParams.x;
    if (strength <= 0.001) return 1.0;

    int cascade = 3;
    if (viewDepth < ubo.cascadeSplits.x) cascade = 0;
    else if (viewDepth < ubo.cascadeSplits.y) cascade = 1;
    else if (viewDepth < ubo.cascadeSplits.z) cascade = 2;

    float normalOffset = 0.06 * float(cascade + 1);
    vec4 lsPos = ubo.lightSpaceMatrices[cascade] * vec4(worldPos + N * normalOffset, 1.0);
    vec3 proj = lsPos.xyz / lsPos.w;
    vec2 tileUV = proj.xy * 0.5 + 0.5;
    if (any(lessThan(tileUV, vec2(0.01))) || any(greaterThan(tileUV, vec2(0.99))) || proj.z > 1.0) {
        return 1.0;
    }

    vec2 tileOffset = vec2(float(cascade % 2), float(cascade / 2)) * 0.5;
    vec2 atlasUV = tileOffset + tileUV * 0.5;
    float bias = ubo.shadowParams.y * float(cascade + 1);

    vec2 texel = vec2(1.0 / 4096.0);
    float shadow = 0.0;
    vec2 offsets[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
    for (int i = 0; i < 4; ++i) {
        float d = texture(uShadowAtlas, atlasUV + offsets[i] * texel).r;
        shadow += ((proj.z - bias) <= d) ? 1.0 : 0.0;
    }
    shadow *= 0.25;
    float distFade = 1.0 - smoothstep(ubo.cascadeSplits.w * 0.80, ubo.cascadeSplits.w, viewDepth);
    return mix(1.0, shadow, strength * distFade);
}

void main() {
    vec3 N = normalize(inNormal);
    vec3 L = normalize(ubo.sunDir.xyz);
    vec3 D = normalize(inWorldPos - ubo.cameraPos.xyz);
    vec3 V = -D;

    float dist = length(ubo.cameraPos.xyz - inWorldPos);
    float maxDist = max(ubo.biomeParams.w, 150.0);
    float distFactor = clamp(dist / maxDist, 0.0, 1.0);

    vec4 currClip = ubo.unjitteredViewProj * vec4(inWorldPos, 1.0);
    vec4 prevClip = ubo.prevUnjitteredViewProj * vec4(inWorldPos, 1.0);
    vec2 currUV = (currClip.xy / max(currClip.w, 1e-5)) * 0.5 + 0.5;
    vec2 prevUV = (prevClip.xy / max(prevClip.w, 1e-5)) * 0.5 + 0.5;
    outMotion = currUV - prevUV;

    int matId = int(inMatId + 0.5);
    outReactive = (matId == 6) ? 0.85 : 0.08;

    float time = ubo.terrainParams.z;
    vec3 albedo = inColor;
    float roughness = 0.78;
    float ao = 1.0;
    vec3 emissive = vec3(0.0);

    if (matId == 0) {
        // Stone / cobblestone masonry (layer 1 granite / 5 cobblestone)
        float layer = 5.0;
        vec4 texAlb = texture(uMaterialAlbedo, vec3(inUV * 1.3, layer));
        vec4 texNorm = texture(uMaterialNormalORM, vec3(inUV * 1.3, layer));
        albedo = mix(albedo, texAlb.rgb * 1.15, 0.55);
        roughness = texNorm.z;
        ao = texNorm.w;
        vec2 txy = texNorm.xy * 2.0 - 1.0;
        N = normalize(N + vec3(txy.x, 0.0, txy.y) * 0.45);
    } else if (matId == 1) {
        // Timber / wooden planks (layer 15 bark / wood grain)
        vec4 texAlb = texture(uMaterialAlbedo, vec3(inUV * vec2(1.0, 1.6), 15.0));
        vec4 texNorm = texture(uMaterialNormalORM, vec3(inUV * vec2(1.0, 1.6), 15.0));
        albedo = mix(albedo, texAlb.rgb * 1.25, 0.52);
        roughness = clamp(texNorm.z * 0.9, 0.45, 0.92);
        ao = texNorm.w;
        vec2 txy = texNorm.xy * 2.0 - 1.0;
        N = normalize(N + vec3(txy.x, 0.0, txy.y) * 0.35);
    } else if (matId == 2) {
        // Roof tiles / thatch
        float tileNoise = sin(inUV.x * 36.0) * 0.5 + 0.5;
        albedo *= mix(0.84, 1.12, tileNoise);
        roughness = 0.72;
    } else if (matId == 3) {
        // Steel / dark iron (rails, pylons, lanterns)
        roughness = 0.35;
    } else if (matId == 4) {
        // Canyon sandstone / natural cliff rock arch (layer 4)
        vec4 texAlb = texture(uMaterialAlbedo, vec3(inUV * 1.2, 4.0));
        vec4 texNorm = texture(uMaterialNormalORM, vec3(inUV * 1.2, 4.0));
        float strata = sin(inWorldPos.y * 1.6 + noise3DS(inWorldPos * 0.35) * 2.5) * 0.5 + 0.5;
        albedo = mix(albedo, texAlb.rgb * 1.15, 0.55) * mix(0.82, 1.15, strata);
        roughness = texNorm.z;
        ao = texNorm.w;
        vec2 txy = texNorm.xy * 2.0 - 1.0;
        N = normalize(N + vec3(txy.x, 0.0, txy.y) * 0.5);
    } else if (matId == 5) {
        // Warm emissive windows / lantern / beacon
        float nightBoost = mix(2.8, 0.7, clamp(ubo.sunColor.a, 0.0, 1.0));
        emissive = vec3(1.0, 0.68, 0.28) * nightBoost * (0.85 + 0.15 * sin(time * 3.5 + inWorldPos.x));
        roughness = 0.25;
    } else if (matId == 6) {
        // Waterfall cascade with scrolling whitewater streaks
        float flowUV = inUV.y * 4.0 - time * 2.6;
        float streak1 = sin(inUV.x * 28.0 + sin(flowUV * 2.1) * 1.4) * 0.5 + 0.5;
        float streak2 = cos(flowUV * 5.2 + inUV.x * 16.0) * 0.5 + 0.5;
        float foam = smoothstep(0.28, 0.92, streak1 * 0.65 + streak2 * 0.45);
        albedo = mix(vec3(0.18, 0.48, 0.64), vec3(0.92, 0.96, 1.0), foam);
        emissive = vec3(0.14, 0.19, 0.23) * foam * max(ubo.sunColor.a, 0.25);
        roughness = 0.16;
    } else {
        // Cave dark interior
        albedo *= 0.22;
        ao = 0.20;
        roughness = 0.95;
    }

    // Weather snow & wetness on exterior exposed surfaces
    float snowAmt = clamp(ubo.weatherParams.z, 0.0, 1.0);
    float wetAmt = clamp(ubo.weatherParams.y, 0.0, 1.0);
    if (matId != 5 && matId != 6 && matId != 7) {
        float upMask = smoothstep(0.45, 0.85, N.y);
        albedo = mix(albedo, vec3(0.88, 0.92, 0.97), snowAmt * upMask * 0.72);
        roughness = mix(roughness, 0.24, wetAmt * 0.65);
        albedo *= mix(1.0, 0.68, wetAmt * (1.0 - snowAmt) * 0.45);
    }

    float sunIntensity = ubo.atmosphereParams.z;
    float iblStrength = ubo.atmosphereParams.w;
    vec3 sunRadiance = ubo.sunColor.rgb * sunIntensity;

    float NdotL = max(dot(N, L), 0.0);
    float viewDepth = max(-(ubo.view * vec4(inWorldPos, 1.0)).z, 0.0);
    float shadow = sampleShadow(inWorldPos, N, L, viewDepth);

    vec3 H = normalize(L + V);
    float specPow = mix(64.0, 8.0, roughness);
    float spec = pow(max(dot(N, H), 0.0), specPow) * mix(0.35, 0.04, roughness) * step(0.0, NdotL);

    vec3 directLight = sunRadiance * (NdotL / PI + spec) * shadow;

    vec3 skyZenithLUT  = texture(uSkyViewLUT, dirToSkyViewUV(vec3(0.0, 0.85, 0.1))).rgb;
    vec3 skyHorizonLUT = texture(uSkyViewLUT, dirToSkyViewUV(normalize(vec3(D.x, 0.06, D.z)))).rgb;
    vec3 skyAmb = skyZenithLUT * 0.55 + ubo.skyColorZenith.rgb * ubo.skyColorZenith.a * 0.95 + vec3(0.015, 0.022, 0.038);
    vec3 groundAmb = skyHorizonLUT * 0.28 + ubo.skyColorHorizon.rgb * 0.25 * ubo.skyColorZenith.a + vec3(0.010, 0.012, 0.018);
    vec3 ambient = mix(groundAmb, skyAmb, N.y * 0.5 + 0.5) * iblStrength * ao;

    vec3 litColor = albedo * (ambient + directLight) + emissive;

    float waterHeight = ubo.terrainParams.x;
    float heightHaze = exp(-max(inWorldPos.y - waterHeight, 0.0) * 0.035) * 0.22;
    float valleyFog = heightHaze * clamp(dist / (maxDist * 0.4), 0.0, 1.0);

    float expFog = 1.0 - exp(-pow(distFactor * 1.7, 2.0));
    float edgeFade = smoothstep(0.70, 0.94, distFactor);
    float distFog = clamp(max(expFog, edgeFade), 0.0, 1.0);
    float fogFactor = clamp(distFog + valleyFog, 0.0, 1.0);

    vec3 fogDir = normalize(vec3(D.x, max(D.y, 0.015), D.z));
    vec3 skyFog = texture(uSkyViewLUT, dirToSkyViewUV(fogDir)).rgb;
    float stormDim = smoothstep(0.60, 0.98, clamp(ubo.weatherParams.x, 0.0, 1.0));
    vec3 stormTint = mix(vec3(0.06, 0.07, 0.09), vec3(0.28, 0.30, 0.34), ubo.sunColor.a);
    vec3 fogColor = mix(skyFog, stormTint, stormDim * 0.65);

    vec3 finalColor = mix(litColor, fogColor, fogFactor);
    outColor = vec4(max(finalColor, vec3(0.0)), 1.0);
}
