#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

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
    vec4 postParams;       // x: exposure, y: bloomIntensity, z: bloomThreshold, w: toneMapper
    vec4 atmosphereParams;
    mat4 lightSpaceMatrices[4];
    vec4 cascadeSplits;
    vec4 shadowParams;     // x: shadowStrength, y: shadowBias, z: gtaoStrength, w: enablePBRTextures
    vec4 weatherParams;
    vec4 weatherParams2;
    vec4 tracingParams;
    vec4 materialParams;
    mat4 prevViewProj;
    mat4 unjitteredViewProj;
    mat4 prevUnjitteredViewProj;
    vec4 jitterParams;
} ubo;

layout(set = 2, binding = 0) uniform sampler2D uHdrColor;
layout(set = 2, binding = 1) uniform sampler2D uBloomTex;
layout(set = 2, binding = 2) uniform sampler2D uAoTex;
layout(set = 2, binding = 3) uniform sampler2D uSceneDepth;
layout(set = 2, binding = 4) uniform sampler2D uGodRaysTex;
layout(set = 2, binding = 5) uniform sampler2D uRTShadowTex;
layout(set = 2, binding = 6) uniform sampler2D uRTGITex;

vec3 agxDefaultContrastApprox(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}

vec3 agx_tonemap(vec3 val) {
    const mat3 agxMat = mat3(
        0.842479062253094, 0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772, 0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104
    );
    const mat3 agxMatInv = mat3(
        1.19687900512017, -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433, 1.15107367264116
    );
    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    val = agxMat * max(val, vec3(1e-6));
    val = clamp(log2(val), minEv, maxEv);
    val = (val - minEv) / (maxEv - minEv);
    val = agxDefaultContrastApprox(val);
    val = agxMatInv * val;
    val = clamp(val, 0.0, 1.0);
    // AgX output is sRGB-encoded; convert back to linear for hardware sRGB swapchain
    return pow(val, vec3(2.2));
}

