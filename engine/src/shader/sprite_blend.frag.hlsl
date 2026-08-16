#include "edgeblend.hlsli"

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
    int4 flags;    // flags.x: 1 = sample texture, 0 = tint only
    float4 widths; // L, R, T, B blend widths (normalized; 0 = off)
    float4 gammas; // L, R, T, B ramp gammas
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

// The sprite material with an edge ramp. The ramp runs across the shape's own
// UVs, so a warped surface blends along the surface rather than along the
// screen -- which is what a projector's overlap actually follows.
//
// The ramp multiplies colour and leaves alpha alone: overlapping layers are
// drawn additively, so it is the summed light that has to come to one.
float4 main(Input input) : SV_Target
{
    float4 texColor = (flags.x != 0)
        ? colorMap.Sample(colorSmp, input.texCoord)
        : (float4)1.0;
    float4 outColor = texColor * tint;
    if (outColor.a < 0.001) discard;
    outColor.rgb *= phEdgeBlend(input.texCoord, widths, gammas);
    return outColor;
}
