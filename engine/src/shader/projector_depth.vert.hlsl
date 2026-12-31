// A mesh into a depth map: with PH_CUTOUT its texture coordinates too, with
// PH_INSTANCED several copies of it at once, with PH_PLACED all those a compute
// shader placed.

#ifdef PH_PLACED
#include "placements.hlsli"
#endif

cbuffer TransformBlock : register(b0, space1)
{
    // From the mesh, or from the world where there are several.
    float4x4 mvp;
#ifdef PH_INSTANCED
    float4x4 models[32]; // kMostAtOnce of PhMeshDepth.cpp
#endif
};

struct Input
{
    float3 position : TEXCOORD0;
#ifdef PH_CUTOUT
    float2 uv : TEXCOORD1;
#endif
#if defined(PH_PLACED) || defined(PH_INSTANCED)
    uint instanceId : SV_InstanceID;
#endif
};

struct Output
{
    float4 position : SV_Position;
#ifdef PH_CUTOUT
    float2 uv : TEXCOORD0;
#endif
};

Output main(Input input)
{
    Output output;
#ifdef PH_CUTOUT
    output.uv = input.uv;
#endif
    float4 position = float4(input.position, 1.0);
#ifdef PH_PLACED
    const Placement placement = placementOf(input.instanceId);
    if (!placement.shown) {
        output.position = kNowhere;
        return output;
    }
    position = mul(placement.model, position);
#elif defined(PH_INSTANCED)
    position = mul(models[input.instanceId], position);
#endif
    output.position = mul(mvp, position);
    return output;
}
