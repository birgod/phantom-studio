// Puts points in the order point_grid.hlsli says (PhPointGrid), in two passes
// with a sort between them (PhGpuSort). The first gives each its place in the
// table and clears that; with PH_GRID_GATHER, the second puts down the points
// themselves in that order, and where each place's begin and end.
//
// With PH_GRID_OF_PARTICLES they are a particle system's (particles.comp.hlsl).

#include "point_grid.hlsli"
#include "points.hlsli"

ByteAddressBuffer source : register(t0, space0);
#ifdef PH_GRID_GATHER
// Of a place and a number, sorted.
ByteAddressBuffer pairs : register(t1, space0);
RWByteAddressBuffer sorted : register(u0, space1);
#else
RWByteAddressBuffer pairs : register(u0, space1);
#endif
RWByteAddressBuffer places : register(u1, space1);

cbuffer Params : register(b0, space2)
{
    // x: how many points; y: how many places, less one; z: the points are in
    // full (points.hlsli); w: unused.
    uint4 counts;
    // Of particles: x: the slot of the first; y: slots.
    uint4 ring;
    // x: a cube's side.
    float4 size;
};

// What is not there comes last.
static const uint kNowhere = 0xffffffff;

struct Entry
{
    float3 position;
    float3 velocity;
    bool there;
};

Entry entryAt(uint i)
{
    Entry entry;
    entry.velocity = 0;
#if defined(PH_GRID_OF_PARTICLES)
    const uint at = ((ring.x + i) % ring.y) * 48;
    const float4 positionAge = asfloat(source.Load4(at));
    const float4 velocityLife = asfloat(source.Load4(at + 16));
    entry.position = positionAge.xyz;
    entry.velocity = velocityLife.xyz;
    entry.there = positionAge.w < velocityLife.w;
#else
    if (counts.z != 0) {
        const float4 positionSize = asfloat(source.Load4(i * 80));
        entry.position = positionSize.xyz;
        entry.velocity = asfloat(source.Load3(i * 80 + 48));
        entry.there = positionSize.w > 0.0;
    } else {
        entry.position = asfloat(source.Load3(i * 20));
        entry.there = true;
    }
#endif
    entry.there = entry.there && isNumber(entry.position);
    return entry;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
#ifdef PH_GRID_GATHER
    if (i >= counts.x)
        return;
    const uint2 own = pairs.Load2(i * 8);
    if (own.x == kNowhere) {
        sorted.Store(i * 32 + 12, kNobody);
        return;
    }
    const Entry entry = entryAt(own.y);
    sorted.Store4(i * 32, uint4(asuint(entry.position), own.y));
    sorted.Store4(i * 32 + 16, uint4(asuint(entry.velocity), 0));
    if (i == 0 || pairs.Load((i - 1) * 8) != own.x)
        places.Store(own.x * 8, i);
    if (i + 1 == counts.x || pairs.Load((i + 1) * 8) != own.x)
        places.Store(own.x * 8 + 4, i + 1);
#else
    if (i <= counts.y)
        places.Store2(i * 8, uint2(0, 0));
    if (i >= counts.x)
        return;
    const Entry entry = entryAt(i);
    pairs.Store2(i * 8, uint2(entry.there
        ? placeOfCube(cubeOf(entry.position, size.x), counts.y) : kNowhere, i));
#endif
}
