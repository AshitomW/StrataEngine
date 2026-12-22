#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in float inWaveHeight;
layout(location = 3) in float inFoamFactor;
layout(location = 4) in vec3 inUndisplacedPos;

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

layout(set = 2, binding = 0) uniform sampler2D uWaveDispFoam;
layout(set = 2, binding = 1) uniform sampler2D uRipples;
layout(set = 2, binding = 2) uniform sampler2D uWaveNormalSlope;
layout(set = 2, binding = 3) uniform sampler2D uShadowAtlas;
layout(set = 2, binding = 4) uniform sampler2D uSkyViewLUT;
layout(set = 2, binding = 5) uniform sampler2D uOpaqueColor;
layout(set = 2, binding = 6) uniform sampler2D uOpaqueDepth;
layout(set = 2, binding = 7) uniform sampler2D uRTWaterRefl;

layout(push_constant) uniform WaterPC {
    vec4 waterParams1; // x: waterHeight, y: waveAmplitude, z: waveSpeed, w: time
    vec4 waterParams2; // x: clarity, y: windSpeed, z: choppiness, w: debugMode
    vec4 gridCenter;   // x: centerX, y: centerZ, z: rippleCenterX, w: rippleCenterZ
} pc;

const float PI = 3.14159265359;

vec2 dirToSkyViewUV(vec3 dir) {
    float azimuth = atan(dir.z, dir.x);
    float u = azimuth / (2.0 * PI) + 0.5;
    float lat = asin(clamp(dir.y, -1.0, 1.0));
    float v = 0.5 + 0.5 * sign(lat) * sqrt(abs(lat) / (PI * 0.5));
    return vec2(u, clamp(v, 0.002, 0.998));
}

