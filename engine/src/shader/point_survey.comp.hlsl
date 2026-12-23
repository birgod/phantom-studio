// How many points are shown, the sum of where they are, the box they are in and
// the size of the largest
// (PhPointSurvey): a group of 256 to one part of 48 bytes, and so on of the
// parts until there is one.

#include "points.hlsli"

ByteAddressBuffer from : register(t0, space0);
RWByteAddressBuffer parts : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    // x: how many points, or parts.
    uint4 counts;
};

struct Part
{
    float3 sum;
    uint count;
    float3 low;
    float3 high;
    float largest;
};

static const float kFar = 3.4e38;

Part nothing()
{
    Part part;
    part.sum = 0;
    part.count = 0;
    part.low = kFar;
    part.high = -kFar;
    part.largest = 0;
    return part;
}

Part partOf(uint i)
{
#ifdef PH_SURVEY_PARTS
    const uint at = i * 48;
    Part part;
    part.sum = asfloat(from.Load3(at));
    part.count = from.Load(at + 12);
    part.low = asfloat(from.Load3(at + 16));
    part.high = asfloat(from.Load3(at + 32));
    part.largest = asfloat(from.Load(at + 44));
    return part;
#else
    Part part = nothing();
    const float4 positionSize = asfloat(from.Load4(i * 80));
    if (positionSize.w > 0.0) {
        part.sum = part.low = part.high = positionSize.xyz;
        part.count = 1;
        part.largest = positionSize.w;
    }
    return part;
#endif
}

Part together(Part a, Part b)
{
    a.sum += b.sum;
    a.count += b.count;
    a.low = min(a.low, b.low);
    a.high = max(a.high, b.high);
    a.largest = max(a.largest, b.largest);
    return a;
}

groupshared Part shares[64];

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    Part part = nothing();
    for (uint k = 0; k < 4; ++k) {
        const uint i = group.x * 256 + thread * 4 + k;
        if (i < counts.x)
            part = together(part, partOf(i));
    }
    shares[thread] = part;
    GroupMemoryBarrierWithGroupSync();
    if (thread != 0)
        return;
    for (uint other = 1; other < 64; ++other)
        part = together(part, shares[other]);
    const uint at = group.x * 48;
    parts.Store4(at, uint4(asuint(part.sum), part.count));
    parts.Store4(at + 16, uint4(asuint(part.low), 0));
    parts.Store4(at + 32, uint4(asuint(part.high), asuint(part.largest)));
}
