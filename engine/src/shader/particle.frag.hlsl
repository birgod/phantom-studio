#ifdef PH_PARTICLE_TEXTURED
Texture2D picture : register(t0, space2);
SamplerState pictureSampler : register(s0, space2);
#endif

cbuffer ParticleBlock : register(b0, space3)
{
    // x: it adds its light rather than covering; y: the picture holds linear
    // light; z: its colour is scaled by its alpha already; w: the target takes
    // a display's signal rather than linear light.
    float4 flags;
};

struct Input
{
    float4 color : TEXCOORD0;
    float2 uv : TEXCOORD1;
};

// Premultiplied, over what is there or added to it.
float4 main(Input input) : SV_Target
{
#ifdef PH_PARTICLE_TEXTURED
    float4 texel = picture.Sample(pictureSampler, input.uv);
    if (flags.z > 0.5 && texel.a > 0.0)
        texel.rgb /= texel.a;
    if (flags.y < 0.5)
        texel.rgb = pow(max(texel.rgb, 0.0), 2.2);
#else
    const float2 from = input.uv * 2.0 - 1.0;
    const float inside = saturate(1.0 - dot(from, from));
    const float4 texel = float4(1.0, 1.0, 1.0, inside * inside);
#endif
    const float alpha = texel.a * input.color.a;
    if (alpha <= 0.0)
        discard;
    float3 color = texel.rgb * input.color.rgb;
    if (flags.w > 0.5) {
        color = pow(max(color, 0.0), 1.0 / 2.2);
        // What covers cannot be brighter than white there; what adds may.
        if (flags.x < 0.5)
            color = min(color, 1.0);
    }
    const float3 light = color * alpha;
    // Light alone over a transparent background would be lost: the tone curve
    // divides by the alpha. It covers as much as it is bright.
    if (flags.x > 0.5)
        return float4(light, saturate(max(light.r, max(light.g, light.b))));
    return float4(light, alpha);
}
