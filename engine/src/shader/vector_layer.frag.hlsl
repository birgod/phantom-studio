// Shows a layer of a picture (PhVectorRenderer2d), through a mask.
// PH_VECTOR_BLEND: worked out with what is under it, and written in its place.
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
    int4 how;       // PhVectorCanvas2d::Mask and Blend
    float4 dark;    // PhVectorCanvas2d::Tones, straight
    float4 middle;
    float4 bright;
};

float luminance(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

float4 toned(float4 color)
{
    float light = luminance(color.rgb) / max(color.a, 1e-6) * 2.0;
    float4 tone = light < 1.0 ? lerp(dark, middle, light)
                              : lerp(middle, bright, saturate(light - 1.0));
    return lerp(color, float4(tone.rgb * tone.a, tone.a) * color.a, place.w);
}

float4 masked(float4 color, float4 by)
{
    float a = color.a, m = by.a;
    switch (how.x)
    {
    case 1: return color * m;
    case 2: return color * (1.0 - m);
    case 3: return color * luminance(by.rgb);
    case 4: return color * (1.0 - luminance(by.rgb));
    case 5: return (a + m * (1.0 - a)).xxxx;
    case 6: return (a * (1.0 - m)).xxxx;
    case 7: return (a * m).xxxx;
    case 8: return (a * (1.0 - m) + m * (1.0 - a)).xxxx;
    case 9: return max(a, m).xxxx;
    case 10: return min(a, m).xxxx;
    default: return color;
    }
}

#ifdef PH_VECTOR_BLEND
// As the W3C's Compositing and Blending defines them; `s` over `d`, straight.
float lightness(float3 c)
{
    return dot(c, float3(0.3, 0.59, 0.11));
}

float3 withLightness(float3 c, float to)
{
    c += to - lightness(c);
    float l = lightness(c), least = min(c.r, min(c.g, c.b)),
          most = max(c.r, max(c.g, c.b));
    if (least < 0.0)
        c = l + (c - l) * l / max(l - least, 1e-6);
    if (most > 1.0)
        c = l + (c - l) * (1.0 - l) / max(most - l, 1e-6);
    return c;
}

float saturationOf(float3 c)
{
    return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
}

float3 withSaturation(float3 c, float to)
{
    float least = min(c.r, min(c.g, c.b)), range = saturationOf(c);
    return range > 0.0 ? (c - least) / range * to : 0.0;
}

float3 hardLight(float3 s, float3 d)
{
    return select(s <= 0.5, 2.0 * s * d, 1.0 - 2.0 * (1.0 - s) * (1.0 - d));
}

float3 softLight(float3 s, float3 d)
{
    float3 to = select(d <= 0.25, ((16.0 * d - 12.0) * d + 4.0) * d, sqrt(d));
    return select(s <= 0.5, d - (1.0 - 2.0 * s) * d * (1.0 - d),
                  d + (2.0 * s - 1.0) * (to - d));
}

float3 blended(float3 s, float3 d)
{
    switch (how.y)
    {
    case 1: return s * d;
    case 2: return s + d - s * d;
    case 3: return hardLight(d, s);
    case 4: return min(s, d);
    case 5: return max(s, d);
    case 6: return select(d <= 0.0, 0.0, min(d / max(1.0 - s, 1e-6), 1.0));
    case 7: return select(d >= 1.0, 1.0, 1.0 - min((1.0 - d) / max(s, 1e-6), 1.0));
    case 8: return hardLight(s, d);
    case 9: return softLight(s, d);
    case 10: return abs(s - d);
    case 11: return s + d - 2.0 * s * d;
    case 12: return withLightness(withSaturation(s, saturationOf(d)), lightness(d));
    case 13: return withLightness(withSaturation(d, saturationOf(s)), lightness(d));
    case 14: return withLightness(s, lightness(d));
    case 15: return withLightness(d, lightness(s));
    case 17: return select(s + d >= 1.0, 1.0, 0.0);
    default: return s;
    }
}
#endif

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
    float3 both = blended(saturate(s), saturate(d)) * (color.a * below.a);
    color = float4(color.rgb * (1.0 - below.a) + below.rgb * (1.0 - color.a) + both,
                   color.a + below.a * (1.0 - color.a));
#endif
    return color;
}
