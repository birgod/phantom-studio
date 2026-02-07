#version 450

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTexCoord;

// SDL3 GPU uses set = 2 for fragment samplers
layout(set = 2, binding = 0) uniform sampler2D colorTexture;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 texColor = texture(colorTexture, fragTexCoord);
    outColor = texColor * fragColor;
}
