// The steps of PhVolumeSolver: smoke in a box of cells, compiled once for each
// of them (PH_VOLUME_*).
//
// The box has `flowCells` cells of `cellSize` metres. How fast the air goes is
// kept on their faces, x at the one toward -x and so on, which is where a
// cell's gain and loss is measured: the pressure can then take away all of it.
// So the flow's texture is one texel larger each way than there are cells; its
// w is how warm the middle of a cell is. The smoke's cells are `ratio` times
// as fine; its rgb is its colour times a, how much there is.
//
// Places are counted in the flow's cells, from the box's corner.

// The list of the blocks a step works out comes after all else it reads.
#if defined(PH_VOLUME_SPIN)
#define PH_LISTED t1
#elif defined(PH_VOLUME_FLOW)
#define PH_LISTED t7
#elif defined(PH_VOLUME_GAIN)
#define PH_LISTED t2
#elif defined(PH_VOLUME_PRESSURE)
#define PH_LISTED t3
#elif defined(PH_VOLUME_PROJECT)
#define PH_LISTED t3
#elif defined(PH_VOLUME_SMOKE)
#define PH_LISTED t6
#elif defined(PH_VOLUME_FLOW_AHEAD)
#define PH_LISTED t1
#elif defined(PH_VOLUME_SMOKE_AHEAD)
#define PH_LISTED t2
#elif defined(PH_VOLUME_FLOW_IN)
#define PH_LISTED t3
#elif defined(PH_VOLUME_SMOKE_IN)
#define PH_LISTED t3
#endif
#include "volume_cells.hlsli"

// The nearest of the halves a texture keeps. ⚠️ A GPU may cut off what one has
// no room for (GeForce GTX 1080 Ti): a little less at each step, which in a
// second is some hundredths of the smoke.
float4 nearestHalf(float4 value)
{
    return asfloat((asuint(value) + 0x1000) & ~0x1fffu);
}

// Where to read a map of `cells` at `place`, counted in them from its corner.
// Most GPUs' samplers go by the nearest 256th of a cell, but Windows' software
// one takes the one below, and with each step all goes a little the same way;
// Linux's takes the place as it is. So all are given the 256th itself, and never
// a rounding less than that. Nothing is added on top: Linux's would go by it.
float3 readAt(float3 place, float3 cells)
{
    const float3 at = floor((place - 0.5) * 256.0 + 0.5) / 256.0 + 0.5;
    const float3 part = at / cells;
    return asfloat(asuint(part) + uint3(part * cells < at));
}

#if defined(PH_VOLUME_FLOW) || defined(PH_VOLUME_SMOKE) || defined(PH_VOLUME_PRESSURE) || \
    defined(PH_VOLUME_PROJECT)
#define PH_SOLID_TEX t2
#define PH_SOLID_SMP s2
#elif defined(PH_VOLUME_GAIN) || defined(PH_VOLUME_FLOW_IN) || defined(PH_VOLUME_SMOKE_IN)
#define PH_SOLID_TEX t1
#define PH_SOLID_SMP s1
#endif
#ifdef PH_SOLID_TEX
// Of each cell of the flow, what is in its way: rgb how fast that goes, a how
// far out of it the cell's middle is, in metres, below 0 inside.
Texture3D<float4> solidMap : register(PH_SOLID_TEX, space0);
SamplerState solidSampler : register(PH_SOLID_SMP, space0);

bool isCell(int3 cell)
{
    return all(cell >= 0) && all(cell < int3(flowCells));
}

float4 solidIn(int3 cell)
{
#ifdef PH_VOLUME_FLOW
    // Through its sampler: of the textures of a shader some of which have one,
    // shadercross numbers one that has none wrongly for Metal.
    return solidMap.SampleLevel(solidSampler, (float3(cell) + 0.5) / float3(flowCells), 0);
#else
    return solidMap.Load(int4(cell, 0));
#endif
}

