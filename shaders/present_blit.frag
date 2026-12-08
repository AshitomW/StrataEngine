#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D uDisplayTex;

void main() {
    vec3 col = texture(uDisplayTex, inUV).rgb;
    outColor = vec4(max(col, vec3(0.0)), 1.0);
}

