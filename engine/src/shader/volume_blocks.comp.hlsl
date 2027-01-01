// Which blocks of a PhVolumeSolver's box its steps work out, compiled once for
// each part of finding that out (PH_BLOCKS_*): all else is empty, and is not
// gone through.

#ifndef PH_BLOCKS_FINISH
#include "volume_cells.hlsli"
#endif

// Of each block of the smoke, in the flow's cells: how far the air goes in a
// step, the furthest of its three ways, and how warm it is at the most.
struct Reach
{
    float cells;
    float warmth;
};
#define PH_REACH_BYTES 8

#if defined(PH_BLOCKS_WIPE)

// Nothing anywhere, as in the smoke's textures and the flow's. The others may
// still hold what was there before it began anew: all of those is stale, and is
// cleared as what is no more worked out always is.

RWByteAddressBuffer first : register(u0, space1);
RWByteAddressBuffer second : register(u1, space1);
RWByteAddressBuffer ahead : register(u2, space1);
RWByteAddressBuffer reaches : register(u3, space1);
RWByteAddressBuffer ages : register(u4, space1);
RWByteAddressBuffer counter : register(u5, space1);

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    if (all(block == 0))
        counter.Store(0, 0);
    if (all(block < airBlocks()))
        ages.Store(4 * inRow(block, airBlocks()), 3);
    if (any(block >= smokeBlocks()))
        return;
    const uint at = inRow(block, smokeBlocks());
    first.Store(4 * at, 0);
    second.Store(4 * at, 0);
    ahead.Store(4 * at, 1);
    reaches.Store2(PH_REACH_BYTES * at, 0);
}

#elif defined(PH_BLOCKS_WIPE_MARKS)

RWByteAddressBuffer marks : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    if (all(block < smokeBlocks()))
        marks.Store(4 * inRow(block, smokeBlocks()), 0);
}

#elif defined(PH_BLOCKS_REACH)

Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
RWByteAddressBuffer reaches : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    if (any(block >= smokeBlocks()))
        return;
    // With the far side of the last cells.
    const uint3 from = block * kSmokeBlock;
    const uint3 to = min(from + kSmokeBlock, flowCells);
    float most = 0.0;
    float warmest = 0.0;
    uint3 at;
    for (at.z = from.z; at.z <= to.z; ++at.z)
        for (at.y = from.y; at.y <= to.y; ++at.y)
            for (at.x = from.x; at.x <= to.x; ++at.x) {
                const float4 here = abs(flowMap.Load(int4(at, 0)));
                most = max(most, max(here.x, max(here.y, here.z)));
                warmest = max(warmest, here.w);
            }
    reaches.Store2(PH_REACH_BYTES * inRow(block, smokeBlocks()),
                   asuint(float2(most * timeStep / cellSize, warmest)));
}

#elif defined(PH_BLOCKS_FINISH)

// As many groups as there are blocks on the list, times each of two numbers.

cbuffer Finish : register(b0, space2)
{
    uint firstEach;
    uint secondEach;
    uint unusedFinishX;
    uint unusedFinishY;
};

RWByteAddressBuffer counter : register(u0, space1);
RWByteAddressBuffer list : register(u1, space1);
RWByteAddressBuffer arguments : register(u2, space1);

// volume_cells.hlsli's.
static const uint kRow = 32768;

uint3 groupsOf(uint count)
{
    return count <= kRow ? uint3(count, 1, 1) : uint3(kRow, (count + kRow - 1) / kRow, 1);
}

[numthreads(1, 1, 1)]
void main()
{
    const uint count = counter.Load(0);
    counter.Store(0, 0);
    list.Store(0, count);
    arguments.Store3(0, groupsOf(count * firstEach));
    arguments.Store3(12, groupsOf(count * secondEach));
}

#elif defined(PH_BLOCKS_AIR)

// Of the air, the blocks with something in them, one further with pressure, and
// one more where it may come and go. In one that was worked out and is no more
// it is still again: that is written in each of the two steps after, by when
// every texture had its turn.

ByteAddressBuffer contents : register(t0, space0);
RWByteAddressBuffer ages : register(u0, space1);
RWByteAddressBuffer list : register(u1, space1);
RWByteAddressBuffer counter : register(u2, space1);

// In any order: it makes no difference to how fast they are read.
void add(uint entry)
{
    uint at;
    counter.InterlockedAdd(0, 1, at);
    list.Store(4 + 4 * at, entry);
}

// Blocks with pressure round one with something in it.
static const int kRound = 1;

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    const uint3 blocks = airBlocks();
    if (any(block >= blocks))
        return;
    uint what = isSparse ? 0 : kThere | kInner;
    if (isSparse) {
        const int3 first = max(int3(block) - kRound - 1, 0);
        const int3 last = min(int3(block) + kRound + 1, int3(blocks) - 1);
        int3 at;
        for (at.z = first.z; at.z <= last.z; ++at.z)
            for (at.y = first.y; at.y <= last.y; ++at.y)
                for (at.x = first.x; at.x <= last.x; ++at.x) {
                    if (contents.Load(4 * inRow(uint3(at), blocks)) == 0)
                        continue;
                    what |= kThere;
                    if (all(abs(at - int3(block)) <= kRound))
                        what |= kInner;
                }
    }
    const uint here = 4 * inRow(block, blocks);
    const uint age = ages.Load(here);
    if (what != 0)
        ages.Store(here, 3);
    else if (age > 0)
        ages.Store(here, age - 1);
    if (what != 0 || age >= 2)
        add(packed(block, what));
}

#elif defined(PH_BLOCKS_CONTENTS) || defined(PH_BLOCKS_SMOKE)

// Of those that are filled from elsewhere: where there is some now, where the
// air may take it, and where sources are.