bool isSolid(int3 cell)
{
    // Not looked up where there is nothing: the pressure asks most of all.
    return colliderCount > 0 && isCell(cell) && solidIn(cell).a < 0.0;
}
#endif

#if defined(PH_VOLUME_FLOW) || defined(PH_VOLUME_SMOKE)
#define PH_VOLUME_CARRY
#endif
#if defined(PH_VOLUME_FLOW_AHEAD) || defined(PH_VOLUME_SMOKE_AHEAD)
#define PH_VOLUME_AHEAD
#endif

#if defined(PH_VOLUME_CARRY) || defined(PH_VOLUME_AHEAD)
Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
#ifndef PH_VOLUME_FLOW_AHEAD
Texture3D<float4> smokeMap : register(t1, space0);
SamplerState smokeSampler : register(s1, space0);
#endif

// The three parts of the flow lie half a cell apart, and the fourth, the
// warmth, in the middle.
float partIn(Texture3D<float4> map, SamplerState mapSampler, float3 place, int part)
{
    float3 low = 0.5;
    float3 texel = 0.0;
    if (part < 3) {
        low[part] = 0.0;
        texel[part] = 0.5;
    }
    // Not to the texels past the last cell, which mean nothing to this part.
    place = clamp(place, low, float3(flowCells) - low);
    return map.SampleLevel(mapSampler, readAt(place + texel, float3(flowCells + 1)), 0)[part];
}

float flowPart(float3 place, int part)
{
    return partIn(flowMap, flowSampler, place, part);
}

float3 flowAt(float3 place)
{
    return float3(flowPart(place, 0), flowPart(place, 1), flowPart(place, 2));
}

float heatAt(float3 place)
{
    return flowPart(place, 3);
}

#ifndef PH_VOLUME_FLOW_AHEAD
float4 smokeAt(float3 place)
{
    return smokeMap.SampleLevel(
        smokeSampler, readAt(place * float(ratio), float3(flowCells * ratio)), 0);
}
#endif

// Where what is at `place` now was a step ago, by the flow half way there.
float3 cameFrom(float3 place)
{
    const float cells = timeStep / cellSize;
    const float3 half_way = place - 0.5 * cells * flowAt(place);
    return place - cells * flowAt(half_way);
}

// Whether there was smoke or warmth to bring from there: out of an open box
// comes clear, cool air.
bool isInside(float3 place)
{
    return isClosed || (all(place >= 0.0) && all(place <= float3(flowCells)));
}
#endif

#ifdef PH_VOLUME_CARRY
// To take what was in between cells spreads it a little, by as much as is known:
// that is put back, from cell to cell, so that nothing comes from nowhere, and
// no further than what is next to it, so that nothing rings (Boris and Book,
// "Flux-Corrected Transport", 1973).
//
// `aheadMap` is what is there now, taken along and nothing else done.
#ifdef PH_VOLUME_FLOW
Texture3D<float4> aheadMap : register(t4, space0);
SamplerState aheadSampler : register(s4, space0);
#else
Texture3D<float4> aheadMap : register(t3, space0);
SamplerState aheadSampler : register(s3, space0);
#endif

// Of a face, how much is put back over it for a difference of 1. `place` is
// where it is, and `fine` how many cells go into one of the flow's.
float spreadOver(float3 place, int axis, float fine)
{
    const float gone = frac(abs(flowPart(place, axis)) * timeStep / cellSize * fine);
    return 0.5 * gone * (1.0 - gone);
}

// What goes over the face between `b` and `c`, up the slope. A third for each
// axis: together they take no more than there is.
float4 putBack(float4 a, float4 b, float4 c, float4 d, float spread)
{
    const float4 up = sign(c - b);
    return up * max(0.0, min(spread * abs(c - b), min(up * (b - a), up * (d - c)) / 3.0));
}
#endif

