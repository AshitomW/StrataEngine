#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;

layout(location = 3) in vec4 inInstancePos;
layout(location = 4) in vec4 inInstanceParams;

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

layout(push_constant) uniform ShadowPC {
    uvec4 cascadeInfo;
} pc;

void main() {
    float scale = inInstancePos.w;
    float rot = inInstanceParams.x;
    uint objType = uint(inInstanceParams.y);
    float time = ubo.terrainParams.z;

    mat2 rotMat = mat2(
        cos(rot), -sin(rot),
        sin(rot),  cos(rot)
    );

    vec3 localPos = inPosition * scale;
    localPos.xz = rotMat * localPos.xz;

    if (objType != 4u && objType != 5u) {
        float windScale = clamp(ubo.weatherParams2.x * 0.14, 0.35, 3.0);
        float windStrength = ((objType == 3u) ? 0.35 : ((objType == 6u || objType == 9u || objType == 10u) ? 0.22 : 0.15)) * windScale;
        float windSway = sin(time * (2.5 + windScale * 0.8) + inInstancePos.x * 0.35 + inInstancePos.z * 0.25) * windStrength * max(0.0, inPosition.y);
        localPos.x += windSway;
        localPos.z += windSway * 0.5;
    }

    vec3 worldPos = localPos + inInstancePos.xyz;
    uint cascade = min(pc.cascadeInfo.x, 3u);
    gl_Position = ubo.lightSpaceMatrices[cascade] * vec4(worldPos, 1.0);
}
