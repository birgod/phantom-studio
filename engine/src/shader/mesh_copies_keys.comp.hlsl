// What puts copies of a mesh (PhMeshCopies) in order from the back
// (PhGpuSort), a pair for each: how near it is, and which it is.

#include "placements.hlsli"
#include "sight_order.hlsli"

RWByteAddressBuffer pairs : register(u0, space1);

cbuffer KeysBlock : register(b0, space2)
{
    // PhSight.
    float4 eye;
    // x: how many.
    uint4 range;
};

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= range.x)
        return;
    const Placement placement = placementOf(i);
    const float3 world = float3(placement.model[0].w, placement.model[1].w,
                                placement.model[2].w);
    // Those not shown after all that are.
    pairs.Store2(i * 8, uint2(placement.shown ? orderFromBack(eye, world) : 0xffffffff, i));
}