#ifdef PH_VOLUME_CARRY
// After the textures, of which each has a sampler.
#ifdef PH_VOLUME_FLOW
// Round what the air turns at the middle of each cell, and how fast (a).
Texture3D<float4> spinMap : register(t3, space0);
SamplerState spinSampler : register(s3, space0);
ByteAddressBuffer forces : register(t5, space0);
ByteAddressBuffer fields : register(t6, space0);
#else
ByteAddressBuffer forces : register(t4, space0);
ByteAddressBuffer fields : register(t5, space0);
#endif
#include "distance_field.hlsli"
#include "volume_sources.hlsli"
#include "gradient_noise.hlsli"
#include "particle_forces.hlsli"
#endif

#if defined(PH_VOLUME_SMOKE) || defined(PH_VOLUME_SMOKE_AHEAD) || defined(PH_VOLUME_SMOKE_IN)
// Of each block of what is written, whether there is any smoke, and whether
// there is enough to see.
RWByteAddressBuffer filled : register(u1, space1);

void put(RWTexture3D<float4> map, uint3 cell, float4 to)
{
    if (to.a < kLeast) {
        map[cell] = 0.0;
        return;
    }
    map[cell] = nearestHalf(to);
    const uint at = 4 * inRow(cell / (kSmokeBlock * ratio), smokeBlocks());
    const uint how = to.a < kLeastSeen ? 1 : 3;
    uint before;
    if ((filled.Load(at) & how) != how)
        filled.InterlockedOr(at, how, before);
}
#endif

#if defined(PH_VOLUME_CLEAR)

[[vk::image_format("rgba16f")]] RWTexture3D<float4> flow : register(u0, space1);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> smoke : register(u1, space1);
[[vk::image_format("r32f")]] RWTexture3D<float> pressure : register(u2, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (all(cell <= flowCells))
        flow[cell] = 0.0;
    if (all(cell < flowCells * ratio))
        smoke[cell] = 0.0;
    if (all(cell < flowCells))
        pressure[cell] = 0.0;
}

#elif defined(PH_VOLUME_SOLID)

// What is in the air's way: the nearest of the colliders to each cell, or the
// one it is the deepest in.

ByteAddressBuffer colliders : register(t0, space0);
ByteAddressBuffer fields : register(t1, space0);
#include "particle_collide.hlsli"

[[vk::image_format("rgba16f")]] RWTexture3D<float4> solid : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell >= flowCells))
        return;
    const float4 metres = float4(metresAt(float3(cell) + 0.5), 1.0);
    float4 nearest = float4(0.0, 0.0, 0.0, 1000.0);
    for (uint i = 0; i < colliderCount; ++i) {
        const uint at = i * 208;
        const float3x4 before = rowsAt(at), after = rowsAt(at + 48);
        const float3 p = mul(before + (after - before) * part, metres);
        const float4 shape = asfloat(colliders.Load4(at + 192));
        float least;
        const float away = outOf((uint)shape.w, shape.xyz, p, least).w;
        if (away >= nearest.a)
            continue;
        const float3 moved = mul(rowsAt(at + 144), float4(p, 1.0)) -
                             mul(rowsAt(at + 96), float4(p, 1.0));
        nearest = float4(moved * pace, away);
    }
    solid[cell] = nearest;
}

#elif defined(PH_VOLUME_SPIN)

// How the air turns, so that the next step can give back what the last lost of
// it.

Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> spin : register(u0, space1);

