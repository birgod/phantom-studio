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

cbuffer Volume : register(b0, space2)
{
    uint3 flowCells;
    uint ratio;
    float cellSize; // metres
    float timeStep;
    uint isClosed; // walls all round; otherwise the air is free to go
    uint sourceCount;
    float3 up;    // of length 1
    float lift;   // metres per second squared, for a temperature of 1
    float weight; // the same for a density of 1, downward
    float flowKept; // what a step leaves
    float heatKept;
    float smokeKept;
    uint forceCount;
    uint colliderCount;
    // Where between the colliders' and the forces' last places and those they
    // are at the step ends, and how much of that way goes by a second.
    float part;
    float pace;
    float swirl; // how much of the turning the cells lose is given back
    float turbulence; // metres per second squared
    float turbulenceSize; // of a swirl, in metres
    float turbulenceSpeed;
    float now; // seconds since the start
    float3 unusedVolume;
};

// From the box's middle, in metres.
float3 metresAt(float3 place)
{
    return (place - 0.5 * float3(flowCells)) * cellSize;
}

#if defined(PH_VOLUME_FLOW) || defined(PH_VOLUME_SMOKE) || defined(PH_VOLUME_PRESSURE) || \
    defined(PH_VOLUME_PROJECT)
#define PH_SOLID_TEX t2
#define PH_SOLID_SMP s2
#elif defined(PH_VOLUME_GAIN)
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
struct Source
{
    float4 rows[3]; // from metres round the box's middle to its own frame
    float3 halfSize;
    float isBox; // or an ellipsoid
    float3 color;
    float softness; // of its edge, as a part of its smallest half
    float3 velocity;
    float grip; // how fast the air takes that up, per second
    float smoke; // per second
    float heat;  // per second
    float2 unused;
};

cbuffer Sources : register(b1, space2)
{
    Source sources[16];
};

Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
Texture3D<float4> smokeMap : register(t1, space0);
SamplerState smokeSampler : register(s1, space0);

// The three parts of the flow lie half a cell apart.
float flowPart(float3 place, int part)
{
    float3 low = 0.5;
    float3 texel = 0.0;
    low[part] = 0.0;
    texel[part] = 0.5;
    // Not to the texels past the last cell, which mean nothing to this part.
    place = clamp(place, low, float3(flowCells) - low);
    return flowMap.SampleLevel(flowSampler, (place + texel) / float3(flowCells + 1), 0)[part];
}

float3 flowAt(float3 place)
{
    return float3(flowPart(place, 0), flowPart(place, 1), flowPart(place, 2));
}

float heatAt(float3 place)
{
    place = clamp(place, 0.5, float3(flowCells) - 0.5);
    return flowMap.SampleLevel(flowSampler, place / float3(flowCells + 1), 0).w;
}

float4 smokeAt(float3 place)
{
    return smokeMap.SampleLevel(smokeSampler, place / float3(flowCells), 0);
}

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

// How much of a cell of `size` metres at `place` is in a source.
float shareOf(Source source, float3 place, float size)
{
    const float4 metres = float4(metresAt(place), 1.0);
    const float3 p = float3(dot(source.rows[0], metres), dot(source.rows[1], metres),
                            dot(source.rows[2], metres));
    const float3 q = abs(p) - source.halfSize;
    const float least = min(source.halfSize.x, min(source.halfSize.y, source.halfSize.z));
    const float away = source.isBox > 0.5 ? max(q.x, max(q.y, q.z))
                                          : (length(p / source.halfSize) - 1.0) * least;
    return saturate(0.5 - away / max(source.softness * least, size));
}

#ifdef PH_VOLUME_FLOW
// Round what the air turns at the middle of each cell, and how fast (a).
Texture3D<float4> spinMap : register(t3, space0);
SamplerState spinSampler : register(s3, space0);
ByteAddressBuffer forces : register(t4, space0);
#else
ByteAddressBuffer forces : register(t3, space0);
#endif
#include "gradient_noise.hlsli"
#include "particle_forces.hlsli"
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
        const float away = outOf((uint)shape.w, shape.xyz, p).w;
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
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell >= flowCells))
        return;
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
    return spinMap.SampleLevel(spinSampler, place / float3(flowCells), 0);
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

