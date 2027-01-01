// The ripples of a water surface (PhWaterRipples): how high it stands in each
// cell of a grid and how fast it rises, by the wave equation. What goes into
// the water takes room there, which the water makes way for, and leaves a
// hollow where it was.
//
//   PH_RIPPLES_CLEAR   nothing has been met
//   PH_RIPPLES_POINTS  how much room points take up in each cell
//   PH_RIPPLES_PRESS   and colliders
//   PH_RIPPLES_BLUR    both, with the corners off
//   PH_RIPPLES_STEP    a sixtieth of a second or less
//   PH_RIPPLES_SHOW    the grid as a texture

#include "water.hlsli"

cbuffer Params : register(b0, space2)
{
    uint2 cells;
    float2 size; // metres along x and z
    float2 cell; // of one of them
    float reach; // of a point, or how deep what is in it counts for
    uint count;  // points or colliders
    // From the points' own space to the water's.
    float4x4 toWater;
    uint layout; // the points are in full
    uint stride; // points from one to the next
    float passed; // seconds since they were last looked at
    uint hasWaves;
    float4 tiles; // xyz: the sides of the tiles of waves
};

float2 middleOf(uint2 id)
{
    return (float2(id) + 0.5) * cell - 0.5 * size;
}

#ifdef PH_RIPPLES_CLEAR

RWByteAddressBuffer marks : register(u0, space1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x < count) // in sixteen bytes
        marks.Store4(id.x * 16, 0);
}

#endif

#if defined(PH_RIPPLES_POINTS) || defined(PH_RIPPLES_PRESS)

Texture2D shapeA : register(t0, space0);
SamplerState shapeSmpA : register(s0, space0);
Texture2D shapeB : register(t1, space0);
SamplerState shapeSmpB : register(s1, space0);
Texture2D shapeC : register(t2, space0);
SamplerState shapeSmpC : register(s2, space0);

// How high the wind's waves stand there.
float levelAt(float2 at)
{
    if (hasWaves == 0)
        return 0.0;
    return shapeA.SampleLevel(shapeSmpA, at / tiles.x, 0.0).y +
           shapeB.SampleLevel(shapeSmpB, at / tiles.y, 0.0).y +
           shapeC.SampleLevel(shapeSmpC, at / tiles.z, 0.0).y;
}

#endif

#ifdef PH_RIPPLES_POINTS

#include "points.hlsli"

ByteAddressBuffer sourcePoints : register(t3, space0);
// How much of a cell's depth is taken up, in parts of a metre.
RWByteAddressBuffer marks : register(u0, space1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= count)
        return;
    float3 position, velocity = 0.0;
    if (layout != 0) {
        const Point on = loadPoint(sourcePoints, i * stride);
        if (!(on.size > 0.0))
            return;
        position = on.position;
        velocity = mul((float3x3)toWater, on.velocity);
    } else {
        position = asfloat(sourcePoints.Load3(i * stride * 20));
    }
    const float3 at = mul(toWater, float4(position, 1.0)).xyz;
    if (!all(abs(at) < 1e6) || any(abs(at.xz) > 0.5 * size + reach))
        return;
    // Of what is so fast that it is above and then below, the way between.
    const float level = levelAt(at.xz);
    const float before = at.y - velocity.y * passed;
    float y = at.y - level;
    if ((before - level) * y < 0.0 && all(abs(velocity) < 1e3))
        y = 0.0;
    if (abs(y) >= reach)
        return;
    // At least the cell it is in, and no more than a few.
    const float wide = min(reach, 4.0 * max(cell.x, cell.y));
    const float2 corner = (at.xz + 0.5 * size) / cell;
    const int2 firstCell = max(int2(floor(corner - wide / cell)), 0);
    const int2 lastCell = min(int2(floor(corner + wide / cell)), int2(cells) - 1);
    const int2 own = int2(floor(corner));
    for (int z = firstCell.y; z <= lastCell.y; ++z)
        for (int x = firstCell.x; x <= lastCell.x; ++x) {
            const float2 off = middleOf(uint2(x, z)) - at.xz;
            const float across = all(int2(x, z) == own) ? 0.0 : dot(off, off) / (wide * wide);
            // What of the ball is over that cell and in the water.
            const float half = reach * sqrt(max(1.0 - across, 0.0));
            const float deep = clamp(half - y, 0.0, 2.0 * half);
            if (deep > 0.0) {
                uint unused;
                marks.InterlockedMax((uint(z) * cells.x + uint(x)) * 4,
                                     uint(min(deep, 64.0) * 65536.0), unused);
            }
        }
}

#endif

#ifdef PH_RIPPLES_PRESS

ByteAddressBuffer colliders : register(t3, space0);
ByteAddressBuffer fields : register(t4, space0);
ByteAddressBuffer marks : register(t5, space0);
#include "particle_collide.hlsli"
RWByteAddressBuffer pressed : register(u0, space1);