// In the middle of a cell, the nearest one's past the last.
float3 flowIn(int3 cell)
{
    cell = clamp(cell, 0, int3(flowCells) - 1);
    const float3 near = flowMap.Load(int4(cell, 0)).xyz;
    return 0.5 * (near + float3(flowMap.Load(int4(cell + int3(1, 0, 0), 0)).x,
                                flowMap.Load(int4(cell + int3(0, 1, 0), 0)).y,
                                flowMap.Load(int4(cell + int3(0, 0, 1), 0)).z));
}

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!airCell(group, inGroup, cell, what) || any(cell >= flowCells))
        return;
    if ((what & kThere) == 0) {
        spin[cell] = 0.0;
        return;
    }
    const int3 at = int3(cell);
    const float3 x = flowIn(at + int3(1, 0, 0)) - flowIn(at - int3(1, 0, 0));
    const float3 y = flowIn(at + int3(0, 1, 0)) - flowIn(at - int3(0, 1, 0));
    const float3 z = flowIn(at + int3(0, 0, 1)) - flowIn(at - int3(0, 0, 1));
    const float3 turning = float3(y.z - z.y, z.x - x.z, x.y - y.x) / (2.0 * cellSize);
    spin[cell] = float4(turning, length(turning));
}

#elif defined(PH_VOLUME_FLOW)

// The air and its warmth go along with the air; warm air rises, smoke sinks,
// the sources stir and heat it, and what pushes particles pushes it too.

float4 spinAt(float3 place)
{
    return spinMap.SampleLevel(spinSampler, readAt(place, float3(flowCells)), 0);
}

// Round where it turns the most, the way it does (Fedkiw, Stam and Jensen,
// "Visual Simulation of Smoke", 2001).
float3 turnedOn(float3 place)
{
    const float3 rise = float3(
        spinAt(place + float3(1, 0, 0)).a - spinAt(place - float3(1, 0, 0)).a,
        spinAt(place + float3(0, 1, 0)).a - spinAt(place - float3(0, 1, 0)).a,
        spinAt(place + float3(0, 0, 1)).a - spinAt(place - float3(0, 0, 1)).a);
    return swirl * cellSize * cross(rise / (length(rise) + 1e-4), spinAt(place).xyz);
}

float aheadIn(int3 cell, int part)
{
    int3 last = int3(flowCells) - 1;
    if (part < 3)
        last[part] += 1;
    cell = clamp(cell, 0, last);
    return aheadMap.SampleLevel(aheadSampler, (float3(cell) + 0.5) / float3(flowCells + 1), 0)[part];
}

// A part of the flow, or its warmth, that comes to `cell` from `from`.
float carried(int3 cell, float3 place, float3 from, int part)
{
    if (!isSharp)
        return part < 3 || isInside(from) ? flowPart(from, part) : 0.0;
    const float here = aheadIn(cell, part);
    float to = here;
    for (int axis = 0; axis < 3; ++axis) {
        int3 next = 0;
        next[axis] = 1;
        const float before = aheadIn(cell - next, part), after = aheadIn(cell + next, part);
        const float3 half_way = 0.5 * float3(next);
        to += putBack(aheadIn(cell - 2 * next, part), before, here, after,
                      spreadOver(place - half_way, axis, 1.0)).x;
        to -= putBack(before, here, after, aheadIn(cell + 2 * next, part),
                      spreadOver(place + half_way, axis, 1.0)).x;
    }
    return to;
}

