#version 450

layout(location = 0) in vec2 fragTexCoord;

layout(set = 2, binding = 0) uniform sampler2D atlas;

layout(set = 3, binding = 0) uniform MaterialBlock {
    vec4 tint;
};

layout(location = 0) out vec4 outColor;

void main() {
    // Raster glyph: coverage stored in the atlas alpha channel.
    float alpha = texture(atlas, fragTexCoord).a;
    outColor = vec4(tint.rgb, tint.a * alpha);
    if (outColor.a < 0.001)
        discard;
}
