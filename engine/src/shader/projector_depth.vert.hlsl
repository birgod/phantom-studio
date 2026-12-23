// A mesh into a depth map: with PH_CUTOUT its texture coordinates too, with
// PH_PLACED all the copies of it a compute shader placed.

#ifdef PH_PLACED
#include "placements.hlsli"
#endif

cbuffer TransformBlock : register(b0, space1)
{
    // From the mesh, or with PH_PLACED from the world.
    float4x4 mvp;
};

struct Input
{
    float3 position : TEXCOORD0;
#ifdef PH_CUTOUT
    float2 uv : TEXCOORD1;
#endif
#ifdef PH_PLACED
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
#endif
    output.position = mul(mvp, position);
    return output;
}
