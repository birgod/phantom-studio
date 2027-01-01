// The waves a wind makes on wide water (PhWaterWaves): thousands of them at
// once, each going on at its own pace, added up by a Fourier transform
// (Tessendorf, "Simulating Ocean Water", 2001). Three tiles of them, each of
// waves of other lengths, repeat over the water; as no tile's side goes into
// another's, what they come to does not.
//
//   PH_WAVES_GO    where every wave is at a moment
//   PH_WAVES_SUM   one direction of the transform, a line of a tile a group
//   PH_WAVES_SHOW  the tiles as textures

#include "water.hlsli"

// Of each place of each tile four complex numbers, each of which carries two
// real things through the transform:
//   0  how far it is moved along x, and along z
//   1  how high it is, and how the first changes along z
//   2  how steep it is along x, and along z
//   3  how the first changes along x, and the second along z
static const uint kEach = 32;
static const uint kLine = PH_WAVE_CELLS;

uint placeAt(uint tile, uint x, uint z)
{
    return ((tile * kLine + z) * kLine + x) * kEach;
}

#ifdef PH_WAVES_GO

// A wave as it was at the start, and the one that goes the other way,
// conjugate.
ByteAddressBuffer starts : register(t0, space0);
RWByteAddressBuffer sums : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    float3 sides; // of the tiles, in metres
    float now;    // seconds
    float choppy;
    float height; // times what the wind makes
    float depth;  // metres of water
    float loop;   // seconds after which it is as it was; 0 never
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    // From the middle on they are those the other way.
    const int2 which = int2(id.xy) - int(kLine) * int2(id.xy / (kLine / 2));
    const float2 k = which * (6.28318531 / sides[id.z]);
    const float along = length(k);
    const uint at = placeAt(id.z, id.x, id.y);
    // What is still, and the one that has no other way to go.
    if (along < 1e-6 || any(which == -int(kLine / 2))) {
        sums.Store4(at, 0);
        sums.Store4(at + 16, 0);
        return;
    }
    float pace = phWavePace(along, depth);
    if (loop > 0.0)
        pace = max(round(pace * loop / 6.28318531), 1.0) * 6.28318531 / loop;
    const float4 start = asfloat(starts.Load4(((id.z * kLine + id.y) * kLine + id.x) * 16));
    float s, c;
    // Whole turns are of no use, and cost the rest its digits.
    sincos(frac(pace * now / 6.28318531) * 6.28318531, s, c);
    // Those by the wind lag, and those against it are ahead.
    const float2 h = height * (float2(start.x * c + start.y * s, start.y * c - start.x * s) +
                               float2(start.z * c - start.w * s, start.w * c + start.z * s));
    const float2 ih = float2(-h.y, h.x);
    const float2 way = k / along;
    // Water goes towards the crests: those are pointed, and troughs wide.
    const float2 moveX = ih * (way.x * choppy);
    const float2 moveZ = ih * (way.y * choppy);
    const float2 steepX = ih * k.x;
    const float2 steepZ = ih * k.y;
    const float2 moveXx = -h * (way.x * k.x * choppy);
    const float2 moveXz = -h * (way.x * k.y * choppy);
    const float2 moveZz = -h * (way.y * k.y * choppy);
    // a + ib of each two.
    sums.Store4(at, asuint(float4(moveX + float2(-moveZ.y, moveZ.x),
                                  h + float2(-moveXz.y, moveXz.x))));
    sums.Store4(at + 16, asuint(float4(steepX + float2(-steepZ.y, steepZ.x),
                                       moveXx + float2(-moveZz.y, moveZz.x))));
}

#elif defined(PH_WAVES_SUM)

RWByteAddressBuffer sums : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    uint isAcross; // along z, rather than x
    uint3 unused;
};

groupshared float4 first[PH_WAVE_CELLS];
groupshared float4 second[PH_WAVE_CELLS];

uint lineAt(uint3 group, uint i)
{
    return isAcross != 0 ? placeAt(group.y, group.x, i) : placeAt(group.y, i, group.x);
}

