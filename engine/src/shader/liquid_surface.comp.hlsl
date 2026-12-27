// The surface of a liquid that is particles (PhLiquidSurface): one mesh round
// them all, made anew for every moment drawn.
//
// Space is a grid of blocks of 4 x 4 x 4 cells, of which only those near a
// particle are there: PH_SURFACE_MARK sets a bit for each, and tally.comp.hlsl
// makes a list of them. How far each corner in them is from where the particles
// near it are on the average is how far it is from the surface
// (PH_SURFACE_LEVEL; Zhu & Bridson 2005), and that is evened out (PH_SURFACE_SMOOTH): a second pass gives back what the
// first took of all that is large. A drop by itself is left as it is.
//
// Each cell the surface goes through has a vertex in the middle of where it
// does, and each edge of the grid it crosses a face between the four cells
// round that (surface nets): PH_SURFACE_COUNT counts both, and once it is added
// up where those of each block begin, PH_SURFACE_VERTICES and PH_SURFACE_FACES
// write them down.
//
// Lengths are in cells but where it says so.

#if defined(PH_SURFACE_CLEAR)
RWByteAddressBuffer marks : register(u0, space1);
RWByteAddressBuffer faces : register(u1, space1);
RWByteAddressBuffer met : register(u2, space1);
#elif defined(PH_SURFACE_MARK)
ByteAddressBuffer points : register(t0, space0);
RWByteAddressBuffer marks : register(u0, space1);
#elif defined(PH_SURFACE_LEVEL)
#define PH_GRID_POINTS t0
#define PH_GRID_PLACES t1
#include "point_grid.hlsli"
ByteAddressBuffer places : register(t2, space0);
RWByteAddressBuffer result : register(u0, space1);
#else
ByteAddressBuffer places : register(t0, space0);
ByteAddressBuffer marks : register(t1, space0);
ByteAddressBuffer begins : register(t2, space0);
ByteAddressBuffer levels : register(t3, space0);
RWByteAddressBuffer result : register(u0, space1);
#if defined(PH_SURFACE_COUNT)
RWByteAddressBuffer met : register(u1, space1);
// Of each block, a bit for each cell that has a vertex.
RWByteAddressBuffer cells : register(u2, space1);
#elif !defined(PH_SURFACE_SMOOTH)
ByteAddressBuffer cells : register(t4, space0);
ByteAddressBuffer vertexBegins : register(t5, space0);
#ifdef PH_SURFACE_FACES
ByteAddressBuffer faceBegins : register(t6, space0);
ByteAddressBuffer vertices : register(t7, space0);
#endif
#endif
#endif

cbuffer Params : register(b0, space2)
{
    // xyz: the corner in the middle of the grid, w: a cell, in metres.
    float4 grid;
    // x: how far a particle is felt; y: from how far away the surface goes
    // round one that is alone; z: it gives back; w: and how far from the nearest
    // it is at most.
    float4 shape;
    // x: points; y: vertices there is room for; z: blocks; w: faces.
    uint4 counts;
    // x: the places of the points' grid, less one; y: how wide its cubes are, a
    // float: to the bit what it was made with, or one on a side is in neither.
    uint4 finding;
};

static const int kBlocks = 256; // each way
static const uint kNone = 0xffffffff;
// No corner is said to be further from the surface: where there is no block they
// are all that far, and it is a little less than where the last ones end.
static const float kFar = 1.5;
// A particle's weight, and how far away it is as a part of `shape.x`, are added
// up as whole numbers, for no order to matter.
static const float kWhole = 16384.0;

// Where a point is in the grid, from its first corner on.
float3 gridOf(float3 position)
{
    return (position - grid.xyz) / grid.w + kBlocks * 2.0;
}

int3 cornerOf(uint thread)
{
    return int3(thread & 3, (thread >> 2) & 3, thread >> 4);
}

uint indexOf(int3 block)
{
    return (uint)block.x | ((uint)block.y << 8) | ((uint)block.z << 16);
}

