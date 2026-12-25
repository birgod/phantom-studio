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
};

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
    const float4 metres = float4((place - 0.5 * float3(flowCells)) * cellSize, 1.0);
    const float3 p = float3(dot(source.rows[0], metres), dot(source.rows[1], metres),
                            dot(source.rows[2], metres));
    const float3 q = abs(p) - source.halfSize;
    const float least = min(source.halfSize.x, min(source.halfSize.y, source.halfSize.z));
    const float away = source.isBox > 0.5 ? max(q.x, max(q.y, q.z))
                                          : (length(p / source.halfSize) - 1.0) * least;
    return saturate(0.5 - away / max(source.softness * least, size));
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

#elif defined(PH_VOLUME_FLOW)

// The air and its warmth go along with the air; warm air rises, smoke sinks,
// and the sources stir and heat it.

[[vk::image_format("rgba16f")]] RWTexture3D<float4> flow : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell > flowCells))
        return;
    float4 now = 0.0;
    for (int part = 0; part < 3; ++part) {
        float3 onFace = 0.5;
        onFace[part] = 0.0;
        const float3 place = float3(cell) + onFace;
        uint3 last = flowCells - 1;
        last[part] = flowCells[part];
        if (any(cell > last))
            continue;
        if (isClosed && (cell[part] == 0 || cell[part] == flowCells[part]))
            continue;
        const float3 from = cameFrom(place);
        float speed = flowPart(from, part) * flowKept;
        if (isInside(from))
            speed += timeStep * up[part] * (lift * heatAt(from) - weight * smokeAt(from).a);
        for (uint i = 0; i < sourceCount; ++i) {
            const float share = shareOf(sources[i], place, cellSize);
            speed = lerp(speed, sources[i].velocity[part],
                         1.0 - exp(-timeStep * sources[i].grip * share));
        }
        now[part] = speed;
    }
    if (all(cell < flowCells)) {
        const float3 place = float3(cell) + 0.5;
        const float3 from = cameFrom(place);
        now.w = isInside(from) ? heatAt(from) * heatKept : 0.0;
        for (uint i = 0; i < sourceCount; ++i)
            now.w += timeStep * sources[i].heat * shareOf(sources[i], place, cellSize);
    }
    flow[cell] = now;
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
    float4 now = isInside(from) ? smokeAt(from) * smokeKept : 0.0;
    for (uint i = 0; i < sourceCount; ++i)
        now += timeStep * sources[i].smoke * shareOf(sources[i], place, cellSize / float(ratio)) *
               float4(sources[i].color, 1.0);
    smoke[cell] = now;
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
    gain[cell] = dot(far - near, 1.0) * cellSize;
}

#elif defined(PH_VOLUME_PRESSURE)

// One round of Jacobi's: each cell as its neighbours were. In a closed box
// there is none beyond the walls to push against, round an open one it is 0.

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
    float sum = 0.0;
    float count = 0.0;
    for (int part = 0; part < 3; ++part) {
        for (int side = -1; side <= 1; side += 2) {
            int3 next = at;
            next[part] += side;
            const bool isCell = next[part] >= 0 && next[part] < int(flowCells[part]);
            if (isCell)
                sum += pressureMap.Load(int4(next, 0));
            if (isCell || !isClosed)
                count += 1.0;
        }
    }
    pressure[cell] = (sum - gainMap.Load(int4(at, 0))) / count;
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
    float4 now = flowMap.Load(int4(at, 0));
    const float here = pressureOf(at);
    for (int part = 0; part < 3; ++part) {
        uint3 last = flowCells - 1;
        last[part] = flowCells[part];
        const bool isWall = cell[part] == 0 || cell[part] == flowCells[part];
        if (any(cell > last) || (isClosed && isWall))
            continue;
        int3 before = at;
        before[part] -= 1;
        now[part] -= (here - pressureOf(before)) / cellSize;
    }
    flow[cell] = now;
}

#endif
