#version 450

layout(set = 3, binding = 0) uniform MaterialBlock {
    vec4 tint;
};

layout(location = 0) out vec4 outColor;

void main() {
    outColor = tint;
    if (outColor.a < 0.001)
        discard;
}