ByteAddressBuffer filled : register(t0, space0);
ByteAddressBuffer reaches : register(t1, space0);
ByteAddressBuffer marks : register(t2, space0); // a bit for each scattered source
ByteAddressBuffer fields : register(t3, space0);
#include "distance_field.hlsli"
#include "volume_sources.hlsli"

cbuffer Wanted : register(b2, space2)
{
    uint way;       // one of those below
    uint markMask;  // of `marks`, those that count
    uint hasShapes; // whether the sources with a shape do
    uint unusedWanted;
};
static const uint kCarried = 0; // wherever the air takes it
static const uint kBeside = 1;  // and one further than it is
static const uint kAsItIs = 2;

bool isMarked(uint3 block)
{
    return (marks.Load(4 * inRow(block, smokeBlocks())) & markMask) != 0;
}

// Whether a source may reach into the cube from `low`, of `size` cells each way.
bool meetsShape(float3 low, float size)
{
    if (!hasShapes)
        return false;
    const float4 middle = float4(metresAt(low + 0.5 * size), 1.0);
    for (uint i = 0; i < sourceCount; ++i) {
        const Source source = sources[i];
        const float3 p = float3(dot(source.rows[0], middle), dot(source.rows[1], middle),
                                dot(source.rows[2], middle));
        // From the middle to a corner, as the source measures it, at most.
        const float far = 0.5 * size * cellSize *
                          length(float3(dot(abs(source.rows[0].xyz), 1.0),
                                        dot(abs(source.rows[1].xyz), 1.0),
                                        dot(abs(source.rows[2].xyz), 1.0)));
        const float least = min(source.halfSize.x, min(source.halfSize.y, source.halfSize.z));
        float away;
        if (source.shape > 1.5) {
            // Between its corners a field may rise a little faster than one goes.
            away = fieldAt(source.field, p).least - 0.75 * far;
        } else if (source.shape > 0.5) {
            const float3 q = abs(p) - source.halfSize;
            away = max(q.x, max(q.y, q.z));
        } else {
            away = (length(p / source.halfSize) - 1.0) * least;
        }
        if (away - far < 0.5 * max(source.softness * least, cellSize))
            return true;
    }
    return false;
}

#ifdef PH_BLOCKS_CONTENTS

RWByteAddressBuffer contents : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    if (any(block >= airBlocks()))
        return;
    bool isAnything = meetsShape(float3(block * kAirBlock), float(kAirBlock));
    for (uint i = 0; i < 8 && !isAnything; ++i) {
        const uint3 in_ = block * (kAirBlock / kSmokeBlock) + uint3(i & 1, (i >> 1) & 1, i >> 2);
        if (any(in_ >= smokeBlocks()))
            continue;
        const uint at = inRow(in_, smokeBlocks());
        isAnything = (filled.Load(4 * at) & 2) != 0 || isMarked(in_) ||
                     asfloat(reaches.Load(PH_REACH_BYTES * at + 4)) >= kLeastSeen;
    }
    contents.Store(4 * inRow(block, airBlocks()), isAnything ? 1 : 0);
}

#else

RWByteAddressBuffer stale : register(u0, space1); // what is there that is written over
RWByteAddressBuffer list : register(u1, space1);
RWByteAddressBuffer counter : register(u2, space1);

// In any order: it makes no difference to how fast they are read.
void add(uint entry)
{
    uint at;
    counter.InterlockedAdd(0, 1, at);
    list.Store(4 + 4 * at, entry);
}

// Blocks each way that are looked at: from further off, all may come.
static const int kFurthest = 6;

float fastest(int3 block, int round)
{
    const int3 first = max(block - round, 0);
    const int3 last = min(block + round, int3(smokeBlocks()) - 1);
    float most = 0.0;
    int3 at;
    for (at.z = first.z; at.z <= last.z; ++at.z)
        for (at.y = first.y; at.y <= last.y; ++at.y)
            for (at.x = first.x; at.x <= last.x; ++at.x)
                most = max(most, asfloat(reaches.Load(PH_REACH_BYTES *
                                                      inRow(uint3(at), smokeBlocks()))));
    return most;
}

// How many blocks one has to look at for what is `cells` away, and the one cell
// more that is mixed in.
int roundOf(float cells) { return int(ceil(min((cells + 1.0) / float(kSmokeBlock), 100.0))); }

bool mayCome(int3 block)
{
    int round = way == kAsItIs ? 0 : 1;
    if (way == kCarried) {
        // As cameFrom() has it: half the way by the air here, and then all of it
        // by the air there.
        float most = fastest(block, 1);
        const int half_way = roundOf(0.5 * most);
        if (half_way > kFurthest)
            return true;
        if (half_way > 1)
            most = fastest(block, half_way);
        round = roundOf(most);
        if (round > kFurthest)
            return true;
    }
    const int3 first = max(block - round, 0);
    const int3 last = min(block + round, int3(smokeBlocks()) - 1);
    int3 at;
    for (at.z = first.z; at.z <= last.z; ++at.z)
        for (at.y = first.y; at.y <= last.y; ++at.y)
            for (at.x = first.x; at.x <= last.x; ++at.x)
                if (filled.Load(4 * inRow(uint3(at), smokeBlocks())) != 0)
                    return true;
    return false;
}

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    if (any(block >= smokeBlocks()))
        return;
    const uint here = 4 * inRow(block, smokeBlocks());
    const bool isWanted = isMarked(block) || mayCome(int3(block)) ||
                          meetsShape(float3(block * kSmokeBlock), float(kSmokeBlock));
    const bool isStale = stale.Load(here) != 0;
    if (isStale)
        stale.Store(here, 0);
    if (isWanted || isStale)
        add(packed(block, isWanted ? kThere : 0));
}

#endif
#endif