int3 blockOf(uint index)
{
    return int3(index & 255, (index >> 8) & 255, index >> 16);
}

#ifdef PH_SURFACE_MARK
// The position and whether it is there (points.hlsli).
bool pointAt(uint i, out float3 at)
{
    const float4 first = asfloat(points.Load4(i * 80));
    at = gridOf(first.xyz);
    return first.w > 0.0 && all(abs(at) < 1e6);
}
#endif

#if defined(PH_SURFACE_MARK) || defined(PH_SURFACE_LEVEL)
// The square of how far a point is from the corners of a block.
float awayFrom(float3 at, int3 block)
{
    const float3 low = block * 4.0;
    const float3 off = max(max(low - at, at - (low + 3.0)), 0.0);
    return dot(off, off);
}
#endif

#ifdef PH_SURFACE_LEVEL
// The particles any corner of the block feels, from its first corner on. More
// than there is room for are never near enough.
static const uint kMostNear = 1024;
groupshared float3 near[kMostNear];
groupshared uint nearCount;

void findNear(int3 block, uint thread)
{
    if (thread == 0)
        nearCount = 0;
    GroupMemoryBarrierWithGroupSync();
    const float side = asfloat(finding.y);
    const float3 corner = grid.xyz + (block * 4.0 - kBlocks * 2.0) * grid.w;
    const int3 low = cubeOf(corner - side, side);
    const int3 many = cubeOf(corner + 3.0 * grid.w + side, side) - low + 1;
    for (uint i = thread; i < (uint)(many.x * many.y * many.z); i += 64) {
        // The first of the 27 round the one after it.
        const int3 at = low + int3(i % many.x, i / many.x % many.y, i / (many.x * many.y));
        const Cube cube = cubeRound(at + 1, 0, finding.x);
        for (uint j = 0; j < cube.count; ++j) {
            Neighbour other;
            uint unused;
            if (!neighbourIn(cube, j, side, other, unused))
                continue;
            const float3 place = gridOf(other.position);
            if (awayFrom(place, block) >= shape.x * shape.x)
                continue;
            uint slot;
            InterlockedAdd(nearCount, 1u, slot);
            if (slot < kMostNear)
                near[slot] = place - block * 4;
        }
    }
    GroupMemoryBarrierWithGroupSync();
}
#endif

#if !defined(PH_SURFACE_CLEAR) && !defined(PH_SURFACE_MARK) && !defined(PH_SURFACE_LEVEL)
// Which of those that are there a block is.
uint slotOf(int3 block)
{
    if (any(block < 0) || any(block >= kBlocks))
        return kNone;
    const uint index = indexOf(block);
    const uint word = marks.Load((index >> 5) * 4);
    const uint bit = 1u << (index & 31);
    if ((word & bit) == 0)
        return kNone;
    const uint slot = begins.Load((index >> 5) * 4) + countbits(word & (bit - 1));
    return slot < counts.z ? slot : kNone;
}
#endif

#if defined(PH_SURFACE_SMOOTH) || defined(PH_SURFACE_COUNT) || \
    defined(PH_SURFACE_VERTICES) || defined(PH_SURFACE_FACES)
// The corners of a block, and one more on every side.
groupshared uint around[27];
groupshared float window[216];

float levelAt(int3 corner)
{
    return window[(corner.x + 1) + (corner.y + 1) * 6 + (corner.z + 1) * 36];
}

int3 lookUp(uint slot, uint thread)
{
    const int3 block = blockOf(places.Load(slot * 4));
    if (thread < 27)
        around[thread] = slotOf(block + int3(thread % 3, thread / 3 % 3, thread / 9) - 1);
    GroupMemoryBarrierWithGroupSync();
    for (uint i = thread; i < 216; i += 64) {
        const int3 corner = int3(i % 6, i / 6 % 6, i / 36) - 1;
        const int3 of = (corner >> 2) + 1;
        const int3 in4 = corner & 3;
        const uint there = around[of.x + of.y * 3 + of.z * 9];
        // Where there is no block, there is no particle near.
        window[i] = there == kNone
            ? kFar
            : f16tof32(levels.Load((there * 64 + in4.x + in4.y * 4 + in4.z * 16) * 4));
    }
    GroupMemoryBarrierWithGroupSync();
    return block;
}
#endif

