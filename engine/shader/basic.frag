#version 450

layout(location = 0) in vec4 fragColor;

layout(location = 0) out vec4 outColor;

void main() {
    // Debug: Output solid red to verify geometry is being rasterized
    outColor = vec4(1.0, 0.0, 0.0, 1.0);
}
