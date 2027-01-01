// A surface as nothing but its shape (PhShadingMode::Solid): one colour, lit by
// two lamps that move with whoever looks. No maps and no list of lights: this is
// the cheapest there is that still shows which way a surface faces.
//
// It stands in for surface.frag.hlsl, behind the same vertex shaders.

#include "facing.hlsli"

// SurfaceSolidBlock
cbuffer SolidBlock : register(b0, space3)
{
    float4 color;    // linear, a=opacity
    float4 ambient;  // w=facing
    float4 lamps[2]; // xyz=the way the light goes, w=intensity
};

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
    bool frontFace : SV_IsFrontFace;
};

float4 main(Input input) : SV_Target
{
    float3 N = normalize(input.worldNormal);
    if (!phIsOutside(input.frontFace, ambient.w))
        N = -N;
    float3 light = ambient.rgb;
    [unroll] for (int i = 0; i < 2; ++i)
    {
        // Squared, for a slope to differ more: there are no colours to go by.
        float toLamp = saturate(dot(N, -lamps[i].xyz));
        light += toLamp * toLamp * lamps[i].w;
    }
    return float4(color.rgb * light, color.a);
}
