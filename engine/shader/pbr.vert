#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec2 inTexCoord;

// Vertex uniforms: set=1 in SDL3 GPU SPIR-V convention
layout(set = 1, binding = 0) uniform TransformBlock {
    mat4 mvp;
    mat4 model;
};

layout(location = 0) out vec3 fragWorldPos;
layout(location = 1) out vec3 fragWorldNormal;
layout(location = 2) out vec2 fragTexCoord;
layout(location = 3) out vec4 fragVertexColor;

void main() {
    vec4 worldPos = model * vec4(inPosition, 1.0);
    fragWorldPos = worldPos.xyz;

    mat3 normalMat = transpose(inverse(mat3(model)));
    fragWorldNormal = normalize(normalMat * inNormal);

    fragTexCoord    = inTexCoord;
    fragVertexColor = inColor;

    gl_Position = mvp * vec4(inPosition, 1.0);
}
