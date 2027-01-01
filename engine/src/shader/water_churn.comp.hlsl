// Where a water surface splashes (PhWaterChurn): places all over it, one
// somewhere in each cell of a grid and another each time, as a liquid's
// particles lie in their buffer, and how fast each is whipped up. So what is
// born of a liquid can be of this too (particle_events.comp.hlsl).

#include "particle_hash.hlsli"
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
// The ripples' own, for each of their cells: as they go on, and how fast the
// water is thrown up.
ByteAddressBuffer ripple : register(t7, space0);
ByteAddressBuffer stirs : register(t8, space0);

RWByteAddressBuffer places : register(u0, space1);
RWByteAddressBuffer stirred : register(u1, space1);

cbuffer Params : register(b0, space2)
{
    uint2 count;
    float2 size; // metres along x and z
    float4 tiles;
    uint2 cells; // of the ripples
    uint hasWaves;
    uint hasRipples;
    uint number; // of the look
    float now;   // seconds
    float2 unused;
};

// How fast the crest of a wave that breaks throws it up, in metres a second.
static const float kCrest = 3.0;
// How many cells round what goes in the water is thrown up, and from how deep
// in, in cells, nothing is: it would come out of the thing itself.
static const float kRound = 4.0;
static const float kCovered = 2.0;

void addWaves(Texture2D shape, SamplerState shapeSmp, Texture2D slope, SamplerState slopeSmp,
              float2 at, float side, inout float3 moved, inout float2 steep, inout float foam)
{
    moved += shape.SampleLevel(shapeSmp, at / side, 0.0).xyz;
    const float4 here = slope.SampleLevel(slopeSmp, at / side, 0.0);
    steep += here.xy;
    foam = max(foam, here.w);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= count))
        return;
    const uint i = id.y * count.x + id.x;
    Random random = randomOf(i, number, 9);
    const float2 part = (float2(id.xy) + float2(next(random), next(random))) / float2(count);
    const float2 at = (part - 0.5) * size;
    float3 moved = 0.0;
    float2 steep = 0.0;
    float stir = 0.0;
    float2 away = 0.0;
    if (hasWaves != 0) {
        float foam = 0.0;
        addWaves(shapeA, shapeSmpA, slopeA, slopeSmpA, at, tiles.x, moved, steep, foam);
        addWaves(shapeB, shapeSmpB, slopeB, slopeSmpB, at, tiles.y, moved, steep, foam);
        addWaves(shapeC, shapeSmpC, slopeC, slopeSmpC, at, tiles.z, moved, steep, foam);
        // Foam thins out from the moment it is made.
        stir = kCrest * smoothstep(0.95, 1.0, foam);
    }
    if (hasRipples != 0) {
        const float4 here = ripples.SampleLevel(ripplesSmp, part, 0.0);
        moved.y += here.x;
        steep += here.yz;
        const float2 cell = part * float2(cells);
        const uint2 own = min(uint2(cell), cells - 1);
        const float2 wide = size / float2(cells);
        if (asfloat(ripple.Load((own.y * cells.x + own.x) * 16 + 12)) > kCovered * max(wide.x, wide.y)) {
            stir = 0.0;
        } else {
            for (uint k = 0; k < 5; ++k) {
                const float turn = next(random) * 6.2831853;
                const float2 off = k == 0 ? 0.0
                    : float2(cos(turn), sin(turn)) * (sqrt(next(random)) * kRound);
                const uint2 there = uint2(clamp(cell + off, 0.0, float2(cells) - 1.0));
                const float thrown = asfloat(stirs.Load((there.y * cells.x + there.x) * 4))
                    * (1.0 - 0.5 * length(off) / kRound);
                if (thrown > stir) {
                    stir = thrown;
                    away = -off / kRound;
                }
            }
        }
    }
    const float3 position = float3(at.x + moved.x, moved.y, at.y + moved.z);
    const float3 velocity = normalize(float3(away.x - steep.x, 1.0, away.y - steep.y)) * stir;
    // As long as there is water; each time with another age, which is what the
    // chances of what is born of it go by.
    places.Store4(i * 48, asuint(float4(position, now)));
    places.Store4(i * 48 + 16, asuint(float4(velocity, 1e9)));
    places.Store4(i * 48 + 32, uint4(0, i, 0x3c003c00, 0x3c003c00));
    stirred.Store(i * 4, asuint(stir));
}
