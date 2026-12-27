#ifdef PH_PARTICLE_TEXTURED
Texture2D picture : register(t0, space2);
SamplerState pictureSampler : register(s0, space2);
#define SCENE_TEXTURE t1
#define SCENE_SAMPLER s1
#else
#define SCENE_TEXTURE t0
#define SCENE_SAMPLER s0
#endif
#ifdef PH_PARTICLE_SOFT
// Metres along the view to what is behind, 0 for nothing (PhSceneDepth).
Texture2D sceneDepth : register(SCENE_TEXTURE, space2);
SamplerState sceneDepthSampler : register(SCENE_SAMPLER, space2);
#endif

cbuffer ParticleBlock : register(b0, space3)
{
    // x: it adds its light rather than covering; y: the picture holds linear
    // light; z: its colour is scaled by its alpha already; w: the target takes
    // a display's signal rather than linear light.
    float4 flags;
    // x: how much of it is back a metre in front of a surface; of the masks,
    // y: which picture it is; z: which thing.
    float4 softness;
};

#ifdef PH_MARK
#include "mark_share.hlsli"
#endif

struct Input
{
    float4 color : TEXCOORD0;
    float3 at : TEXCOORD1;
    float4 fog : TEXCOORD2;
#ifdef PH_MARK
    nointerpolation uint number : TEXCOORD3;
#endif
#if defined(PH_PARTICLE_SOFT) || defined(PH_MARK)
    float4 position : SV_Position;
#endif
};

// Premultiplied, over what is there or added to it.
float4 main(Input input) : SV_Target
{
#ifdef PH_PARTICLE_TEXTURED
    float4 texel = picture.Sample(pictureSampler, input.at.xy);
    if (flags.z > 0.5 && texel.a > 0.0)
        texel.rgb /= texel.a;
    if (flags.y < 0.5)
        texel.rgb = pow(max(texel.rgb, 0.0), 2.2);
#else
    const float2 from = input.at.xy * 2.0 - 1.0;
    const float inside = saturate(1.0 - dot(from, from));
    const float4 texel = float4(1.0, 1.0, 1.0, inside * inside);
#endif
    float alpha = texel.a * input.color.a;
#ifdef PH_PARTICLE_SOFT
    const float behind = sceneDepth.Load(int3(input.position.xy, 0)).r;
    if (behind > 0.0)
        alpha *= saturate((behind - input.at.z) * softness.x);
#endif
    if (alpha <= 0.0)
        discard;
    // One that adds its light adds none of the fog's: that is there already.
    float3 color = texel.rgb * input.color.rgb * (1.0 - input.fog.a);
    if (flags.x < 0.5)
        color += input.fog.rgb;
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
        alpha = saturate(max(light.r, max(light.g, light.b)));
#ifdef PH_MARK
    if (!phIsMarked(alpha, input.position.xy, input.number ^ pcg((uint)softness.z),
                    (uint)softness.y))
        discard;
    return (float4)1.0;
#else
    return float4(light, alpha);
#endif
}
