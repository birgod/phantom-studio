// Shows a layer of a picture (PhVectorRenderer2d), through a mask.
// PH_VECTOR_BLEND: worked out with what is under it, and written in its place.
#include "blend2d.hlsli"
#include "dither.hlsli"
#include "vector.hlsli"

Texture2D layer : register(t0, space2);
SamplerState layerSampler : register(s0, space2);
Texture2D mask : register(t1, space2);
SamplerState maskSampler : register(s1, space2);
#ifdef PH_VECTOR_BLEND
Texture2D under : register(t2, space2);
SamplerState underSampler : register(s2, space2);
#endif

cbuffer LayerBlock : register(b0, space3)
{
    float4 place;   // the target's origin in the picture; z: opacity, w: how
                    // much of its own colours the tones take the place of
    float4 layerAt; // phVectorTexel
    float4 maskAt;
    float4 underAt;
    int4 how;       // PhVectorCanvas2d::Mask and Blend, z: 1 where all of them
                    // hold linear light, 2 where a signal finer than 8 bits
    float4 dark;    // PhVectorCanvas2d::Tones, straight
    float4 middle;
    float4 bright;
};

float luminance(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

// Of a premultiplied colour.
float4 asSignal(float4 held)
{
    if (how.z != 1)
        return held;
    return float4(heldToSignal(held.rgb / max(held.a, 1e-6), true) * held.a, held.a);
}

float4 asHeld(float4 color)
{
    if (how.z != 1)
        return color;
    return float4(signalToHeld(color.rgb / max(color.a, 1e-6), true) * color.a, color.a);
}

// How light it is, and opaque.
float lightOf(float4 held)
{
    float light = luminance(asSignal(held).rgb);
    return how.z != 1 ? light : min(light, held.a);
}

float4 toned(float4 color)
{
    color = asSignal(color);
    float light = luminance(color.rgb) / max(color.a, 1e-6) * 2.0;
    float4 tone = light < 1.0 ? lerp(dark, middle, light)
                              : lerp(middle, bright, saturate(light - 1.0));
    return asHeld(lerp(color, float4(tone.rgb * tone.a, tone.a) * color.a, place.w));
}

float4 masked(float4 color, float4 by)
{
    float a = color.a, m = by.a;
    switch (how.x)
    {
    case 1: return color * m;
    case 2: return color * (1.0 - m);
    case 3: return color * lightOf(by);
    case 4: return color * (1.0 - lightOf(by));
    case 5: return (a + m * (1.0 - a)).xxxx;
    case 6: return (a * (1.0 - m)).xxxx;
    case 7: return (a * m).xxxx;
    case 8: return (a * (1.0 - m) + m * (1.0 - a)).xxxx;
    case 9: return max(a, m).xxxx;
    case 10: return min(a, m).xxxx;
    default: return color;
    }
}


float4 main(float4 position : SV_Position) : SV_Target
{
    float2 at = place.xy + position.xy;
    float4 color = phVectorTexel(layer, layerSampler, layerAt, at);
    if (place.w > 0.0)
        color = toned(color);
    color *= place.z;
    if (how.x != 0)
        color = masked(color, phVectorTexel(mask, maskSampler, maskAt, at));
#ifdef PH_VECTOR_BLEND
    float4 below = phVectorTexel(under, underSampler, underAt, at);
    float3 s = color.rgb / max(color.a, 1e-6), d = below.rgb / max(below.a, 1e-6);
    float3 both = how.z == 1 ? blendedHeld(how.y, s, d, true)
                             : blended(how.y, saturate(s), saturate(d));
    both *= color.a * below.a;
    color = float4(color.rgb * (1.0 - below.a) + below.rgb * (1.0 - color.a) + both,
                   color.a + below.a * (1.0 - color.a));
#endif
    // Faded, masked or out of focus it has values between the steps of 8 bits.
    return how.z != 0 ? color : phFadedTo8(color, position.xy);
}