[[vk::image_format("rgba16f")]] RWTexture3D<float4> flow : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell > flowCells))
        return;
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
        float speed = flowPart(from, axis) * flowKept;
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
            const Pull pull = pullAt(metresAt(place), forceCount, part, now);
            speed += timeStep * hold * pull.push[axis];
            if (pull.grip > 0.0)
                speed = lerp(speed, pull.blow[axis] / pull.grip,
                             1.0 - exp(-timeStep * pull.grip));
        }
        for (uint i = 0; i < sourceCount; ++i) {
            const float share = shareOf(sources[i], place, cellSize);
            speed = lerp(speed, sources[i].velocity[axis],
                         1.0 - exp(-timeStep * sources[i].grip * share));
        }
        to[axis] = speed;
    }
    if (all(cell < flowCells)) {
        const float3 place = float3(cell) + 0.5;
        const float3 from = cameFrom(place);
        to.w = isInside(from) ? heatAt(from) * heatKept : 0.0;
        for (uint i = 0; i < sourceCount; ++i)
            to.w += timeStep * sources[i].heat * shareOf(sources[i], place, cellSize);
        if (isSolid(int3(cell)) ||
            (forceCount > 0 && pullAt(metresAt(place), forceCount, part, now).ends))
            to.w = 0.0;
    }
    flow[cell] = to;
}

#elif defined(PH_VOLUME_SMOKE)

[[vk::image_format("rgba16f")]] RWTexture3D<float4> smoke : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell >= flowCells * ratio))
        return;
    const float3 place = (float3(cell) + 0.5) / float(ratio);
    const float3 from = cameFrom(place);
    float4 to = isInside(from) ? smokeAt(from) * smokeKept : 0.0;
    for (uint i = 0; i < sourceCount; ++i)
        to += timeStep * sources[i].smoke * shareOf(sources[i], place, cellSize / float(ratio)) *
               float4(sources[i].color, 1.0);
    // By how far out of it this place is, as its cells are finer.
    if ((colliderCount > 0 &&
         solidMap.SampleLevel(solidSampler, place / float3(flowCells), 0).a < 0.0) ||
        (forceCount > 0 && pullAt(metresAt(place), forceCount, part, now).ends))
        to = 0.0;
    smoke[cell] = to;
}

#elif defined(PH_VOLUME_GAIN)

// How much more air leaves each cell than comes in, times the cell's size
// squared: what the pressure is to take away.

Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
[[vk::image_format("r32f")]] RWTexture3D<float> gain : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell >= flowCells))
        return;
    const int3 at = int3(cell);
    const float3 near = flowMap.Load(int4(at, 0)).xyz;
    const float3 far = float3(flowMap.Load(int4(at + int3(1, 0, 0), 0)).x,
                              flowMap.Load(int4(at + int3(0, 1, 0), 0)).y,
                              flowMap.Load(int4(at + int3(0, 0, 1), 0)).z);
    gain[cell] = isSolid(at) ? 0.0 : dot(far - near, 1.0) * cellSize;
}

#elif defined(PH_VOLUME_PRESSURE)

// One round of Jacobi's: each cell as its neighbours were. In a closed box
// there is none beyond the walls to push against, nor in what is in the way;
// round an open box it is 0.

Texture3D<float> pressureMap : register(t0, space0);
SamplerState pressureSampler : register(s0, space0);
Texture3D<float> gainMap : register(t1, space0);
SamplerState gainSampler : register(s1, space0);
[[vk::image_format("r32f")]] RWTexture3D<float> pressure : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell >= flowCells))
        return;
    const int3 at = int3(cell);
    if (isSolid(at)) {
        pressure[cell] = 0.0;
        return;
    }
    const bool isAnything = colliderCount > 0;
    float sum = 0.0;
    float count = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
        for (int side = -1; side <= 1; side += 2) {
            int3 next = at;
            next[axis] += side;
            // One axis: this is most of a step's work.
            const bool isIn = next[axis] >= 0 && next[axis] < int(flowCells[axis]);
            const bool isAir = isIn && !(isAnything && solidIn(next).a < 0.0);
            if (isAir)
                sum += pressureMap.Load(int4(next, 0));
            if (isAir || (!isIn && !isClosed))
                count += 1.0;
        }
    }
    // All shut in, it has nowhere to send anything.
    pressure[cell] = count > 0.0 ? (sum - gainMap.Load(int4(at, 0))) / count : 0.0;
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
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell > flowCells))
        return;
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
    flow[cell] = to;
}

#endif
