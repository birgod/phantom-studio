// What splashes off water goes on by where it is (PhParticleFloat), after each
// step of its own: in the air as it would anyway, as spray; on the water along
// with that, as foam; and under it up through it, as bubbles.
//
// The water is a liquid's particles (particle_liquid.comp.hlsl), by the cubes
// they were in before they pushed one another, or with PH_FLOAT_ON_SURFACE a
// water surface's waves and ripples.

#ifdef PH_FLOAT_ON_SURFACE
#include "water.hlsli"
Texture2D ripples : register(t0, space0);
SamplerState ripplesSmp : register(s0, space0);
Texture2D shapeA : register(t1, space0);
SamplerState shapeSmpA : register(s1, space0);
Texture2D shapeB : register(t2, space0);
SamplerState shapeSmpB : register(s2, space0);
Texture2D shapeC : register(t3, space0);
SamplerState shapeSmpC : register(s3, space0);
#else
#define PH_GRID_POINTS t0
#define PH_GRID_PLACES t1
#include "point_grid.hlsli"
ByteAddressBuffer theirs : register(t2, space0);
#endif
#include "particle_hash.hlsli"
RWByteAddressBuffer particles : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    // From the space they move in to the water's, and back.
    float4x4 toWater;
    float4x4 fromWater;
    // x: the slot of the oldest; y: slots; z: how many.
    uint4 range;
    // Of a liquid's, x: the slot of the oldest; y: slots; z: the grid's places,
    // less one.
    uint4 liquid;
    // xyz: their gravity; w: a step in seconds.
    float4 fall;
    // x: a liquid's reach; y: how fast a bubble rises. Or xy: the surface's
    // sides, and z: it has waves; w: it has ripples.
    float4 sizes;
    float4 tiles; // xyz: the sides of the tiles of waves
};

// Of the speed between the two, how much is left after a step.
static const float kTakenAlong = 20.0;
// Of the water's speed, how much each strays from it, and how often a second
// another way. With none all foam ends up in a few places, one on the other.
static const float kStray = 0.5;
static const float kStrays = 4.0;

float3 strayOf(uint number, float age)
{
    Random random = randomOf(number, 0, 10);
    Random now = randomOf(number, (uint)(age * kStrays + next(random)), 11);
    const float z = next(now) * 2.0 - 1.0;
    const float turn = next(now) * 6.2831853;
    return float3(sqrt(1.0 - z * z) * float2(cos(turn), sin(turn)), z);
}

#ifndef PH_FLOAT_ON_SURFACE
// As particle_liquid.comp.hlsl's.
float weightAt(float q)
{
    const float left = saturate(1.0 - q * q);
    return left * left * left;
}

// How much it is held by the water there, 0 to 1, and how it then goes.
float heldAt(float3 at, float3 up, float3 stray, out float3 flow)
{
    const float reach = sizes.x;
    const int3 middle = cubeOf(at, reach);
    float crowd = 0.0;
    float3 outwards = 0;
    flow = 0;
    for (uint which = 0; which < 27; ++which) {
        const Cube cube = cubeRound(middle, which, liquid.z);
        for (uint k = 0; k < cube.count; ++k) {
            Neighbour other;
            uint place;
            if (!neighbourIn(cube, k, reach, other, place) || other.number == kNobody)
                continue;
            const float3 away = (at - other.position) / reach;
            const float weight = weightAt(length(away)) * cube.each;
            if (weight <= 0.0)
                continue;
            const uint slot = (liquid.x + other.number) % liquid.y;
            flow += asfloat(theirs.Load3(slot * 48 + 16)) * weight;
            outwards += away * weight;
            crowd += weight;
        }
    }
    if (crowd <= 0.0)
        return 0.0;
    flow /= crowd;
    flow += (stray - up * dot(stray, up)) * (length(flow) * kStray);
    // How much more of it is below than above: nothing inside, a quarter where
    // it ends. Along walls it ends as well: kept off those, or all of it would be
    // washed into the corners.
    outwards /= crowd;
    const float below = dot(outwards, up);
    flow += up * (sizes.y * clamp((0.25 - below) * 5.0, -1.0, 1.0));
    flow -= (outwards - up * below) * sizes.y * 2.0;
    // 1 inside, a half where the liquid ends.
    const float full = crowd / 5.15625;
    return smoothstep(0.05, 0.2, full);
}
#else
float3 movedAt(float2 at)
{
    return shapeA.SampleLevel(shapeSmpA, at / tiles.x, 0.0).xyz +
           shapeB.SampleLevel(shapeSmpB, at / tiles.y, 0.0).xyz +
           shapeC.SampleLevel(shapeSmpC, at / tiles.z, 0.0).xyz;
}

float heldAt(float3 at, float3 up, float rising, float size, out float3 flow)
{
    flow = 0;
    if (any(abs(at.xz) > 0.5 * sizes.xy))
        return 0.0;
    float level = 0.0;
    float2 from = at.xz;
    if (sizes.z > 0.0) {
        // What is there now came from beside it.
        for (int i = 0; i < 3; ++i)
            from = at.xz - movedAt(from).xz;
        level = movedAt(from).y;
    }
    if (sizes.w > 0.0)
        level += ripples.SampleLevel(ripplesSmp, from / sizes.xy + 0.5, 0.0).x;
    // Most of it is out of the water, or that would hide it.
    const float deep = level + min(0.5 * size, 0.05) - at.y;
    // What is barely off it, and not flying, is on it as it sinks away.
    if (deep < (rising < 0.3 ? -0.04 : 0.0))
        return 0.0;
    flow = up * min(deep * 0.3 / fall.w, 3.0);
    return 1.0;
}
#endif

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= range.z)
        return;
    const uint at = ((range.x + id.x) % range.y) * 48;
    const float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    if (positionAge.w >= velocityLife.w)
        return;
    // Up is against what they fall by, or as the water has it.
    float3 up = -mul((float3x3)toWater, fall.xyz);
    up = dot(up, up) > 0.0 ? normalize(up) : float3(0, 1, 0);
    float3 flow;
    const float3 there = mul(toWater, float4(positionAge.xyz, 1.0)).xyz;
#ifdef PH_FLOAT_ON_SURFACE
    const float held = heldAt(there, up, dot(mul((float3x3)toWater, velocityLife.xyz), up),
                              asfloat(particles.Load(at + 32)), flow);
#else
    const float held = heldAt(there, up, strayOf(particles.Load(at + 36), positionAge.w), flow);
#endif
    if (held <= 0.0)
        return;
    // What is held up does not fall.
    float3 velocity = velocityLife.xyz - fall.xyz * (fall.w * held);
    flow = mul((float3x3)fromWater, flow);
#ifdef PH_FLOAT_ON_SURFACE
    const float3 rise = mul((float3x3)fromWater, up);
    const float3 across = velocity - rise * (dot(velocity, rise) / dot(rise, rise));
    velocity = across * exp(-4.0 * fall.w) + flow;
#else
    velocity = lerp(velocity, flow, held * (1.0 - exp(-kTakenAlong * fall.w)));
#endif
    particles.Store3(at + 16, asuint(velocity));
}