[[vk::image_format("rgba16f")]] RWTexture3D<float4> flow : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!airCell(group, inGroup, cell, what) || any(cell > flowCells))
        return;
    if ((what & kThere) == 0) {
        flow[cell] = 0.0;
        return;
    }
    float4 to = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
        float3 onFace = 0.5;
        onFace[axis] = 0.0;
        const float3 place = float3(cell) + onFace;
        uint3 last = flowCells - 1;
        last[axis] = flowCells[axis];
        if (any(cell > last))
            continue;
        if (isClosed && (cell[axis] == 0 || cell[axis] == flowCells[axis]))
            continue;
        int3 before = int3(cell);
        before[axis] -= 1;
        if (isSolid(before) || isSolid(int3(cell))) {
            to[axis] = solidIn(isSolid(before) ? before : int3(cell))[axis];
            continue;
        }
        const float3 from = cameFrom(place);
        float speed = carried(int3(cell), place, from, axis) * flowKept;
        // How much there is for a force to take hold of: what pushes all of the
        // air the same way, or to one place, its pressure would undo.
        float hold = 0.0;
        if (isInside(from)) {
            const float warmth = heatAt(from);
            const float thick = smokeAt(from).a;
            speed += timeStep * up[axis] * (lift * warmth - weight * thick);
            hold = saturate(thick + abs(warmth));
        }
        if (turbulence != 0.0 && hold > 0.0)
            speed += timeStep * turbulence * hold *
                     curl(metresAt(place) / turbulenceSize, now * turbulenceSpeed)[axis];
        if (swirl > 0.0)
            speed += timeStep * turnedOn(place)[axis];
        if (forceCount > 0) {
            const Pull pull = pullAt(metresAt(place), forceCount, part, 0.0, now);
            speed += timeStep * hold * pull.push[axis];
            if (pull.grip > 0.0)
                speed = lerp(speed, pull.blow[axis] / pull.grip,
                             1.0 - exp(-timeStep * pull.grip));
        }
        for (uint i = 0; i < sourceCount; ++i) {
            float3 way;
            const float share = shareOf(sources[i], place, cellSize, way);
            speed = lerp(speed, sources[i].velocity[axis] + sources[i].along * way[axis],
                         1.0 - exp(-timeStep * sources[i].grip * share));
        }
        to[axis] = speed;
    }
    if (all(cell < flowCells)) {
        const float3 place = float3(cell) + 0.5;
        const float3 from = cameFrom(place);
        to.w = carried(int3(cell), place, from, 3) * heatKept;
        for (uint i = 0; i < sourceCount; ++i)
            to.w += timeStep * sources[i].heat * shareOf(sources[i], place, cellSize);
        if (isSolid(int3(cell)) ||
            (forceCount > 0 && pullAt(metresAt(place), forceCount, part, 0.0, now).ends))
            to.w = 0.0;
        if (abs(to.w) < kLeast)
            to.w = 0.0;
    }
    flow[cell] = nearestHalf(to);
}

#elif defined(PH_VOLUME_SMOKE)

float4 aheadIn(int3 cell)
{
    const float3 cells = float3(flowCells * ratio);
    cell = clamp(cell, 0, int3(cells) - 1);
    return aheadMap.SampleLevel(aheadSampler, (float3(cell) + 0.5) / cells, 0);
}

float4 carried(int3 cell, float3 place)
{
    if (!isSharp) {
        const float3 from = cameFrom(place);
        return isInside(from) ? smokeAt(from) : 0.0;
    }
    const float4 here = aheadIn(cell);
    float4 to = here;
    for (int axis = 0; axis < 3; ++axis) {
        int3 next = 0;
        next[axis] = 1;
        const float4 before = aheadIn(cell - next), after = aheadIn(cell + next);
        const float3 half_way = 0.5 * float3(next) / float(ratio);
        to += putBack(aheadIn(cell - 2 * next), before, here, after,
                      spreadOver(place - half_way, axis, float(ratio)));
        to -= putBack(before, here, after, aheadIn(cell + 2 * next),
                      spreadOver(place + half_way, axis, float(ratio)));
    }
    return to;
}

[[vk::image_format("rgba16f")]] RWTexture3D<float4> smoke : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!smokeCell(group, inGroup, cell, what))
        return;
    if ((what & kThere) == 0) {
        smoke[cell] = 0.0;
        return;
    }
    const float3 place = (float3(cell) + 0.5) / float(ratio);
    float4 to = carried(int3(cell), place) * smokeKept;
    for (uint i = 0; i < sourceCount; ++i)
        to += timeStep * sources[i].smoke * shareOf(sources[i], place, cellSize / float(ratio)) *
               float4(sources[i].color, 1.0);
    // By how far out of it this place is, as its cells are finer.
    if ((colliderCount > 0 &&
         solidMap.SampleLevel(solidSampler, place / float3(flowCells), 0).a < 0.0) ||
        (forceCount > 0 && pullAt(metresAt(place), forceCount, part, 0.0, now).ends))
        to = 0.0;
    put(smoke, cell, to);
}

