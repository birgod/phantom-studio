#version 450

// SDL3 GPU: vertex uniforms at set=1
layout(set = 1, binding = 0) uniform VertGridBlock {
    mat4 invVP;
};

layout(location = 0) out vec3 nearWorld;
layout(location = 1) out vec3 farWorld;

void main() {
    // Full-screen quad using vertex index — no vertex buffer needed
    const vec2 ndc[6] = vec2[](
        vec2(-1.0, -1.0), vec2( 1.0, -1.0), vec2( 1.0,  1.0),
        vec2(-1.0, -1.0), vec2( 1.0,  1.0), vec2(-1.0,  1.0)
    );
    vec2 pos = ndc[gl_VertexIndex];

    // Unproject NDC corners to world space at near (z=0) and far (z=1)
    vec4 n = invVP * vec4(pos, 0.0, 1.0);
    vec4 f = invVP * vec4(pos, 1.0, 1.0);
    nearWorld = n.xyz / n.w;
    farWorld  = f.xyz / f.w;

    gl_Position = vec4(pos, 0.0, 1.0);
}
