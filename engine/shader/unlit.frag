#version 450

layout(location = 0) in vec4 fragVertexColor;
layout(location = 1) in vec2 fragTexCoord;

layout(set = 2, binding = 0) uniform sampler2D colorMap;

layout(set = 3, binding = 0) uniform MaterialBlock {
    vec4 baseColor;
    ivec4 flags;
};

layout(location = 0) out vec4 outColor;

void main() {
    vec4 texColor = flags.x != 0 ? texture(colorMap, fragTexCoord) : vec4(1.0);
    outColor = texColor * baseColor * fragVertexColor;
}
