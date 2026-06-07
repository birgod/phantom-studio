#version 450

layout(location = 0) in vec2 fragTexCoord;

layout(set = 2, binding = 0) uniform sampler2D atlas;

layout(set = 3, binding = 0) uniform MaterialBlock {
    vec4 tint;
    ivec4 flags; // flags.x: 0 = raster, 1 = SDF, 2 = MSDF
    vec4 params; // params.x: distance-field range in atlas texels
};

layout(location = 0) out vec4 outColor;

float median(float r, float g, float b) {
    return max(min(r, g), min(max(r, g), b));
}

// Screen-space coverage width for distance-field text (Chlumsky's method).
float screenPxRange() {
    vec2 unitRange = vec2(params.x) / vec2(textureSize(atlas, 0));
    vec2 screenTexSize = vec2(1.0) / fwidth(fragTexCoord);
    return max(0.5 * dot(unitRange, screenTexSize), 1.0);
}

void main() {
    float alpha;
    if (flags.x == 0) {
        // Raster: coverage stored in the alpha channel.
        alpha = texture(atlas, fragTexCoord).a;
    } else {
        vec4 s = texture(atlas, fragTexCoord);
        float sd = (flags.x == 2) ? median(s.r, s.g, s.b) : s.r;
        float px = screenPxRange() * (sd - 0.5);
        alpha = clamp(px + 0.5, 0.0, 1.0);
    }

    outColor = vec4(tint.rgb, tint.a * alpha);
    if (outColor.a < 0.001)
        discard;
}
