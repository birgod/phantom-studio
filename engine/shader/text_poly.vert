#version 450

layout(location = 0) in vec2 inPosition;

layout(set = 1, binding = 0) uniform TransformBlock {
    mat4 mvp;
};

void main() {
    gl_Position = mvp * vec4(inPosition, 0.0, 1.0);
}