#elif defined(PH_VOLUME_FLOW_AHEAD)

[[vk::image_format("rgba16f")]] RWTexture3D<float4> ahead : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!airCell(group, inGroup, cell, what) || any(cell > flowCells))
        return;
    if ((what & kThere) == 0) {
        ahead[cell] = 0.0;
        return;
    }
    float4 to = 0.0;
    for (int part = 0; part < 4; ++part) {
        float3 place = float3(cell) + 0.5;
        if (part < 3)
            place[part] -= 0.5;
        const float3 from = cameFrom(place);
        to[part] = part < 3 || isInside(from) ? flowPart(from, part) : 0.0;
    }
    ahead[cell] = nearestHalf(to);
}

#elif defined(PH_VOLUME_SMOKE_AHEAD)

[[vk::image_format("rgba16f")]] RWTexture3D<float4> ahead : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!smokeCell(group, inGroup, cell, what))
        return;
    if ((what & kThere) == 0) {
        ahead[cell] = 0.0;
        return;
    }
    const float3 from = cameFrom((float3(cell) + 0.5) / float(ratio));
    put(ahead, cell, isInside(from) ? smokeAt(from) : 0.0);
}

#elif defined(PH_VOLUME_FLOW_IN) || defined(PH_VOLUME_SMOKE_IN)

// What a source of many small balls lets in, where volume_scatter.comp.hlsl
// found them to be.

cbuffer Letting : register(b1, space2)
{
    float3 inColor;
    float inSmoke; // per second
    float3 inVelocity; // on top of the balls' own
    float inGrip;
    float inHeat; // per second
    // One by one: Vulkan wants three together to begin at a multiple of 16.
    float unusedLettingX;
    float unusedLettingY;
    float unusedLettingZ;
};

SamplerState heldSampler : register(s0, space0);
Texture3D<float4> heldMap : register(t0, space0);
ByteAddressBuffer shares : register(t2, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> held : register(u0, space1);

#ifdef PH_VOLUME_FLOW_IN

// xyz: how fast the balls go in a cell; w: how much of it they fill.
float4 ballsIn(int3 cell)
{
    if (!isCell(cell))
        return 0.0;
    const uint4 sums = shares.Load4(
        16 * (uint(cell.x) + flowCells.x * (uint(cell.y) + flowCells.y * uint(cell.z))));
    if (sums.w == 0)
        return 0.0;
    const float whole = float(sums.w) / 1024.0;
    return float4(float3(asint(sums.xyz)) / 512.0 / whole, whole);
}

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!airCell(group, inGroup, cell, what) || any(cell > flowCells))
        return;
    if ((what & kThere) == 0) {
        held[cell] = 0.0;
        return;
    }
    const int3 at = int3(cell);
    float4 to = heldMap.Load(int4(at, 0));
    const float4 here = ballsIn(at);
    if (inGrip > 0.0) {
        for (int axis = 0; axis < 3; ++axis) {
            int3 before = at;
            before[axis] -= 1;
            if (isClosed && (cell[axis] == 0 || cell[axis] == flowCells[axis]))
                continue;
            const float4 next = ballsIn(before);
            const float whole = here.w + next.w;
            if (whole <= 0.0 || isSolid(before) || isSolid(at))
                continue;
            const float speed = (here[axis] * here.w + next[axis] * next.w) / whole;
            const float share = 0.5 * (min(here.w, 1.0) + min(next.w, 1.0));
            to[axis] = lerp(to[axis], inVelocity[axis] + speed,
                            1.0 - exp(-timeStep * inGrip * share));
        }
    }
    if (!isSolid(at))
        to.w += timeStep * inHeat * min(here.w, 1.0);
    held[cell] = nearestHalf(to);
}

