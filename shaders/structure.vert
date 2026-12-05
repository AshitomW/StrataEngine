#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;

layout(location = 3) in vec4 inInstancePos;    // xyz: world pos, w: uniform scale
layout(location = 4) in vec4 inInstanceParams; // x: yaw, y: modelId, z: colorVar, w: categoryId
layout(location = 5) in vec2 inUV;
layout(location = 6) in float inMatId;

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

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec3 outColor;
layout(location = 3) out vec3 outLocalPos;
layout(location = 4) out vec2 outUV;
layout(location = 5) out float outMatId;
layout(location = 6) out float outColorVar;

void main() {
    float scale = inInstancePos.w;
    float rot = inInstanceParams.x;

    float c = cos(rot);
    float s = sin(rot);
    mat2 rotMat = mat2(c, -s, s, c);

    vec3 localPos = inPosition * scale;
    localPos.xz = rotMat * localPos.xz;

    vec3 localNormal = inNormal;
    localNormal.xz = rotMat * localNormal.xz;

    vec3 worldPos = localPos + inInstancePos.xyz;

    outWorldPos = worldPos;
    outNormal = normalize(localNormal);
    outColor = inColor * (1.0 + inInstanceParams.z * 0.14);
    outLocalPos = inPosition;
    outUV = inUV;
    outMatId = inMatId;
    outColorVar = inInstanceParams.z;

    gl_Position = ubo.viewProj * vec4(worldPos, 1.0);
}