vec3 aces_film(vec3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 reinhard_extended(vec3 x, float whitePt) {
    vec3 num = x * (1.0 + x / (whitePt * whitePt));
    return clamp(num / (1.0 + x), 0.0, 1.0);
}

void main() {
    bool underwater = (ubo.cameraPos.y < ubo.terrainParams.x);
    vec2 sampleUV = inUV;
    if (underwater) {
        float t = ubo.terrainParams.z;
        sampleUV += vec2(sin(inUV.y * 18.0 + t * 2.8), cos(inUV.x * 16.0 + t * 2.3)) * 0.0035;
        sampleUV = clamp(sampleUV, vec2(0.002), vec2(0.998));
    }

    vec3 hdr = textureLod(uHdrColor, sampleUV, 0.0).rgb;
    vec3 bloom = textureLod(uBloomTex, sampleUV, 0.0).rgb;
    float depth = textureLod(uSceneDepth, sampleUV, 0.0).r;
    float ao = (depth < 0.9999) ? mix(1.0, textureLod(uAoTex, sampleUV, 0.0).r, clamp(ubo.shadowParams.z, 0.0, 1.0)) : 1.0;
    vec3 godRays = textureLod(uGodRaysTex, sampleUV, 0.0).rgb * max(ubo.tracingParams.y, 0.0);
    float rtShadow = textureLod(uRTShadowTex, sampleUV, 0.0).r;
    vec3 rtGI = textureLod(uRTGITex, sampleUV, 0.0).rgb;

    if (depth < 0.9999 && !underwater) {
        vec2 ndcS = sampleUV * 2.0 - 1.0;
        vec4 vpS = ubo.invProj * vec4(ndcS, depth, 1.0);
        float vDist = length(vpS.xyz / max(vpS.w, 1e-5));

        float maxDist = max(ubo.biomeParams.w, 150.0);
        float fogMult = max(ubo.weatherParams2.y, 0.5);
        float distFactor = clamp((vDist / maxDist) * fogMult, 0.0, 1.0);
        float expFog = 1.0 - exp(-pow(distFactor * 1.7, 2.0));
        float edgeFade = smoothstep(0.70, 0.94, clamp(vDist / maxDist, 0.0, 1.0));
        float distFog = clamp(max(expFog, edgeFade), 0.0, 1.0);
        float fogVis = pow(1.0 - distFog, 1.5);
        float rtRangeFade = 1.0 - smoothstep(maxDist * 0.55, maxDist * 0.82, vDist);

        float csmBlend = (ubo.shadowParams.x <= 0.001)
            ? 1.0
            : smoothstep(ubo.cascadeSplits.y, ubo.cascadeSplits.z, vDist);
        hdr *= mix(1.0, mix(0.58, 1.0, rtShadow), csmBlend * fogVis * rtRangeFade);
        hdr += rtGI * fogVis;
    }

    hdr = hdr * ao + godRays;

    if (underwater) {
        vec2 ndc = sampleUV * 2.0 - 1.0;
        vec4 viewPos = ubo.invProj * vec4(ndc, depth, 1.0);
        float viewDist = (depth >= 0.9999) ? 160.0 : length(viewPos.xyz / max(viewPos.w, 1e-5));
        vec3 uwSigma = vec3(0.18, 0.055, 0.028);
        vec3 uwTrans = exp(-viewDist * uwSigma);
        vec3 uwScatter = vec3(0.015, 0.12, 0.18) * max(ubo.sunColor.a, 0.25);
        hdr = mix(uwScatter, hdr * uwTrans, uwTrans.b);
    }

    float exposure = max(ubo.postParams.x, 0.05);
    float bloomIntensity = max(ubo.postParams.y, 0.0);
    int toneMapper = int(ubo.postParams.w + 0.5);

    vec3 color = (hdr + bloom * bloomIntensity) * exposure;

    // Optional 5-tap Contrast-Adaptive Sharpening (CAS)
    if (ubo.tracingParams.w > 0.5 && depth < 0.9999 && !underwater) {
        vec2 texel = 1.0 / vec2(textureSize(uHdrColor, 0));
        vec3 n = textureLod(uHdrColor, sampleUV + vec2(0.0, texel.y), 0.0).rgb * exposure;
        vec3 s = textureLod(uHdrColor, sampleUV - vec2(0.0, texel.y), 0.0).rgb * exposure;
        vec3 e = textureLod(uHdrColor, sampleUV + vec2(texel.x, 0.0), 0.0).rgb * exposure;
        vec3 w = textureLod(uHdrColor, sampleUV - vec2(texel.x, 0.0), 0.0).rgb * exposure;
        const vec3 lumW = vec3(0.299, 0.587, 0.114);
        float lC = dot(color, lumW);
        float lMin = min(lC, min(min(dot(n, lumW), dot(s, lumW)), min(dot(e, lumW), dot(w, lumW))));
        float lMax = max(lC, max(max(dot(n, lumW), dot(s, lumW)), max(dot(e, lumW), dot(w, lumW))));
        float amp = clamp(min(lMin, 2.0 - lMax) / max(lMax, 1e-4), 0.0, 1.0);
        float sharpW = -0.18 * sqrt(amp);
        vec3 casColor = (color + (n + s + e + w) * sharpW) / max(1.0 + 4.0 * sharpW, 1e-4);
        color = clamp(casColor, min(color, min(min(n, s), min(e, w))), max(color, max(max(n, s), max(e, w))));
    }

    // Subtle edge vignette
    vec2 centered = inUV * 2.0 - 1.0;
    float vignette = 1.0 - dot(centered, centered) * 0.08;
    color *= clamp(vignette, 0.75, 1.0);

    vec3 mapped;
    if (toneMapper == 0) {
        mapped = agx_tonemap(color);
    } else if (toneMapper == 1) {
        mapped = aces_film(color);
    } else {
        mapped = reinhard_extended(color, 4.0);
    }

    // Swapchain is BGRA8_SRGB so linear output is hardware sRGB encoded
    outColor = vec4(mapped, 1.0);
}