#else

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!smokeCell(group, inGroup, cell, what))
        return;
    if ((what & kThere) == 0) {
        held[cell] = 0.0;
        return;
    }
    const uint3 cells = flowCells * ratio;
    const float3 place = (float3(cell) + 0.5) / float(ratio);
    // Through its sampler, as in solidIn().
    float4 to = heldMap.SampleLevel(heldSampler, place / float3(flowCells), 0);
    const uint sum = shares.Load(4 * (cell.x + cells.x * (cell.y + cells.y * cell.z)));
    // As the smoke's own step has it, by how far out of it this place is.
    if (sum > 0 && !(colliderCount > 0 &&
                     solidMap.SampleLevel(solidSampler, place / float3(flowCells), 0).a < 0.0))
        to += timeStep * inSmoke * min(float(sum) / 1024.0, 1.0) * float4(inColor, 1.0);
    put(held, cell, to);
}

#endif

#elif defined(PH_VOLUME_GAIN)

// How much more air leaves each cell than comes in, times the cell's size
// squared: what the pressure is to take away.

Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
[[vk::image_format("r32f")]] RWTexture3D<float> gain : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!airCell(group, inGroup, cell, what) || any(cell >= flowCells))
        return;
    if ((what & kThere) == 0) {
        gain[cell] = 0.0;
        return;
    }
    const int3 at = int3(cell);
    const float3 near = flowMap.Load(int4(at, 0)).xyz;
    const float3 far = float3(flowMap.Load(int4(at + int3(1, 0, 0), 0)).x,
                              flowMap.Load(int4(at + int3(0, 1, 0), 0)).y,
                              flowMap.Load(int4(at + int3(0, 0, 1), 0)).z);
    gain[cell] = isSolid(at) ? 0.0 : dot(far - near, 1.0) * cellSize;
}

#elif defined(PH_VOLUME_PRESSURE)

// Two rounds of Jacobi's, or the one that is left over: each cell as its
// neighbours were. In a closed box there is none beyond the walls to push
// against, nor in what is in the way; round an open box it is 0.
//
// A group has its cells and those two further, so that each is read once
// rather than by all seven that look at it: this is most of a step's work.

Texture3D<float> pressureMap : register(t0, space0);
SamplerState pressureSampler : register(s0, space0);
Texture3D<float> gainMap : register(t1, space0);
SamplerState gainSampler : register(s1, space0);
[[vk::image_format("r32f")]] RWTexture3D<float> pressure : register(u0, space1);

cbuffer Rounds : register(b1, space2)
{
    uint rounds; // 1 or 2
    // One by one, as in Letting.
    uint unusedRoundsX;
    uint unusedRoundsY;
    uint unusedRoundsZ;
};

static const int kSide = 8;
static const int kWide = kSide + 4; // with what is read round it
static const int kMiddle = kSide + 2; // what the first round has
// For a place that takes no part: a wall, or what is in the way.
static const float kNothing = 1e30;

// Together within the 16384 bytes that every GPU has.
groupshared float held[kWide * kWide * kWide];
groupshared float between[kMiddle * kMiddle * kMiddle];
groupshared float gains[kMiddle * kMiddle * kMiddle];

int inHeld(int3 at) { return at.x + kWide * (at.y + kWide * at.z); }
int inBetween(int3 at) { return at.x + kMiddle * (at.y + kMiddle * at.z); }

float pressureBefore(int3 cell)
{
    if (!isCell(cell))
        return isClosed ? kNothing : 0.0;
    return isSolid(cell) ? kNothing : pressureMap.Load(int4(cell, 0));
}

static const int3 kNext[6] = {int3(-1, 0, 0), int3(1, 0, 0),  int3(0, -1, 0),
                              int3(0, 1, 0),  int3(0, 0, -1), int3(0, 0, 1)};