// Two for each collider: the box it is in, in the water's space.
cbuffer Boxes : register(b1, space2)
{
    float4 boxes[64];
};

static const int kLayers = 12;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= cells))
        return;
    const uint i = id.y * cells.x + id.x;
    const float2 at = middleOf(id.xy);
    const float level = levelAt(at);
    float taken = 0.0;
    for (uint each = 0; each < count; ++each) {
        const float3 low = boxes[each * 2].xyz, high = boxes[each * 2 + 1].xyz;
        const float top = min(high.y, level);
        if (any(at < low.xz) || any(at > high.xz) || top <= low.y)
            continue;
        const float4 shape = asfloat(colliders.Load4(each * 208 + 192));
        const float3x4 toShape = rowsAt(each * 208 + 48);
        // In layers of what of it is below the water, each in as far as its
        // middle is: as it goes down that grows without a jump. The deeper one
        // is the less the surface knows of it.
        const float bottom = max(low.y, top - 5.0 * reach);
        const float thick = (top - bottom) / kLayers;
        float inside = 0.0;
        for (int layer = 0; layer < kLayers; ++layer) {
            const float3 there = float3(at.x, bottom + (layer + 0.5) * thick, at.y);
            float least;
            const float away = outOf((uint)shape.w, shape.xyz,
                                     mul(toShape, float4(there, 1.0)), least).w;
            inside += saturate(0.5 - away / max(thick, 1e-4)) * exp((there.y - level) / reach);
        }
        taken = max(taken, inside * thick);
    }
    taken = max(taken, marks.Load(i * 4) / 65536.0);
    pressed.Store(i * 4, asuint(min(taken, reach)));
}

#endif

#ifdef PH_RIPPLES_BLUR

ByteAddressBuffer pressed : register(t0, space0);
RWByteAddressBuffer goal : register(u0, space1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= cells))
        return;
    float sum = 0.0;
    for (int z = -1; z <= 1; ++z)
        for (int x = -1; x <= 1; ++x) {
            const int2 at = clamp(int2(id.xy) + int2(x, z), 0, int2(cells) - 1);
            sum += asfloat(pressed.Load((at.y * cells.x + at.x) * 4)) * float((2 - abs(x)) * (2 - abs(z)));
        }
    goal.Store((id.y * cells.x + id.x) * 4, asuint(sum / 16.0));
}

#endif

#ifdef PH_RIPPLES_STEP

#include "particle_hash.hlsli"

// How high, how fast it rises, the foam, and how much room was taken.
ByteAddressBuffer before : register(t0, space0);
ByteAddressBuffer goal : register(t1, space0);
RWByteAddressBuffer after : register(u0, space1);
// How fast the water is thrown up, in metres a second, for what is born of it
// (water_churn.comp.hlsl): that of a moment ago is not forgotten at once.
RWByteAddressBuffer stirs : register(u1, space1);

cbuffer Step : register(b1, space2)
{
    float seconds;
    float2 pull;     // how much of the difference to a neighbour, a second
    float speedKept; // of how fast it rises
    float heightKept;
    float foamKept;
    float part;  // of the way to `goal`
    float press; // how much of the room is made way for at once
    uint isClosed;
    uint number; // of the step
    uint dropCount;
    float dropDepth;  // rain's
    float dropReach;
    float dropChance; // of one in a cell
    float2 margin;    // cells of an open edge
    // Where along x and z, how wide and how deep.
    float4 drops[32];
};

// A hollow and the ring round it, as much water as is gone from the one being
// in the other.
float dented(float2 off, float wide)
{
    const float r = dot(off, off) / (wide * wide);
    return r < 9.0 ? (1.0 - r) * exp(-r) : 0.0;
}

float goalAt(int2 at)
{
    at = clamp(at, 0, int2(cells) - 1);
    return asfloat(goal.Load((at.y * cells.x + at.x) * 4));
}