#if defined(PH_SURFACE_COUNT) || defined(PH_SURFACE_VERTICES) || defined(PH_SURFACE_FACES)
static const int3 kAlong[3] = {int3(1, 0, 0), int3(0, 1, 0), int3(0, 0, 1)};

groupshared uint crossed[64];
// Faces, vertices, and the two words of `cells`.
groupshared uint total[4];

// Of the three edges that go up from a corner, a bit for each the surface
// crosses.
uint crossingsOf(int3 corner)
{
    const bool inside = levelAt(corner) < 0.0;
    uint crossings = 0;
    for (uint a = 0; a < 3; ++a)
        if ((levelAt(corner + kAlong[a]) < 0.0) != inside)
            crossings |= 1u << a;
    return crossings;
}
#endif

#if defined(PH_SURFACE_VERTICES) || defined(PH_SURFACE_FACES)
// Which of all vertices is a cell's, by its block and its place in that.
uint numberOf(uint slot, uint cell)
{
    if (slot == kNone)
        return kNone;
    const uint2 bits = cells.Load2(slot * 8);
    const uint bit = 1u << (cell & 31);
    const uint word = cell < 32 ? bits.x : bits.y;
    if ((word & bit) == 0)
        return kNone;
    const uint number = vertexBegins.Load(slot * 4) + countbits(word & (bit - 1)) +
                        (cell < 32 ? 0 : countbits(bits.x));
    return number < counts.y ? number : kNone;
}
#endif

#ifdef PH_SURFACE_FACES
// Of one that may be in a block beside this.
uint numberAt(int3 cell)
{
    const int3 of = (cell >> 2) + 1, in4 = cell & 3;
    return numberOf(around[of.x + of.y * 3 + of.z * 9], in4.x + in4.y * 4 + in4.z * 16);
}
float3 placeOf(uint number)
{
    return asfloat(vertices.Load3(number * 48));
}
#endif

#ifdef PH_SURFACE_VERTICES
struct Vertex
{
    float3 at; // from the first corner of the block
    float3 normal;
};

// Within a cell, by its corners.
float levelIn(float v[8], float3 p)
{
    return lerp(lerp(lerp(v[0], v[1], p.x), lerp(v[2], v[3], p.x), p.y),
                lerp(lerp(v[4], v[5], p.x), lerp(v[6], v[7], p.x), p.y), p.z);
}
float3 slopeIn(float v[8], float3 p)
{
    return float3(
        lerp(lerp(v[1] - v[0], v[3] - v[2], p.y), lerp(v[5] - v[4], v[7] - v[6], p.y), p.z),
        lerp(lerp(v[2] - v[0], v[3] - v[1], p.x), lerp(v[6] - v[4], v[7] - v[5], p.x), p.z),
        lerp(lerp(v[4] - v[0], v[5] - v[1], p.x), lerp(v[6] - v[2], v[7] - v[3], p.x), p.y));
}

