// A mesh that moved, for how far each point of it did in the picture
// (PhMeshMotion). With PH_PLACED all the copies of it a compute shader placed,
// with PH_BENT one whose points were elsewhere in it before.

#ifdef PH_PLACED
#include "placements.hlsli"
ByteAddressBuffer placedBefore : register(t1, space0);
#include "poses.hlsli"
ByteAddressBuffer posesBefore : register(t3, space0);
#endif

cbuffer MotionBlock : register(b0, space1)
{
    // From the mesh, or with PH_PLACED from the world.
    float4x4 now;    // to the picture
    float4x4 before; // to the picture, both where they were
    float4 metres;   // to how far along the view it is
    uint4 copies;    // x: how many were before the first one of now, y: of how
                     // many; z, w: how they bend (phPose)
};

struct Input
{
    float3 position : TEXCOORD0;
#ifdef PH_BENT
    float3 before : TEXCOORD1;
#endif
#ifdef PH_PLACED
    uint instanceId : SV_InstanceID;
    uint vertexId : SV_VertexID;
#endif
};

struct Output
{
    float3 isAt : TEXCOORD0; // x, y and w
    float3 wasAt : TEXCOORD1;
    float metres : TEXCOORD2;
    float4 position : SV_Position;
};

Output main(Input input)
{
    float4 at = float4(input.position, 1.0);
    float4 was = at;
#ifdef PH_BENT
    was = float4(input.before, 1.0);
#endif
    Output output;
#ifdef PH_PLACED
    const Placement placement = placementOf(input.instanceId);
    if (!placement.shown)
    {
        output.isAt = output.wasAt = (float3)1.0;
        output.metres = 0.0;
        output.position = kNowhere;
        return output;
    }
    float3 unused = 0.0;
    phPose(poses, copies.zw, input.instanceId, input.vertexId, at.xyz, unused);
    at = mul(placement.model, at);
    // One that was not there, or not shown, comes from nowhere: it is still.
    was = at;
    const uint index = input.instanceId + copies.x;
    if (index < copies.y)
    {
        const float4 x = asfloat(placedBefore.Load4(index * 64));
        const float4 y = asfloat(placedBefore.Load4(index * 64 + 16));
        const float4 z = asfloat(placedBefore.Load4(index * 64 + 32));
        float4 from = float4(input.position, 1.0);
        phPose(posesBefore, copies.zw, index, input.vertexId, from.xyz, unused);
        if (any(x.xyz != 0.0) || any(y.xyz != 0.0) || any(z.xyz != 0.0))
            was = float4(dot(x, from), dot(y, from), dot(z, from), 1.0);
    }
#endif
    output.position = mul(now, at);
    output.isAt = output.position.xyw;
    output.wasAt = mul(before, was).xyw;
    output.metres = dot(metres, at);
    return output;
}