float openness(float taken)
{
    return 1.0 - 0.8 * saturate(taken / reach * 1.4 - 0.4);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= cells))
        return;
    const uint i = id.y * cells.x + id.x;
    const float4 was = asfloat(before.Load4(i * 16));
    const float open = openness(was.w);
    float2 pulled = 0.0;
    float2 mean = 0.0;
    const int2 ways[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
    for (int w = 0; w < 4; ++w) {
        const int2 at = int2(id.xy) + ways[w];
        // Past the edge it stands as here: a wall.
        float4 beside = was;
        if (all(at >= 0) && all(at < int2(cells)))
            beside = asfloat(before.Load4((at.y * cells.x + at.x) * 16));
        // The same seen from either side, for no water to be lost.
        const float through = min(open, openness(beside.w));
        pulled[w / 2] += through * (beside.x - was.x);
        mean += beside.xy;
    }
    mean *= 0.25;
    float height = was.x, speed = was.y;
    speed += dot(pulled, pull) * seconds;
    // What only one cell does is no wave.
    speed += 0.03 * (mean.y - speed);
    speed *= speedKept;
    if (isClosed == 0) {
        const float2 edge = min(float2(id.xy) + 0.5, float2(cells) - float2(id.xy) - 0.5);
        const float2 into = saturate(1.0 - edge / margin);
        const float lost = max(into.x, into.y);
        speed *= 1.0 - 0.3 * lost * lost;
        height *= 1.0 - 0.1 * lost * lost;
    }
    height = (height + speed * seconds) * heightKept;

    const float taken = lerp(was.w, asfloat(goal.Load(i * 4)), part);
    height += press * (taken - was.w);
    // What is dipped in slowly makes none.
    const float stirred = abs(taken - was.w) / (seconds * 1.5);
    float foam = was.z * foamKept + (press > 0.0 ? 0.35 * smoothstep(0.3, 2.0, stirred) : 0.0);

    // As fast as the side it turns to the water comes at it: what wades has steep
    // ones. The sheet it throws up is faster than it is. What is small moves
    // little.
    const float2 steep = float2(goalAt(int2(id.xy) + int2(1, 0)) - goalAt(int2(id.xy) - int2(1, 0)),
                                goalAt(int2(id.xy) + int2(0, 1)) - goalAt(int2(id.xy) - int2(0, 1))) / (2.0 * cell);
    float thrown = press > 0.0 ? 1.5 * abs(taken - was.w) / (seconds * sqrt(1.0 + dot(steep, steep)))
                                     * saturate(max(taken, was.w) * 20.0) : 0.0;

    const float2 at = middleOf(id.xy);
    for (uint drop = 0; drop < dropCount; ++drop) {
        const float2 off = at - drops[drop].xy;
        height -= drops[drop].w * dented(off, drops[drop].z);
        thrown = max(thrown, 6.0 * sqrt(abs(drops[drop].w))
                                 * saturate(1.5 - dot(off, off) / (drops[drop].z * drops[drop].z)));
    }
    if (dropChance > 0.0) {
        const int2 far = min(int2(ceil(dropReach * 2.0 / cell)), 4);
        for (int z = -far.y; z <= far.y; ++z)
            for (int x = -far.x; x <= far.x; ++x) {
                const int2 from = int2(id.xy) + int2(x, z);
                if (any(from < 0) || any(from >= int2(cells)))
                    continue;
                Random random = randomOf(from.y * cells.x + from.x, number, 7);
                if (next(random) >= dropChance)
                    continue;
                const float2 middle = middleOf(from) + (float2(next(random), next(random)) - 0.5) * cell;
                height -= dropDepth * (0.5 + next(random)) * dented(at - middle, dropReach);
            }
    }

    // Steeper than this it breaks: the top comes down, and is white.
    const float most = 0.5 * min(cell.x, cell.y);
    const float above = height - mean.x;
    const float over = max(abs(above) - most, 0.0);
    height -= sign(above) * over * 0.6;
    foam += 0.6 * over / (most + over) * saturate(seconds * 30.0);
    thrown = max(thrown, abs(speed) * saturate(over / most));
    stirs.Store(i * 4, asuint(max(asfloat(stirs.Load(i * 4)) * exp(-8.0 * seconds), thrown)));
    after.Store4(i * 16, asuint(float4(height, speed, saturate(foam), taken)));
}

#endif

#ifdef PH_RIPPLES_SHOW

ByteAddressBuffer state : register(t0, space0);
// How high, how steep along x and z, and the foam.
[[vk::image_format("rgba16f")]] RWTexture2D<float4> shown : register(u0, space1);

float heightAt(int2 at)
{
    at = clamp(at, 0, int2(cells) - 1);
    return asfloat(state.Load((at.y * cells.x + at.x) * 16));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= cells))
        return;
    const int2 at = int2(id.xy);
    const float4 here = asfloat(state.Load4((at.y * cells.x + at.x) * 16));
    // Sobel's, for a ring not to show the grid it is on.
    const float2 steep = float2(
        2.0 * (heightAt(at + int2(1, 0)) - heightAt(at - int2(1, 0))) +
            heightAt(at + int2(1, 1)) - heightAt(at + int2(-1, 1)) +
            heightAt(at + int2(1, -1)) - heightAt(at + int2(-1, -1)),
        2.0 * (heightAt(at + int2(0, 1)) - heightAt(at - int2(0, 1))) +
            heightAt(at + int2(1, 1)) - heightAt(at + int2(1, -1)) +
            heightAt(at + int2(-1, 1)) - heightAt(at + int2(-1, -1))) / (8.0 * cell);
    shown[id.xy] = float4(here.x, steep, here.z);
}

#endif