// Of a cell the surface goes through.
Vertex vertexOf(int3 cell)
{
    float v[8];
    uint i;
    for (i = 0; i < 8; ++i)
        v[i] = levelAt(cell + int3(i & 1, (i >> 1) & 1, i >> 2));
    float3 sum = 0.0;
    float crossings = 0.0;
    for (uint a = 0; a < 3; ++a)
        for (i = 0; i < 8; ++i) {
            const uint other = i | (1u << a);
            if (other == i || (v[i] < 0.0) == (v[other] < 0.0))
                continue;
            sum += float3(i & 1, (i >> 1) & 1, i >> 2) +
                   kAlong[a] * (v[i] / (v[i] - v[other]));
            crossings += 1.0;
        }
    // The middle is inside of where it is bent: from there to the surface.
    float3 p = sum / max(crossings, 1.0);
    float3 slope = slopeIn(v, p);
    p = saturate(p - levelIn(v, p) * slope / max(dot(slope, slope), 0.1));
    slope = slopeIn(v, p);
    Vertex made;
    made.at = cell + p;
    made.normal = dot(slope, slope) > 1e-12 ? normalize(slope) : float3(0.0, 1.0, 0.0);
    return made;
}
#endif

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
#if defined(PH_SURFACE_CLEAR)
    for (uint i = 0; i < 4; ++i) {
        marks.Store4(id.x * 64 + i * 16, uint4(0, 0, 0, 0));
        if (id.x * 16 < counts.z) {
            faces.Store4(id.x * 64 + i * 16, uint4(0, 0, 0, 0));
            met.Store4(id.x * 64 + i * 16, uint4(0, 0, 0, 0));
        }
    }

#elif defined(PH_SURFACE_MARK)
    float3 at;
    if (id.x >= counts.x || !pointAt(id.x, at))
        return;
    // Far enough beyond where the surface goes for all cells round an edge that
    // crosses it to be in a block.
    const float reach = shape.w + 2.0;
    const int3 low = max((int3)floor(at - reach) >> 2, 0);
    const int3 high = min((int3)ceil(at + reach) >> 2, kBlocks - 1);
    for (int z = low.z; z <= high.z; ++z)
        for (int y = low.y; y <= high.y; ++y)
            for (int x = low.x; x <= high.x; ++x) {
                if (awayFrom(at, int3(x, y, z)) > reach * reach)
                    continue;
                const uint index = indexOf(int3(x, y, z));
                const uint bit = 1u << (index & 31);
                if ((marks.Load((index >> 5) * 4) & bit) == 0)
                    marks.InterlockedOr((index >> 5) * 4, bit);
            }

#elif defined(PH_SURFACE_LEVEL)
    findNear(blockOf(places.Load(group.x * 4)), thread);
    const float3 corner = cornerOf(thread);
    uint weights = 0;
    int3 parts = 0;
    float closest = 1.0;
    for (uint i = 0; i < min(nearCount, kMostNear); ++i) {
        // As a part of how far one is felt.
        const float3 off = (near[i] - corner) / shape.x;
        const float left = 1.0 - dot(off, off);
        if (left <= 0.0)
            continue;
        const float weight = left * left * left * kWhole;
        weights += (uint)round(weight);
        parts += (int3)round(off * weight);
        closest = min(closest, length(off));
    }
    float level = kFar;
    float joined = 1.0;
    if (weights > 0) {
        // How many are felt, by the nearest: 1 of a drop by itself wherever
        // this is, 1.6 and more over still water.
        const float left = 1.0 - closest * closest;
        const float felt = weights / (kWhole * max(left * left * left, 1e-3));
        joined = saturate((felt - 1.0) / 0.6);
        // A small ball's faces are inside of it.
        const float radius = shape.y * lerp(1.1, 1.0, joined);
        level = length((float3)parts / weights) * shape.x - radius;
        // In the middle of a hollow, or halfway between two drops, they are on
        // the average, too, and none is near.
        level = min(max(level, closest * shape.x - shape.w), kFar);
    }
    result.Store(id.x * 4, f32tof16(level) | (f32tof16(joined) << 16));