// Two complex numbers each times one.
float4 turned(float4 pair, float2 by)
{
    return float4(pair.x * by.x - pair.y * by.y, pair.x * by.y + pair.y * by.x,
                  pair.z * by.x - pair.w * by.y, pair.z * by.y + pair.w * by.x);
}

float4 quarter(float4 pair)
{
    return float4(-pair.y, pair.x, -pair.w, pair.z);
}

// Its digits by four the other way round.
uint mirrored(uint i)
{
    return ((i & 3) << 6) | ((i & 12) << 2) | ((i >> 2) & 12) | ((i >> 6) & 3);
}

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    uint i;
    for (i = 0; i < 4; ++i) {
        const uint to = thread.x * 4 + i;
        const uint at = lineAt(group, mirrored(to));
        first[to] = asfloat(sums.Load4(at));
        second[to] = asfloat(sums.Load4(at + 16));
    }
    // By fours, 256 being four of them.
    for (uint apart = 1; apart < kLine; apart *= 4) {
        GroupMemoryBarrierWithGroupSync();
        const uint part = thread.x % apart;
        const uint begin = (thread.x / apart) * apart * 4 + part;
        float4 a[4], b[4];
        for (i = 0; i < 4; ++i) {
            float2 by;
            sincos(6.28318531 * float(i * part) / float(apart * 4), by.y, by.x);
            a[i] = turned(first[begin + i * apart], by);
            b[i] = turned(second[begin + i * apart], by);
        }
        const float4 a02 = a[0] + a[2], a0m2 = a[0] - a[2];
        const float4 a13 = a[1] + a[3], a1m3 = quarter(a[1] - a[3]);
        first[begin] = a02 + a13;
        first[begin + apart] = a0m2 + a1m3;
        first[begin + 2 * apart] = a02 - a13;
        first[begin + 3 * apart] = a0m2 - a1m3;
        const float4 b02 = b[0] + b[2], b0m2 = b[0] - b[2];
        const float4 b13 = b[1] + b[3], b1m3 = quarter(b[1] - b[3]);
        second[begin] = b02 + b13;
        second[begin + apart] = b0m2 + b1m3;
        second[begin + 2 * apart] = b02 - b13;
        second[begin + 3 * apart] = b0m2 - b1m3;
    }
    GroupMemoryBarrierWithGroupSync();
    for (i = 0; i < 4; ++i) {
        const uint from = thread.x * 4 + i;
        const uint at = lineAt(group, from);
        sums.Store4(at, asuint(first[from]));
        sums.Store4(at + 16, asuint(second[from]));
    }
}

#elif defined(PH_WAVES_SHOW)

ByteAddressBuffer sums : register(t0, space0);
// How far it is moved: along x, up and along z.
[[vk::image_format("rgba16f")]] RWTexture2D<float4> shape : register(u0, space1);
// How steep it is along x and z, the square of that, and the foam. Averaged the
// third says how uneven what is too small to be seen is.
[[vk::image_format("rgba16f")]] RWTexture2D<float4> slope : register(u1, space1);
// The foam as it was, a float each.
RWByteAddressBuffer foams : register(u2, space1);

cbuffer Params : register(b0, space2)
{
    uint tile;
    float crest;    // where the water is folded together to this, it breaks
    float foamKept; // of what there was
    float breaks;   // how soon past that it is all foam
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint at = placeAt(tile, id.x, id.y);
    const float4 a = asfloat(sums.Load4(at)), b = asfloat(sums.Load4(at + 16));
    // What a crest is drawn together by makes it steeper. Never turned over.
    const float2 steep = b.xy / max(1.0 + b.zw, 0.25);
    const float folded = (1.0 + b.z) * (1.0 + b.w) - a.w * a.w;
    const uint foamAt = ((tile * kLine + id.y) * kLine + id.x) * 4;
    // The first time there is no telling what was there.
    const float left = foamKept > 0.0 ? asfloat(foams.Load(foamAt)) * foamKept : 0.0;
    const float foam = max(left, saturate((crest - folded) * breaks));
    foams.Store(foamAt, asuint(foam));
    shape[id.xy] = float4(a.x, a.z, a.y, 0.0);
    slope[id.xy] = float4(steep, dot(steep, steep), foam);
}

#endif
