#include "edgeblend.hlsli"

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer BlendBlock : register(b0, space3)
{
    float4 widths; // L, R, T, B blend widths (normalized; 0 = off)
    float4 gammas; // L, R, T, B ramp gammas
};

struct Input
{
    float2 texCoord : TEXCOORD0;
    float2 blendCoord : TEXCOORD1;
};

float4 main(Input input) : SV_Target
{
    float4 texColor = colorMap.Sample(colorSmp, input.texCoord);
    float factor = phEdgeBlend(input.blendCoord, widths, gammas);
    return float4(texColor.rgb * factor, texColor.a);
}
