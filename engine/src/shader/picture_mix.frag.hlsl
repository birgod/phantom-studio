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

float3 toSignal(float3 color)
{
    return how.z != 0 ? pow(max(color, 0.0), 1.0 / 2.2) : color;
}

float3 toTarget(float3 signal)
{
    return how.z != 0 ? pow(max(signal, 0.0), 2.2) : signal;
}

float3 straight(float4 color)
{
    return color.a > 0.0 ? color.rgb / min(color.a, 1.0) : color.rgb;
}

float shareLeft(float4 by)
{
    float light = saturate(dot(toSignal(straight(by)), float3(0.2126, 0.7152, 0.0722)))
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

#ifdef PH_PICTURE_BLEND
// Blends are about what the eye sees, so they work on the signal. Light above
// white is beyond most of them: it is kept as it was.
float3 mixed(float3 s, float3 d)
{
    s = toSignal(s);
    d = toSignal(d);
    float3 result;
    switch (how.y)
    {
    case 1:
    case 4:
    case 5:
    case 10:
        result = blended(how.y, s, d);
        break;
    case 2:
        result = s + d - saturate(s) * saturate(d);
        break;
    default:
        result = blended(how.y, saturate(s), saturate(d)) + max(d - 1.0, 0.0);
        break;
    }
    return toTarget(result);
}
#endif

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
    float3 both = mixed(straight(color), straight(below)) * (over * had);
    color = float4(color.rgb * (1.0 - had) + below.rgb * (1.0 - over) + both,
                   over + had * (1.0 - over));
#endif
    return color;
}