vec3 reconstructWorldPos(vec2 screenUV, float depth) {
    vec2 ndc = screenUV * 2.0 - 1.0;
    vec4 worldPos = ubo.invViewProj * vec4(ndc, depth, 1.0);
    return worldPos.xyz / max(worldPos.w, 1e-5);
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float sampleWaterCascade(int cascade, vec3 worldPos) {
    vec4 lsPos = ubo.lightSpaceMatrices[cascade] * vec4(worldPos, 1.0);
    vec3 proj = lsPos.xyz / lsPos.w;
    vec2 tileUV = proj.xy * 0.5 + 0.5;
    if (any(lessThan(tileUV, vec2(0.01))) || any(greaterThan(tileUV, vec2(0.99))) || proj.z > 1.0) {
        return 1.0;
    }

    vec2 tileOffset = vec2(float(cascade % 2), float(cascade / 2)) * 0.5;
    vec2 atlasUV = tileOffset + tileUV * 0.5;
    float bias = ubo.shadowParams.y * float(cascade + 1);
    vec2 texel = vec2(1.0 / 4096.0);

    const vec2 poisson[8] = vec2[8](
        vec2(-0.707, -0.707), vec2(0.707, -0.707), vec2(-0.707, 0.707), vec2(0.707, 0.707),
        vec2(-0.95, 0.15),   vec2(0.95, -0.15),  vec2(0.15, 0.95),   vec2(-0.15, -0.95)
    );
    float angle = hash12(floor(worldPos.xz * 8.0)) * 6.2831853;
    float ca = cos(angle), sa = sin(angle);
    mat2 rot = mat2(ca, -sa, sa, ca);
    float spread = 2.6 + float(cascade) * 0.33;

    float shadow = 0.0;
    for (int i = 0; i < 8; ++i) {
        vec2 suv = atlasUV + (rot * poisson[i]) * texel * spread;
        float d = textureLod(uShadowAtlas, suv, 0.0).r;
        shadow += ((proj.z - bias) <= d) ? 1.0 : 0.0;
    }
    return shadow * 0.125;
}

float sampleWaterShadow(vec3 worldPos, float viewDepth) {
    float strength = ubo.shadowParams.x;
    if (strength <= 0.001) return 1.0;

    int cascade = 3;
    float blendFactor = 0.0;
    if (viewDepth < ubo.cascadeSplits.x) {
        cascade = 0;
        blendFactor = smoothstep(ubo.cascadeSplits.x * 0.82, ubo.cascadeSplits.x, viewDepth);
    } else if (viewDepth < ubo.cascadeSplits.y) {
        cascade = 1;
        blendFactor = smoothstep(ubo.cascadeSplits.y * 0.82, ubo.cascadeSplits.y, viewDepth);
    } else if (viewDepth < ubo.cascadeSplits.z) {
        cascade = 2;
        blendFactor = smoothstep(ubo.cascadeSplits.z * 0.82, ubo.cascadeSplits.z, viewDepth);
    }

    float shadow = sampleWaterCascade(cascade, worldPos);
    if (blendFactor > 0.001 && cascade < 3) {
        float nextShadow = sampleWaterCascade(cascade + 1, worldPos);
        shadow = mix(shadow, nextShadow, blendFactor);
    }

    float distFade = 1.0 - smoothstep(ubo.cascadeSplits.w * 0.80, ubo.cascadeSplits.w, viewDepth);
    return mix(1.0, shadow, strength * distFade);
}

vec3 traceSSR(vec3 worldPos, vec3 reflDir, out float hitConfidence) {
    hitConfidence = 0.0;
    if (ubo.tracingParams.x < 0.5 || reflDir.y < -0.35) {
        return vec3(0.0);
    }

    const int MAX_STEPS = 16;
    const int REFINE_STEPS = 3;
    float maxDist = 240.0;

    vec3 rayStart = worldPos + vec3(0.0, 0.06, 0.0);
    float prevT = 0.0;
    float hitT = -1.0;
    vec2 hitUV = vec2(0.0);

    for (int i = 1; i <= MAX_STEPS; ++i) {
        float frac = float(i) / float(MAX_STEPS);
        float t = 1.5 + maxDist * (frac * frac);
        vec3 p = rayStart + reflDir * t;

        vec4 clip = ubo.viewProj * vec4(p, 1.0);
        if (clip.w <= 0.001) break;
        vec3 ndc = clip.xyz / clip.w;
        vec2 uv = ndc.xy * 0.5 + 0.5;
        if (uv.x < 0.002 || uv.x > 0.998 || uv.y < 0.002 || uv.y > 0.998) break;
        if (ndc.z < 0.0 || ndc.z >= 1.0) break;

        float sceneD = textureLod(uOpaqueDepth, uv, 0.0).r;
        if (sceneD < 0.9999) {
            vec3 sceneP = reconstructWorldPos(uv, sceneD);
            float rayCamDist = length(p - ubo.cameraPos.xyz);
            float sceneCamDist = length(sceneP - ubo.cameraPos.xyz);
            float thickness = clamp(4.0 + rayCamDist * 0.035, 3.0, 26.0);
            if (rayCamDist > sceneCamDist + 0.08 && (rayCamDist - sceneCamDist) < thickness) {
                hitT = t;
                hitUV = uv;
                break;
            }
        }
        prevT = t;
    }

    if (hitT < 0.0) {
        return vec3(0.0);
    }

    float lo = prevT;
    float hi = hitT;
    for (int j = 0; j < REFINE_STEPS; ++j) {
        float mid = 0.5 * (lo + hi);
        vec3 p = rayStart + reflDir * mid;
        vec4 clip = ubo.viewProj * vec4(p, 1.0);
        if (clip.w <= 0.001) break;
        vec2 uv = (clip.xy / clip.w) * 0.5 + 0.5;
        if (uv.x < 0.002 || uv.x > 0.998 || uv.y < 0.002 || uv.y > 0.998) break;
        float sceneD = textureLod(uOpaqueDepth, uv, 0.0).r;
        vec3 sceneP = reconstructWorldPos(uv, sceneD);
        float rayCamDist = length(p - ubo.cameraPos.xyz);
        float sceneCamDist = length(sceneP - ubo.cameraPos.xyz);
        if (sceneD < 0.9999 && rayCamDist > sceneCamDist + 0.05) {
            hi = mid;
            hitUV = uv;
        } else {
            lo = mid;
        }
    }

    vec2 edge = smoothstep(vec2(0.0), vec2(0.08), hitUV) * (1.0 - smoothstep(vec2(0.92), vec2(1.0), hitUV));
    float distFade = 1.0 - smoothstep(maxDist * 0.65, maxDist, hi);
    hitConfidence = clamp(edge.x * edge.y * distFade, 0.0, 1.0);
    return textureLod(uOpaqueColor, hitUV, 0.0).rgb;
}

void main() {
    float time = pc.waterParams1.w;
    float waveSpeed = pc.waterParams1.z;
    float clarity = max(pc.waterParams2.x, 0.04);

    vec3 V = normalize(ubo.cameraPos.xyz - inWorldPos);
    vec3 L = normalize(ubo.sunDir.xyz);
    float dist = length(ubo.cameraPos.xyz - inWorldPos);

    // Sample GPU spectral wave normals at 3 scales (swell + chop + capillary)
    vec2 uv1 = inUndisplacedPos.xz / 64.0;
    vec2 uv2 = inUndisplacedPos.xz / 23.0 + vec2(0.37, 0.71);
    vec2 uv3 = inUndisplacedPos.xz / 6.5 + vec2(time * 0.03 * waveSpeed, -time * 0.02 * waveSpeed);

    vec3 n1 = textureLod(uWaveNormalSlope, uv1, 0.0).xyz;
    vec3 n2 = textureLod(uWaveNormalSlope, uv2, 0.0).xyz;
    vec3 n3 = textureLod(uWaveNormalSlope, uv3, 0.0).xyz;

    float nearDetail = 1.0 - smoothstep(40.0, 320.0, dist);
    vec3 N = normalize(n1 * 0.60 + n2 * 0.30 + vec3(n3.x, 1.0, n3.z) * (0.08 * nearDetail));

    // Add interactive ripple normal gradient near camera
    vec2 ripUV = (inUndisplacedPos.xz - pc.gridCenter.zw) / 48.0 + 0.5;
    if (all(greaterThan(ripUV, vec2(0.02))) && all(lessThan(ripUV, vec2(0.98)))) {
        float edgeMask = smoothstep(0.02, 0.15, ripUV.x) * smoothstep(0.98, 0.85, ripUV.x) *
                         smoothstep(0.02, 0.15, ripUV.y) * smoothstep(0.98, 0.85, ripUV.y);
        vec4 rip = textureLod(uRipples, ripUV, 0.0);
        N = normalize(N + vec3(-rip.z * 0.75 * edgeMask, 0.0, -rip.w * 0.75 * edgeMask));
    }

    // Exact seabed depth & refraction via copied opaque depth/color buffers
    vec2 screenUV = gl_FragCoord.xy / vec2(textureSize(uOpaqueColor, 0));
    float sceneDepth = textureLod(uOpaqueDepth, screenUV, 0.0).r;
    vec3 seabedPos = reconstructWorldPos(screenUV, sceneDepth);
    float waterDepth = (sceneDepth >= 0.9999) ? 80.0 : max(inWorldPos.y - seabedPos.y, 0.0);

    // Screen-space refraction offset scaled by depth and surface normal
    vec2 refractOffset = N.xz * clamp(waterDepth * 0.015, 0.0, 0.045);
    vec2 refrUV = clamp(screenUV + refractOffset, vec2(0.002), vec2(0.998));
    float refrDepth = textureLod(uOpaqueDepth, refrUV, 0.0).r;
    vec3 refrSeabedPos = reconstructWorldPos(refrUV, refrDepth);
    float refrWaterDepth = (refrDepth >= 0.9999) ? 80.0 : max(inWorldPos.y - refrSeabedPos.y, 0.0);

    // Reject refraction sample if it hit above-water geometry
    if (refrSeabedPos.y > inWorldPos.y && refrDepth < 0.9999) {
        refrUV = screenUV;
        refrWaterDepth = waterDepth;
        refrSeabedPos = seabedPos;
    }

    vec3 refractedScene = textureLod(uOpaqueColor, refrUV, 0.0).rgb;

    // Fresnel (Schlick)
    vec3 faceN = (dot(N, V) < 0.0) ? -N : N;
    float NdotV = max(dot(faceN, V), 0.001);
    float R0 = 0.0204;
    float fresnel = clamp(R0 + (1.0 - R0) * pow(1.0 - NdotV, 5.0), 0.03, 0.96);

    // Shadows & illumination
    float viewDepth = max(-(ubo.view * vec4(inWorldPos, 1.0)).z, 0.0);
    float shadow = sampleWaterShadow(inWorldPos, viewDepth);

    // Physical Sky-View LUT + Screen-Space Raymarched Reflection + Sun glint
    float sunIntensity = ubo.atmosphereParams.z;
    vec3 R = reflect(-V, faceN);
    vec3 reflDir = normalize(vec3(R.x, max(R.y, 0.01), R.z));
    vec3 skyRefl = textureLod(uSkyViewLUT, dirToSkyViewUV(reflDir), 0.0).rgb;
    vec4 rtRefl = textureLod(uRTWaterRefl, screenUV, 0.0);
    vec3 fallbackRefl = mix(skyRefl, rtRefl.rgb, rtRefl.a);
    float ssrConf = 0.0;
    vec3 ssrCol = traceSSR(inWorldPos, reflDir, ssrConf);
    vec3 envRefl = mix(fallbackRefl, ssrCol, ssrConf);
    float sunReflDot = max(dot(R, L), 0.0);
    float sunGlint = pow(sunReflDot, 380.0) * 8.0 + pow(sunReflDot, 42.0) * 0.55;
    vec3 reflectionColor = envRefl + ubo.sunColor.rgb * sunGlint * sunIntensity * 0.75 * mix(0.15, 1.0, shadow);

    float bodyShadow = mix(0.38, 1.0, shadow);
    vec3 skyAmb = ubo.skyColorZenith.rgb * ubo.skyColorZenith.a * 1.4;
    vec3 groundAmb = ubo.skyColorHorizon.rgb * 0.35 * ubo.skyColorZenith.a;
    vec3 ambient = mix(groundAmb, skyAmb, faceN.y * 0.5 + 0.5) * ubo.atmosphereParams.w;
    float NdotL = max(dot(faceN, L), 0.0);
    vec3 directLight = ubo.sunColor.rgb * sunIntensity * 0.65 * NdotL * bodyShadow;

    // Beer-Lambert spectral absorption through water volume
    vec3 sigma = vec3(0.42, 0.14, 0.06) / clarity;
    vec3 transmittance = exp(-refrWaterDepth * sigma);

    // Projected animated caustics on refracted seabed
    if (refrWaterDepth < 18.0 && refrDepth < 0.9999 && L.y > 0.02) {
        vec2 cUV1 = refrSeabedPos.xz * 0.55 + vec2(time * 0.4, time * 0.25);
        vec2 cUV2 = refrSeabedPos.xz * 0.85 - vec2(time * 0.3, -time * 0.5);
        float c1 = abs(sin(cUV1.x * 3.14 + sin(cUV1.y * 2.5 + time)));
        float c2 = abs(cos(cUV2.x * 2.7 + cos(cUV2.y * 3.2 - time)));
        float caustic = pow(c1 * c2, 1.8) * 1.6;
        float cFade = exp(-refrWaterDepth * 0.14);
        refractedScene += ubo.sunColor.rgb * sunIntensity * caustic * cFade * 0.28 * shadow;
    }

    vec3 scatterTint = vec3(0.015, 0.16, 0.22) * (ambient + directLight * 0.5);
    vec3 waterBodyColor = mix(scatterTint, refractedScene * transmittance, clamp(transmittance.b, 0.0, 1.0));

    // Subsurface scattering through wave crests facing the sun
    float crestMask = smoothstep(0.05, 0.55, inWaveHeight);
    float backLit = pow(max(dot(V, -L + faceN * 0.45), 0.0), 4.0);
    vec3 sssGlow = vec3(0.04, 0.42, 0.38) * ubo.sunColor.rgb * sunIntensity * backLit * crestMask * 0.28 * shadow;
    waterBodyColor += sssGlow;

    // Combine refraction/volume + sky reflection + HDR sun specular
    vec3 H = normalize(L + V);
    float NdotH = max(dot(faceN, H), 0.0);
    float specular = pow(NdotH, 420.0) * 6.0 + pow(NdotH, 52.0) * 0.45;
    vec3 waterColor = mix(waterBodyColor, reflectionColor, fresnel);
    if (L.y > -0.02) {
        waterColor += ubo.sunColor.rgb * specular * sunIntensity * 0.75 * shadow;
    }

    // Shoreline foam & wave-crest whitecaps
    float foamPattern = textureLod(uWaveDispFoam, inUndisplacedPos.xz * 0.18 + vec2(time * 0.04, -time * 0.03), 0.0).w;
    float shoreFoam = smoothstep(0.65, 0.04, refrWaterDepth) * smoothstep(0.20, 0.75, foamPattern + 0.25) * 0.75;
    float crestFoam = smoothstep(0.55, 0.92, inFoamFactor) * smoothstep(0.25, 0.80, foamPattern + 0.15) * 0.65;
    float totalFoam = clamp(shoreFoam + crestFoam, 0.0, 0.85);

    vec3 foamColor = vec3(0.92, 0.96, 1.0) * (ambient + directLight * 0.85);
    waterColor = mix(waterColor, foamColor, totalFoam);

    // Atmospheric distance fog
    float maxDist = max(ubo.biomeParams.w, 150.0);
    float distFactor = clamp(dist / maxDist, 0.0, 1.0);
    float expFog = 1.0 - exp(-pow(distFactor * 1.7, 2.0));
    float edgeFade = smoothstep(0.70, 0.94, distFactor);
    float fogFactor = clamp(max(expFog, edgeFade), 0.0, 1.0);

    vec3 D = -V;
    vec3 fogDir = normalize(vec3(D.x, max(D.y, 0.015), D.z));
    vec3 skyFog = textureLod(uSkyViewLUT, dirToSkyViewUV(fogDir), 0.0).rgb;
    float stormDim = smoothstep(0.60, 0.98, clamp(ubo.weatherParams.x, 0.0, 1.0));
    vec3 stormTint = mix(vec3(0.06, 0.07, 0.09), vec3(0.28, 0.30, 0.34), ubo.sunColor.a);
    vec3 fogColor = mix(skyFog, stormTint, stormDim * 0.65);

    vec3 finalColor = mix(waterColor, fogColor, fogFactor);

    // Soft shoreline alpha fade eliminates hard polygon clipping edge
    float shoreAlpha = smoothstep(0.0, 0.16, waterDepth);
    float alpha = mix(shoreAlpha, 1.0, fogFactor);
    outColor = vec4(max(finalColor, vec3(0.0)), alpha);

    vec4 currClip = ubo.unjitteredViewProj * vec4(inWorldPos, 1.0);
    vec4 prevClip = ubo.prevUnjitteredViewProj * vec4(inWorldPos, 1.0);
    vec2 currUV = (currClip.xy / max(currClip.w, 1e-5)) * 0.5 + 0.5;
    vec2 prevUV = (prevClip.xy / max(prevClip.w, 1e-5)) * 0.5 + 0.5;
    outMotion = currUV - prevUV;
    outReactive = 0.85;
}
