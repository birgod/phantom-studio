// Puts a picture of layers over what is under it (PhPictureMix::draw), each of
// its texels where it is. All premultiplied and of the target's size and terms.
// PH_PICTURE_BLEND: worked out with what is under it, and written in its place.
#include "blend2d.hlsli"

Texture2D picture : register(t0, space2);
SamplerState pictureSampler : register(s0, space2);
Texture2D matte : register(t1, space2);
SamplerState matteSampler : register(s1, space2);
#ifdef PH_PICTURE_BLEND
Texture2D under : register(t2, space2);
SamplerState underSampler : register(s2, space2);
#endif

cbuffer MixBlock : register(b0, space3)
{
    int4 how;     // PhPictureMix::Matte, PhVectorCanvas2d::Blend, z: 1 when all
                  // of them hold linear light
    float4 share; // x: opacity
};

float3 straight(float4 color)
{
    return color.a > 0.0 ? color.rgb / min(color.a, 1.0) : color.rgb;
}

float shareLeft(float4 by)
{
    float light = saturate(dot(heldToSignal(straight(by), how.z != 0), float3(0.2126, 0.7152, 0.0722)))
                  * saturate(by.a);
    switch (how.x)
    {
    case 1: return saturate(by.a);
    case 2: return 1.0 - saturate(by.a);
    case 3: return light;
    case 4: return 1.0 - light;
    default: return 1.0;
    }
}

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    int3 at = int3(input.position.xy, 0);
    float4 color = picture.Load(at) * share.x;
    if (how.x != 0)
        color *= shareLeft(matte.Load(at));
#ifdef PH_PICTURE_BLEND
    // What nothing lies on keeps its smooth edges.
    if (color.a <= 0.0 && max(color.r, max(color.g, color.b)) <= 0.0)
        discard;
    float4 below = under.Load(at);
    float over = saturate(color.a), had = saturate(below.a);
    float3 both = blendedHeld(how.y, straight(color), straight(below),
                              how.z != 0) * (over * had);
    color = float4(color.rgb * (1.0 - had) + below.rgb * (1.0 - over) + both,
                   over + had * (1.0 - over));
#endif
    return color;
}
