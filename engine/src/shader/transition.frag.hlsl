// Mix two pictures of the same place: the one going out and the one coming in.
//
// Both were drawn alpha-over onto transparent black, so they are premultiplied
// -- and a premultiplied mix is exact for content with holes in it, where
// fading two layers' opacities against each other lets what is behind show
// through halfway. The pipeline composites the result premultiplied.

#include "colorspace.hlsli"

Texture2D fromMap : register(t0, space2);
SamplerState fromSmp : register(s0, space2);
Texture2D toMap : register(t1, space2);
SamplerState toSmp : register(s1, space2);

cbuffer TransitionBlock : register(b0, space3)
{
    float4 params;     // x: progress 0..1, y: opacity
    // x: 1 when the pictures hold linear light, y: 1 when the target takes it.
    // The two agree whenever the pictures are drawn as their canvas is.
    int4 colorSpaces;
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

// A premultiplied colour in the target's terms, its coverage divided out
// around the conversion.
float4 toTarget(float4 color)
{
    const bool sourceLinear = colorSpaces.x != 0;
    const bool targetLinear = colorSpaces.y != 0;
    if (sourceLinear == targetLinear)
        return color;
    float alpha = saturate(color.a);
    float3 rgb = alpha > 0.0 ? color.rgb / alpha : color.rgb;
    rgb = targetLinear ? pow(max(rgb, 0.0), 2.2)
                       : pow(toneMapToSdr(rgb), 1.0 / 2.2);
    return float4(rgb * alpha, alpha);
}

float4 main(Input input) : SV_Target
{
    float4 from = fromMap.Sample(fromSmp, input.texCoord);
    float4 to = toMap.Sample(toSmp, input.texCoord);
    return toTarget(lerp(from, to, params.x)) * params.y;
}
