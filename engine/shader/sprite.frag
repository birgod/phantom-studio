#version 450

layout(location = 0) in vec2 fragTexCoord;

layout(set = 2, binding = 0) uniform sampler2D colorMap;

layout(set = 3, binding = 0) uniform MaterialBlock {
    vec4 tint;
    ivec4 flags; // flags.x: 1 = sample texture, 0 = tint only
};

layout(location = 0) out vec4 outColor;

void main() {
    vec4 texColor = flags.x != 0 ? texture(colorMap, fragTexCoord) : vec4(1.0);
    outColor = texColor * tint;
    if (outColor.a < 0.001) discard;
}
