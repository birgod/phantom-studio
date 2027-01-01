// The mesh a water surface is drawn with (PhWaterMesh): a grid that is fine by
// the camera and wider away from it, each corner of it moved by the waves of
// the wind and the ripples.

#include "water.hlsli"

Texture2D ripples : register(t0, space0);
SamplerState ripplesSmp : register(s0, space0);
Texture2D shapeA : register(t1, space0);
SamplerState shapeSmpA : register(s1, space0);
Texture2D shapeB : register(t2, space0);
SamplerState shapeSmpB : register(s2, space0);
Texture2D shapeC : register(t3, space0);
SamplerState shapeSmpC : register(s3, space0);
Texture2D slopeA : register(t4, space0);
SamplerState slopeSmpA : register(s4, space0);
Texture2D slopeB : register(t5, space0);
SamplerState slopeSmpB : register(s5, space0);
Texture2D slopeC : register(t6, space0);
SamplerState slopeSmpC : register(s6, space0);

// PhMesh3d::Vertex.
RWByteAddressBuffer vertices : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    uint2 corners;
    float2 size;
    // Along x and along z: where it is finest, which corner that is (between
    // two, too), how far it is there to the next, and how much further each
    // time.
    float4 along[2];
    float4 tiles;
    uint hasWaves;
    uint hasRipples;
    float2 unused;
};

// Where the corner `i` is, and how far apart they are there.
float2 placeOf(float4 way, float i, float side)
{
    const float steps = abs(i - way.y);
    const float grown = way.w > 1e-5 ? (exp(way.w * steps) - 1.0) / way.w : steps;
    const float at = way.x + (i < way.y ? -1.0 : 1.0) * way.z * grown;
    return float2(clamp(at, -0.5 * side, 0.5 * side), way.z * (1.0 + way.w * grown));
}

void addWaves(Texture2D shape, SamplerState shapeSmp, Texture2D slope, SamplerState slopeSmp,
              float2 at, float side, float apart, inout float3 moved, inout float2 steep)
{
    // Waves shorter than two of the mesh's sides are not for it to have.
    const float level = max(log2(apart * float(PH_WAVE_CELLS) / side), 0.0);
    const float part = saturate(7.0 - level);
    if (part <= 0.0)
        return;
    moved += part * shape.SampleLevel(shapeSmp, at / side, level).xyz;
    steep += part * slope.SampleLevel(slopeSmp, at / side, level).xy;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= corners))
        return;
    const float2 x = placeOf(along[0], float(id.x), size.x);
    const float2 z = placeOf(along[1], float(id.y), size.y);
    const float2 at = float2(x.x, z.x);
    const float apart = max(x.y, z.y);
    float3 moved = 0.0;
    float2 steep = 0.0;
    if (hasWaves != 0) {
        addWaves(shapeA, shapeSmpA, slopeA, slopeSmpA, at, tiles.x, apart, moved, steep);
        addWaves(shapeB, shapeSmpB, slopeB, slopeSmpB, at, tiles.y, apart, moved, steep);
        addWaves(shapeC, shapeSmpC, slopeC, slopeSmpC, at, tiles.z, apart, moved, steep);
    }
    if (hasRipples != 0) {
        float2 pixels;
        ripples.GetDimensions(pixels.x, pixels.y);
        const float level = max(log2(apart * max(pixels.x / size.x, pixels.y / size.y)), 0.0);
        const float4 here = ripples.SampleLevel(ripplesSmp, at / size + 0.5, level);
        moved.y += here.x;
        steep += here.yz;
    }
    // It stays within its sides, as in a pool.
    const float2 there = clamp(at + moved.xz, -0.5 * size, 0.5 * size);
    const uint to = (id.y * corners.x + id.x) * 48;
    vertices.Store3(to, asuint(float3(there.x, moved.y, there.y)));
    vertices.Store3(to + 12, asuint(normalize(float3(-steep.x, 1.0, -steep.y))));
    vertices.Store4(to + 24, asuint((float4)1.0));
    // Where it was before the waves moved it, in metres.
    vertices.Store2(to + 40, asuint(at));
}
