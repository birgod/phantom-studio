// A surface that is seen through, into a view's masks (phDrawMeshDepth): there
// in as many of the pictures as its opacity says. After surface.vert.hlsl with
// PH_SURFACE_OBJECT.

#include "mark_share.hlsli"

Texture2D alphaMap : register(t0, space2);
SamplerState alphaSampler : register(s0, space2);

cbuffer ShareBlock : register(b0, space3)
{
    float4 uvAxes; // PhUvPlacement's
    float4 share;  // xy: its offset; z: cutoff; w: alpha
    // x: which picture; y: a number of its own; z: the faces that are not
    // drawn, 1 those away and 2 those towards; w: it covers all of a point
    // where it is not cut out.
    uint4 mark;
};

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
#ifdef PH_SURFACE_UV2
    float2 secondTexCoord : TEXCOORD8;
#endif
    nointerpolation float4 modelX : TEXCOORD5;
    nointerpolation float4 modelY : TEXCOORD6;
    nointerpolation float4 modelZ : TEXCOORD7;
    float4 position : SV_Position;
    bool front : SV_IsFrontFace;
};

float4 main(Input input) : SV_Target
{
    if (mark.z != 0 && input.front == (mark.z == 2))
        discard;
#ifdef PH_SURFACE_UV2
    const float2 uv = input.secondTexCoord;
#else
    const float2 uv = input.texCoord;
#endif
    const float2 at = float2(dot(uvAxes.xy, uv), dot(uvAxes.zw, uv)) + share.xy;
    const float alpha =
        alphaMap.Sample(alphaSampler, at).a * share.w * input.vertexColor.a;
    if (alpha < share.z)
        discard;
    // The copies of it are apart, and so are its two sides.
    const uint number =
        pcg(asuint(input.modelX.w) ^
            pcg(asuint(input.modelY.w) ^ pcg(asuint(input.modelZ.w) ^ pcg(mark.y)))) ^
        (input.front ? 1u : 0u);
    if (mark.w == 0 && !phIsMarked(alpha, input.position.xy, number, mark.x))
        discard;
    return (float4)1.0;
}