[numthreads(8, 8, 8)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID,
          uint which : SV_GroupIndex)
{
    uint3 block = group;
    uint what = kThere | kInner, part;
    bool isIn = true;
    if (isSparse)
        isIn = listedBlock(group, 1, block, what, part);
    const int3 from = int3(block) * kSide;
    const uint threads = kSide * kSide * kSide;
    for (uint i = which; i < uint(kWide * kWide * kWide); i += threads) {
        const int3 at = int3(i % kWide, i / kWide % kWide, i / (kWide * kWide));
        held[i] = pressureBefore(from + at - 2);
    }
    for (uint j = which; j < uint(kMiddle * kMiddle * kMiddle); j += threads) {
        const int3 at = from - 1 + int3(j % kMiddle, j / kMiddle % kMiddle,
                                        j / (kMiddle * kMiddle));
        gains[j] = isCell(at) ? gainMap.Load(int4(at, 0)) : 0.0;
    }
    GroupMemoryBarrierWithGroupSync();

    for (uint k = which; k < uint(kMiddle * kMiddle * kMiddle); k += threads) {
        const int3 at = int3(k % kMiddle, k / kMiddle % kMiddle, k / (kMiddle * kMiddle));
        const float here = held[inHeld(at + 1)];
        float sum = 0.0;
        float count = 0.0;
        for (int side = 0; side < 6; ++side) {
            const float next = held[inHeld(at + 1 + kNext[side])];
            if (next != kNothing) {
                sum += next;
                count += 1.0;
            }
        }
        // All shut in, it has nowhere to send anything. Beyond the box it stays
        // as it is.
        if (here != kNothing && isCell(from + at - 1))
            between[k] = count > 0.0 ? (sum - gains[k]) / count : 0.0;
        else
            between[k] = here;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint3 cell = uint3(from) + inGroup;
    if (!isIn || any(cell >= flowCells))
        return;
    if ((what & kInner) == 0) {
        pressure[cell] = 0.0;
        return;
    }
    const int3 at = int3(inGroup) + 1;
    float to = between[inBetween(at)];
    if (to != kNothing && rounds > 1) {
        float sum = 0.0;
        float count = 0.0;
        for (int side = 0; side < 6; ++side) {
            const float next = between[inBetween(at + kNext[side])];
            if (next != kNothing) {
                sum += next;
                count += 1.0;
            }
        }
        to = count > 0.0 ? (sum - gains[inBetween(at)]) / count : 0.0;
    }
    pressure[cell] = to != kNothing ? to : 0.0;
}

#elif defined(PH_VOLUME_PROJECT)

// The air goes from high pressure to low.

Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
Texture3D<float> pressureMap : register(t1, space0);
SamplerState pressureSampler : register(s1, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> flow : register(u0, space1);

float pressureOf(int3 cell)
{
    if (any(cell < 0) || any(cell >= int3(flowCells)))
        return 0.0;
    return pressureMap.Load(int4(cell, 0));
}

[numthreads(4, 4, 4)]
void main(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    uint3 cell;
    uint what;
    if (!airCell(group, inGroup, cell, what) || any(cell > flowCells))
        return;
    if ((what & kThere) == 0) {
        flow[cell] = 0.0;
        return;
    }
    const int3 at = int3(cell);
    float4 to = flowMap.Load(int4(at, 0));
    const float here = pressureOf(at);
    for (int axis = 0; axis < 3; ++axis) {
        uint3 last = flowCells - 1;
        last[axis] = flowCells[axis];
        const bool isWall = cell[axis] == 0 || cell[axis] == flowCells[axis];
        if (any(cell > last) || (isClosed && isWall))
            continue;
        int3 before = at;
        before[axis] -= 1;
        if (isSolid(before) || isSolid(at))
            continue;
        to[axis] -= (here - pressureOf(before)) / cellSize;
    }
    flow[cell] = nearestHalf(to);
}

#endif
