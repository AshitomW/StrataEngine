#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;
layout(location = 3) in vec3 inLocalPos;
layout(location = 4) flat in uint inObjType;
layout(location = 5) in vec2 inUV;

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

float hash31F(vec3 p) {
    p = fract(p * vec3(443.897, 441.423, 437.195));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

float noise3D(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);
    float n000 = hash31F(i + vec3(0,0,0)), n100 = hash31F(i + vec3(1,0,0));
    float n010 = hash31F(i + vec3(0,1,0)), n110 = hash31F(i + vec3(1,1,0));
    float n001 = hash31F(i + vec3(0,0,1)), n101 = hash31F(i + vec3(1,0,1));
    float n011 = hash31F(i + vec3(0,1,1)), n111 = hash31F(i + vec3(1,1,1));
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
        float d = textureLod(uShadowAtlas, atlasUV + offsets[i] * texel, 0.0).r;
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

    if (distFactor >= 0.94) {
        discard;
    }

    float sunIntensity = ubo.atmosphereParams.z;
    float iblStrength = ubo.atmosphereParams.w;
    vec3 sunRadiance = ubo.sunColor.rgb * sunIntensity;

    float NdotL = max(dot(N, L), 0.0);
    float wrapLight = pow(clamp(dot(N, L) * 0.4 + 0.6, 0.0, 1.0), 1.8) * 0.25;

    // Back-lit subsurface scattering translucency through foliage
    vec3 backDir = normalize(L - N * 0.35);
    float sss = pow(clamp(dot(V, -backDir), 0.0, 1.0), 3.5) * 0.65 * ubo.sunColor.a;

    bool isRock = (inObjType == 4u || inObjType == 5u);
    bool isBark = (!isRock && inColor.r > inColor.g * 1.15 && inColor.b < inColor.g);

    // Subtle specular sheen
    vec3 H = normalize(L + V);
    float specPow = isRock ? 32.0 : 20.0;
    float spec = pow(max(dot(N, H), 0.0), specPow) * 0.08 * step(0.0, NdotL);

    float viewDepth = max(-(ubo.view * vec4(inWorldPos, 1.0)).z, 0.0);
    vec2 baseUVDx = dFdx(inUV);
    vec2 baseUVDy = dFdy(inUV);
    float shadow = sampleShadow(inWorldPos, N, L, viewDepth);

    vec3 albedo = inColor;
    float foliageAO = 1.0;

    if (isRock) {
        float rockLayer = (inObjType == 5u) ? 4.0 : 1.0;
        vec4 texAlb = textureGrad(uMaterialAlbedo, vec3(inUV * 1.4, rockLayer), baseUVDx * 1.4, baseUVDy * 1.4);
        vec4 texNorm = textureGrad(uMaterialNormalORM, vec3(inUV * 1.4, rockLayer), baseUVDx * 1.4, baseUVDy * 1.4);
        float rockMacro = noise3D(inWorldPos * 0.75);
        float lichen = smoothstep(0.62, 0.85, texAlb.a) * smoothstep(0.35, 0.75, N.y);
        albedo = mix(albedo, texAlb.rgb * 1.15, 0.58) * mix(0.75, 1.25, rockMacro);
        albedo = mix(albedo, vec3(0.18, 0.22, 0.11), lichen * (inObjType == 4u ? 0.40 : 0.12));
        foliageAO = texNorm.w;
        vec2 txy = texNorm.xy * 2.0 - 1.0;
        N = normalize(N + vec3(txy.x, 0.0, txy.y) * 0.42);
    } else if (isBark) {
        vec4 texAlb = textureGrad(uMaterialAlbedo, vec3(inUV * vec2(1.0, 1.5), 15.0), baseUVDx * vec2(1.0, 1.5), baseUVDy * vec2(1.0, 1.5));
        vec4 texNorm = textureGrad(uMaterialNormalORM, vec3(inUV * vec2(1.0, 1.5), 15.0), baseUVDx * vec2(1.0, 1.5), baseUVDy * vec2(1.0, 1.5));
        albedo = mix(albedo, texAlb.rgb * 1.2, 0.65);
        foliageAO = texNorm.w;
        vec2 txy = texNorm.xy * 2.0 - 1.0;
        N = normalize(N + vec3(txy.x, 0.0, txy.y) * 0.45);
    } else if (inObjType == 3u) {
        float ang = atan(inLocalPos.z, inLocalPos.x);
        float rib = cos(ang * 8.0) * 0.5 + 0.5;
        float speck = noise3D(inLocalPos * 7.0);
        albedo *= mix(0.72, 1.24, rib);
        albedo = mix(albedo, vec3(0.55, 0.52, 0.38), smoothstep(0.78, 0.92, speck) * 0.35);
        N = normalize(N + vec3(cos(ang), 0.0, sin(ang)) * ((rib - 0.5) * 0.45));
    } else {
        float leafLayer = (inObjType == 0u) ? 10.0 : ((inObjType == 8u || inObjType == 9u) ? 14.0 : 0.0);
        vec4 texAlb = textureGrad(uMaterialAlbedo, vec3(inUV * 1.8, leafLayer), baseUVDx * 1.8, baseUVDy * 1.8);
        vec4 texNorm = textureGrad(uMaterialNormalORM, vec3(inUV * 1.8, leafLayer), baseUVDx * 1.8, baseUVDy * 1.8);
        float cluster = noise3D(inLocalPos * 3.8 + vec3(0.0, inLocalPos.y * 1.2, 0.0));
        float crownAO = smoothstep(-0.2, 1.0, N.y) * 0.45 + 0.55;
        albedo *= mix(0.70, 1.32, cluster * 0.5 + texAlb.a * 0.5) * crownAO;
        if (inObjType == 11u) {
            float frost = clamp(ubo.weatherParams.z, 0.0, 1.0);
            albedo = mix(albedo, vec3(0.82, 0.88, 0.94), frost * 0.65 * smoothstep(0.2, 0.9, N.y));
        }
        foliageAO = mix(0.65, 1.0, texNorm.w);
        vec2 txy = texNorm.xy * 2.0 - 1.0;
        N = normalize(N + vec3(txy.x, (cluster - 0.5) * 0.35, txy.y) * 0.34);
    }

    float sssMask = (isRock || isBark) ? 0.0 : 1.0;
    vec3 directLight = (sunRadiance * ((NdotL * 0.85 + wrapLight) / PI + sss * sssMask / PI) + sunRadiance * spec) * shadow;

    vec3 skyZenithLUT  = textureLod(uSkyViewLUT, dirToSkyViewUV(vec3(0.0, 0.85, 0.1)), 0.0).rgb;
    vec3 skyHorizonLUT = textureLod(uSkyViewLUT, dirToSkyViewUV(normalize(vec3(D.x, 0.06, D.z))), 0.0).rgb;
    vec3 skyAmb = skyZenithLUT * 0.55 + ubo.skyColorZenith.rgb * ubo.skyColorZenith.a * 0.95 + vec3(0.015, 0.022, 0.038);
    vec3 groundAmb = skyHorizonLUT * 0.28 + ubo.skyColorHorizon.rgb * 0.25 * ubo.skyColorZenith.a + vec3(0.010, 0.012, 0.018);
    vec3 ambient = mix(groundAmb, skyAmb, N.y * 0.5 + 0.5) * iblStrength * foliageAO;

    vec3 litColor = albedo * (ambient + directLight);

    float waterHeight = ubo.terrainParams.x;
    float heightHaze = exp(-max(inWorldPos.y - waterHeight, 0.0) * 0.035) * 0.22;
    float valleyFog = heightHaze * clamp(dist / (maxDist * 0.4), 0.0, 1.0);

    float expFog = 1.0 - exp(-pow(distFactor * 1.7, 2.0));
    float edgeFade = smoothstep(0.70, 0.94, distFactor);
    float distFog = clamp(max(expFog, edgeFade), 0.0, 1.0);
    float fogFactor = clamp(distFog + valleyFog, 0.0, 1.0);

    vec3 fogDir = normalize(vec3(D.x, max(D.y, 0.015), D.z));
    vec3 skyFog = textureLod(uSkyViewLUT, dirToSkyViewUV(fogDir), 0.0).rgb;
    float stormDim = smoothstep(0.60, 0.98, clamp(ubo.weatherParams.x, 0.0, 1.0));
    vec3 stormTint = mix(vec3(0.06, 0.07, 0.09), vec3(0.28, 0.30, 0.34), ubo.sunColor.a);
    vec3 fogColor = mix(skyFog, stormTint, stormDim * 0.65);

    vec3 finalColor = mix(litColor, fogColor, fogFactor);
    outColor = vec4(max(finalColor, vec3(0.0)), 1.0);

    vec4 currClip = ubo.unjitteredViewProj * vec4(inWorldPos, 1.0);
    vec4 prevClip = ubo.prevUnjitteredViewProj * vec4(inWorldPos, 1.0);
    vec2 currUV = (currClip.xy / max(currClip.w, 1e-5)) * 0.5 + 0.5;
    vec2 prevUV = (prevClip.xy / max(prevClip.w, 1e-5)) * 0.5 + 0.5;
    outMotion = currUV - prevUV;
    outReactive = (isRock || isBark) ? 0.05 : 0.25;
}