#elif defined(PH_SURFACE_SMOOTH)
    lookUp(group.x, thread);
    const int3 corner = cornerOf(thread);
    float sum = 0.0;
    for (int i = 0; i < 27; ++i) {
        const int3 off = int3(i % 3, i / 3 % 3, i / 9) - 1;
        sum += levelAt(corner + off) / (float)(8u << (uint)dot(abs(off), 1));
    }
    const uint own = levels.Load(id.x * 4);
    const float level = levelAt(corner);
    const float evened = min(shape.z > 0.0 ? 2.0 * level - sum : sum, kFar);
    result.Store(id.x * 4, f32tof16(lerp(level, evened, f16tof32(own >> 16))) |
                               (own & 0xffff0000u));

#elif defined(PH_SURFACE_COUNT)
    if (thread == 0) {
        total[0] = 0;
        total[1] = 0;
        total[2] = 0;
        total[3] = 0;
    }
    lookUp(group.x, thread);
    const int3 corner = cornerOf(thread);
    InterlockedAdd(total[0], countbits(crossingsOf(corner)));
    uint inside = 0;
    for (int i = 0; i < 8; ++i)
        inside += levelAt(corner + int3(i & 1, (i >> 1) & 1, i >> 2)) < 0.0 ? 1 : 0;
    if (inside > 0 && inside < 8) {
        InterlockedAdd(total[1], 1u);
        InterlockedOr(total[2 + (thread >> 5)], 1u << (thread & 31));
    }
    GroupMemoryBarrierWithGroupSync();
    if (thread == 0) {
        result.Store(group.x * 4, total[0]);
        met.Store(group.x * 4, total[1]);
        cells.Store2(group.x * 8, uint2(total[2], total[3]));
    }

#elif defined(PH_SURFACE_VERTICES)
    const int3 block = lookUp(group.x, thread);
    const uint number = numberOf(group.x, thread);
    if (number == kNone)
        return;
    const Vertex made = vertexOf(cornerOf(thread));
    const float3 position =
        grid.xyz + ((float3)(block * 4 - kBlocks * 2) + made.at) * grid.w;
    const uint to = number * 48;
    result.Store3(to, asuint(position));
    result.Store3(to + 12, asuint(made.normal));
    result.Store4(to + 24, asuint(float4(1.0, 1.0, 1.0, 1.0)));
    result.Store2(to + 40, asuint(position.xz));

#elif defined(PH_SURFACE_FACES)
    lookUp(group.x, thread);
    const int3 corner = cornerOf(thread);
    const uint crossings = crossingsOf(corner);
    crossed[thread] = countbits(crossings);
    GroupMemoryBarrierWithGroupSync();
    uint face = faceBegins.Load(group.x * 4);
    for (uint i = 0; i < thread; ++i)
        face += crossed[i];
    for (uint a = 0; a < 3; ++a) {
        if ((crossings & (1u << a)) == 0)
            continue;
        if (face >= counts.w)
            return;
        // Round the edge as seen from its upper end, which is outside where its
        // lower one is not.
        const int3 b = kAlong[(a + 1) % 3], c = kAlong[(a + 2) % 3];
        const bool up = levelAt(corner) < 0.0;
        uint four[4];
        four[0] = numberAt(corner - b - c);
        four[1] = numberAt(up ? corner - c : corner - b);
        four[2] = numberAt(corner);
        four[3] = numberAt(up ? corner - b : corner - c);
        // Without one of them, for want of room, there is no face.
        if (any(uint4(four[0], four[1], four[2], four[3]) == kNone)) {
            result.Store3(face * 24, uint3(0, 0, 0));
            result.Store3(face * 24 + 12, uint3(0, 0, 0));
            ++face;
            continue;
        }
        // Cut in two along the shorter way across.
        const float3 one = placeOf(four[2]) - placeOf(four[0]);
        const float3 two = placeOf(four[3]) - placeOf(four[1]);
        const uint turn = dot(two, two) < dot(one, one) ? 1 : 0;
        const uint first = four[turn], across = four[turn + 2 & 3];
        result.Store3(face * 24, uint3(first, four[turn + 1], across));
        result.Store3(face * 24 + 12, uint3(first, across, four[turn + 3 & 3]));
        ++face;
    }
#endif
}
