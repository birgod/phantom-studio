#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec2 inTexCoord;

layout(set = 1, binding = 0) uniform TransformBlock {
    mat4 mvp;
};

layout(location = 0) out vec4 fragVertexColor;
layout(location = 1) out vec2 fragTexCoord;

void main() {
    fragVertexColor = inColor;
    fragTexCoord = inTexCoord;
    gl_Position = mvp * vec4(inPosition, 1.0);
}
