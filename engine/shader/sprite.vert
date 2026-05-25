#version 450

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inTexCoord;

layout(set = 1, binding = 0) uniform TransformBlock {
    mat4 mvp;
};

layout(location = 0) out vec2 fragTexCoord;

void main() {
    fragTexCoord = inTexCoord;
    gl_Position = mvp * vec4(inPosition, 0.0, 1.0);
}
