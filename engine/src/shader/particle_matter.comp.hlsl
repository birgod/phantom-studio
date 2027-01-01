// What makes sand, snow, mud or jelly of particles (PhMatterSolver), after each
// step has told how fast they would go by themselves: the material point
// method, moving least squares (Hu et al. 2018). Each gives a grid its speed
// and what it is pressed by, the grid works out what comes of that and of what
// it runs into, and each takes it from there again. What they give is in whole
// numbers, which come to the same in whatever order the GPU adds them up.
//
// The grid is there only where they are: blocks of 4 nodes each way, found by a
// hash of where they lie. There are two, by turns, for one to be cleared and
// claimed anew while the other is in use. A step is so many parts, each:
//   PH_MATTER_GIVE   the particles to the nodes
//   PH_MATTER_GRID   the nodes by themselves
//   PH_MATTER_CLEAR  the other grid's, of the part before
//   PH_MATTER_TAKE   the nodes to the particles, which claim their next blocks
// and before the first PH_MATTER_CLAIM; PH_MATTER_WIPE makes a new grid.
//
// A particle's own 80 bytes: how it is stretched (the left Cauchy-Green tensor:
// xx yy zz, xy yz zx), what it keeps of the past, one unused; what it gives
// beside its speed, the more the further a node lies each way (nine); and how
// much faster the step makes it in each part (three).

cbuffer Params : register(b0, space2)
{
    // x: the slot of the oldest alive; y: slots; z: how many; w: the seed.
    uint4 range;
    // x: the table's entries, less one; y: which matter (PhParticleMatter);
    // z: how many things they run into; w: they die of it.
    uint4 sizes;
    // x: from node to node; y: a part in seconds; z: the step in seconds; w: how
    // many of them in a cube of nodes at rest.
    float4 lengths;
    // x: how much of the step is over in the middle of this part; y: parts;
    // z: it is the last of them; w: how far off what they run into holds a
    // node, in metres.
    float4 timing;
    // Of the square of a speed: x: lambda; y: mu; z: the most either may grow
    // by; w: of mud, what it bears, and of jelly how fast it comes to rest: mu
    // by seconds.
    float4 strength;
    // x: of sand, how steep it lies; y: how far it may be drawn apart; z: of
    // snow, how far it is pressed before it gives; w: how much harder it gets.
    float4 giving;
    // x: where in the colliders' frame the part ends; y: how much of it goes by
    // a second; z: a particle's radius, of its size; w: friction.
    float4 meeting;
    // As the step's.
    uint4 trail;
    // xyz: the block they are about.
    int4 about;
};

static const uint kFree = 0;
static const uint kNoBlock = 0xffffffff;
static const int kTries = 32;
// What one counts to a node, and what it gives it as a part of a node a part.
static const float kOne = 524288.0;

static const uint kSand = 2, kSnow = 3, kMud = 4, kJelly = 5;

#include "particle_hash.hlsli"

// Blocks so many apart that they go by one key are one. That which would be
// kFree has no room, and is a long way off.
uint keyOf(int3 block)
{
    const uint3 b = (uint3)block;
    return ((b.x & 2047) | ((b.y & 1023) << 11) | ((b.z & 2047) << 21)) ^ 0x5a5a5a5au;
}

// Where the middle of its three nodes each way begins.
int3 firstNodeOf(float3 position)
{
    return (int3)floor(clamp(position / lengths.x, -1e8, 1e8) - 0.5);
}

uint nodeAt(uint block, int3 node)
{
    const uint3 in4 = (uint3)node & 3;
    return (block * 64 + in4.x + in4.y * 4 + in4.z * 16) * 16;
}

// How much one counts to each of its three nodes.
void weightsOf(float3 position, int3 first, out float3 weights[3])
{
    const float3 at = position / lengths.x - float3(first);
    weights[0] = 0.5 * (1.5 - at) * (1.5 - at);
    weights[1] = 0.75 - (at - 1.0) * (at - 1.0);
    weights[2] = 0.5 * (at - 0.5) * (at - 0.5);
}

// How much of the step one waits that is born in the middle of it.
bool isOnItsWay(float age)
{
    return age >= lengths.z || timing.x >= 1.0 - age / lengths.z;
}

#if defined(PH_MATTER_GIVE) || defined(PH_MATTER_TAKE)
ByteAddressBuffer table : register(t0, space0);

uint blockOf(int3 block)
{
    const uint key = keyOf(block);
    uint slot = pcg(key) & sizes.x;
    for (int i = 0; i < kTries; ++i) {
        const uint held = table.Load(slot * 4);
        if (held == kFree)
            return kNoBlock;
        if (held == key)
            return slot;
        slot = (slot + 1) & sizes.x;
    }
    return kNoBlock;
}

// The up to eight its nodes are in. False when one of them found no room: it
// goes by itself then.
bool blocksOf(int3 first, out uint blocks[8])
{
    const int3 low = first >> 2, more = ((first + 2) >> 2) - low;
    bool all_ = true;
    for (int i = 0; i < 8; ++i) {
        const int3 at = int3(i & 1, (i >> 1) & 1, i >> 2);
        blocks[i] = kNoBlock;
        if (any(at > more))
            continue;
        blocks[i] = blockOf(low + at);
        all_ = all_ && blocks[i] != kNoBlock;
    }
    return all_;
}

uint blockIn(uint blocks[8], int3 first, int3 node)
{
    const int3 at = (node >> 2) - (first >> 2);
    return blocks[at.x + at.y * 2 + at.z * 4];
}
#endif

#if defined(PH_MATTER_CLAIM) || defined(PH_MATTER_TAKE)
#ifdef PH_MATTER_CLAIM
RWByteAddressBuffer particles : register(u0, space1);
RWByteAddressBuffer matter : register(u1, space1);
RWByteAddressBuffer nextTable : register(u2, space1);
RWByteAddressBuffer nextList : register(u3, space1);
RWByteAddressBuffer nextCount : register(u4, space1);
#else
RWByteAddressBuffer particles : register(u0, space1);
RWByteAddressBuffer matter : register(u1, space1);
RWByteAddressBuffer trails : register(u2, space1);
RWByteAddressBuffer nextTable : register(u3, space1);
RWByteAddressBuffer nextList : register(u4, space1);
RWByteAddressBuffer nextCount : register(u5, space1);
// particle_notes.hlsli, by the slot: the step has written what it knew.
RWByteAddressBuffer notes : register(u6, space1);
#endif

void claim(int3 block)
{
    const uint key = keyOf(block);
    if (key == kFree)
        return;
    uint slot = pcg(key) & sizes.x;
    for (int i = 0; i < kTries; ++i) {
        uint held = nextTable.Load(slot * 4);
        if (held == kFree) {
            nextTable.InterlockedCompareExchange(slot * 4, kFree, key, held);
            if (held == kFree) {
                uint at;
                nextCount.InterlockedAdd(0, 1, at);
                nextList.Store(at * 4, slot);
                return;
            }
        }
        if (held == key)
            return;
        slot = (slot + 1) & sizes.x;
    }
}

void claimFor(float3 position)
{
    const int3 first = firstNodeOf(position);
    const int3 low = first >> 2, more = ((first + 2) >> 2) - low;
    for (int i = 0; i < 8; ++i) {
        const int3 at = int3(i & 1, (i >> 1) & 1, i >> 2);
        if (all(at <= more))
            claim(low + at);
    }
}
#endif

// ── Before the first part ────────────────────────────────────────────────────
#if defined(PH_MATTER_CLAIM)
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= range.z)
        return;
    const uint slot = (range.x + id.x) % range.y;
    const uint at = slot * 48, own = slot * 80;
    float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    if (positionAge.w >= velocityLife.w)
        return;
    if (positionAge.w <= 1.01 * lengths.z) {
        // In its first step. Those born in one place would never come apart.
        Random random = randomOf(particles.Load(at + 36), range.w, 5);
        const float3 off = float3(next(random), next(random), next(random)) - 0.5;
        positionAge.xyz += off * (0.1 * lengths.x);
        particles.Store3(at, asuint(positionAge.xyz));
        matter.Store4(own, asuint(float4(1, 1, 1, 0)));
        matter.Store4(own + 16, 0);
        matter.Store4(own + 32, 0);
        matter.Store4(own + 48, 0);
        matter.Store4(own + 64, 0);
    } else {
        // What the step made it gain it is to gain little by little.
        const float3 before = asfloat(matter.Load3(own + 68));
        matter.Store3(own + 68, asuint((velocityLife.xyz - before) / timing.y));
        particles.Store3(at + 16, asuint(before));
    }
    claimFor(positionAge.xyz);
}

// ── To the nodes ─────────────────────────────────────────────────────────────
#elif defined(PH_MATTER_GIVE)
ByteAddressBuffer particles : register(t1, space0);
ByteAddressBuffer matter : register(t2, space0);
// By where they were as the step began (PhPointGrid).
ByteAddressBuffer order : register(t3, space0);
RWByteAddressBuffer nodes : register(u0, space1);
// Of the grid after the next.
RWByteAddressBuffer laterCount : register(u1, space1);

// What a group of them gives to the nodes round it, added up before the others
// see it: to add to a node all may add to is what takes the time.
static const int3 kAround = int3(8, 8, 5);
static const uint kAroundCount = 320;
groupshared int sums[kAroundCount * 4];

void give(int3 node, int4 whole)
{
    const uint block = blockOf(node >> 2);
    if (block == kNoBlock)
        return;
    const uint to = nodeAt(block, node);
    nodes.InterlockedAdd(to, asuint(whole.x));
    nodes.InterlockedAdd(to + 4, asuint(whole.y));
    nodes.InterlockedAdd(to + 8, asuint(whole.z));
    nodes.InterlockedAdd(to + 12, asuint(whole.w));
}

static const uint kNobody = 0xffffffff;

// The slot of the `i`th in that order, of which not all may be there.
uint slotOf(uint i)
{
    const uint which = i < range.z ? order.Load(i * 32 + 12) : kNobody;
    return which == kNobody ? which : (range.x + which) % range.y;
}

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    if (group.x == 0 && thread.x == 0)
        laterCount.Store(0, 0);
    uint own;
    for (own = thread.x; own < kAroundCount * 4; own += 64)
        sums[own] = 0;
    // They lie in rows of four cells, and one row after another.
    int3 low = 0;
    const uint middle = slotOf(min(group.x * 64 + 32, range.z - 1));
    if (middle != kNobody) {
        low = firstNodeOf(asfloat(particles.Load3(middle * 48)));
        low = int3((low.x & ~3) - 1, low.y - 2, low.z - 1);
    }
    GroupMemoryBarrierWithGroupSync();

    const uint slot = slotOf(group.x * 64 + thread.x);
    if (slot != kNobody) {
        const uint at = slot * 48;
        const uint matterAt = slot * 80;
        const float4 positionAge = asfloat(particles.Load4(at));
        const float4 velocityLife = asfloat(particles.Load4(at + 16));
        if (positionAge.w < velocityLife.w && isOnItsWay(positionAge.w)) {
            const float3 position = positionAge.xyz;
            const int3 first = firstNodeOf(position);
            const float3 velocity = velocityLife.xyz + asfloat(matter.Load3(matterAt + 68));
            const float3x3 more =
                float3x3(asfloat(matter.Load3(matterAt + 32)), asfloat(matter.Load3(matterAt + 44)),
                         asfloat(matter.Load3(matterAt + 56)));
            float3 weights[3];
            weightsOf(position, first, weights);
            const float pace = lengths.y / lengths.x;
            const int3 in_ = first - low;
            const bool near = all(in_ >= 0) && all(in_ + 2 < kAround);
            for (int i = 0; i < 27; ++i) {
                const int3 k = int3(i % 3, i / 3 % 3, i / 9);
                const int3 node = first + k;
                const float weight = weights[k.x].x * weights[k.y].y * weights[k.z].z;
                const float3 off = float3(node) * lengths.x - position;
                const float3 gives =
                    clamp((velocity + mul(more, off)) * pace, -4.0, 4.0) * weight;
                const int4 whole = (int4)round(float4(gives, weight) * kOne);
                if (!near) {
                    give(node, whole);
                    continue;
                }
                const int3 n = in_ + k;
                const uint to = (uint)(n.x + kAround.x * (n.y + kAround.y * n.z)) * 4;
                InterlockedAdd(sums[to], whole.x);
                InterlockedAdd(sums[to + 1], whole.y);
                InterlockedAdd(sums[to + 2], whole.z);
                InterlockedAdd(sums[to + 3], whole.w);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    for (own = thread.x; own < kAroundCount; own += 64) {
        const int4 whole =
            int4(sums[own * 4], sums[own * 4 + 1], sums[own * 4 + 2], sums[own * 4 + 3]);
        if (any(whole != 0))
            give(low + int3(own % 8, own / 8 % 8, own / 64), whole);
    }
}

// ── The nodes ────────────────────────────────────────────────────────────────
#elif defined(PH_MATTER_GRID) || defined(PH_MATTER_TAKE)
#ifdef PH_MATTER_GRID
ByteAddressBuffer table : register(t0, space0);
ByteAddressBuffer list : register(t1, space0);
#else
ByteAddressBuffer nodes : register(t1, space0);
ByteAddressBuffer overLife : register(t4, space0);
#endif
ByteAddressBuffer colliders : register(t2, space0);
ByteAddressBuffer fields : register(t3, space0);
#include "particle_collide.hlsli"
#include "particle_notes.hlsli"

// Of a place that is `deep` in what they run into, or nearer to it than that:
// how it goes on. True when it is. `hit`: the way out, and how fast it went in.
bool meet(uint i, float deep, float3 position, inout float3 velocity, out float3 out_,
          out float4 hit)
{
    hit = 0.0;
    const uint at = i * 208;
    const float4 from = float4(position, 1.0);
    const float4 shape = asfloat(colliders.Load4(at + 192));
    const float3 place = along(mul(rowsAt(at), from), mul(rowsAt(at + 48), from), meeting.x);
    float least;
    const float4 surface = outOf((uint)shape.w, shape.xyz, place, least);
    out_ = position;
    if (surface.w >= deep)
        return false;
    const float3x4 before = rowsAt(at + 96), after = rowsAt(at + 144);
    const float4 met = float4(place + surface.xyz * (deep - surface.w), 1.0);
    const float3 placeBefore = mul(before, met), placeAfter = mul(after, met);
    out_ = along(placeBefore, placeAfter, meeting.x);
    const float3 carried = (placeAfter - placeBefore) * meeting.y;
    float3 way = mul((float3x3)after, surface.xyz);
    way /= max(length(way), 1e-12);
    const float3 seen = velocity - carried;
    const float into = -dot(seen, way);
    hit = float4(way, into);
    if (into > 0.0) {
        const float3 slide = seen + way * into;
        const float slip = length(slide);
        velocity = carried
            + (slip > 0.0 ? slide * max(1.0 - meeting.w * into / slip, 0.0) : 0.0);
    }
    return true;
}

#ifdef PH_MATTER_GRID
RWByteAddressBuffer nodes : register(u0, space1);

// Back from keyOf(): of those it may be the nearest to where they are about.
int3 placeOfKey(uint key)
{
    const uint bits = key ^ 0x5a5a5a5au;
    const int3 size = int3(2048, 1024, 2048);
    const int3 off = int3(bits & 2047, (bits >> 11) & 1023, bits >> 21) - about.xyz;
    return about.xyz + ((off + size / 2) & (size - 1)) - size / 2;
}

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    const uint slot = list.Load(group.x * 4);
    const uint at = (slot * 64 + thread.x) * 16;
    const int4 whole = asint(nodes.Load4(at));
    if (whole.w <= 0)
        return;
    float3 velocity = float3(whole.xyz) / (float)whole.w * (lengths.x / lengths.y);
    // Those that die of it are to get there.
    if (sizes.z != 0 && sizes.w == 0) {
        const int3 node = placeOfKey(table.Load(slot * 4)) * 4
            + int3(thread.x & 3, (thread.x >> 2) & 3, thread.x >> 4);
        const float3 position = float3(node) * lengths.x;
        float3 out_;
        float4 hit;
        for (uint i = 0; i < sizes.z; ++i)
            meet(i, timing.w, position, velocity, out_, hit);
    }
    nodes.Store4(at, asuint(float4(velocity, whole.w / kOne)));
}

// ── Back to the particles ────────────────────────────────────────────────────
#else

// No number, or an endless one: as its bits have it, for a compiler takes it
// that there are none.
bool isLost(float3 v)
{
    return any((asuint(v) & 0x7f800000) == 0x7f800000);
}

// Turns two axes of a symmetric tensor until what they have in common is gone.
void part(inout float p, inout float q, inout float pq, inout float rp, inout float rq,
          inout float3 axisP, inout float3 axisQ)
{
    if (abs(pq) < 1e-12)
        return;
    const float half_ = (q - p) / (2.0 * pq);
    const float t = (half_ >= 0.0 ? 1.0 : -1.0) / (abs(half_) + sqrt(half_ * half_ + 1.0));
    const float c = 1.0 / sqrt(t * t + 1.0), s = t * c;
    p -= t * pq;
    q += t * pq;
    pq = 0.0;
    const float2 r = float2(c * rp - s * rq, s * rp + c * rq);
    rp = r.x;
    rq = r.y;
    const float3 was = axisP;
    axisP = c * axisP - s * axisQ;
    axisQ = s * was + c * axisQ;
}

// `d`: xx yy zz, `o`: xy yz zx. The axes are the rows.
float3x3 axesOf(inout float3 d, float3 o)
{
    float3 x = float3(1, 0, 0), y = float3(0, 1, 0), z = float3(0, 0, 1);
    for (int i = 0; i < 4; ++i) {
        part(d.x, d.y, o.x, o.z, o.y, x, y);
        part(d.y, d.z, o.y, o.x, o.z, y, z);
        part(d.x, d.z, o.z, o.x, o.y, x, z);
    }
    return float3x3(x, y, z);
}

// How far it is stretched along each axis, as logarithms, by what its matter
// bears. `past`: of sand how much looser it lies than it might, of snow how
// much it was pressed. Gives what it is pressed by, along each.
float3 bear(inout float3 strain, inout float past, float crowd)
{
    const uint kind = sizes.y;
    float harder = 1.0;
    if (kind == kSnow) {
        const float3 kept = clamp(strain, -giving.z, giving.y);
        past += dot(strain - kept, 1.0);
        past = clamp(past, -1.0, 1.0);
        strain = kept;
        harder = clamp(exp(-giving.w * past), 0.02, strength.z);
    } else if (kind == kSand || kind == kMud) {
        float sum = dot(strain, 1.0);
        float3 off = strain - sum / 3.0;
        const float much = length(off);
        if (kind == kSand) {
            sum += past;
            past = 0.0;
            if (sum >= giving.y) {
                // Nothing holds it. What it went apart it comes together again
                // before it is pressed.
                past = clamp(sum - giving.y, 0.0, 1.0);
                strain = giving.y / 3.0;
                sum = giving.y;
                off = 0.0;
            } else {
                const float bears = giving.x * (giving.y - sum)
                    * (3.0 * strength.x + 2.0 * strength.y) / (2.0 * strength.y);
                if (much > bears)
                    off *= bears / much;
            }
        } else {
            sum = min(sum, giving.y);
            const float bears = strength.w / (2.0 * strength.y);
            if (much > bears)
                off *= bears / much;
        }
        strain = off + sum / 3.0;
    }
    // More of them in a place than there is room for.
    const float over = crowd > 1.25 ? max(log(1.25 / crowd), sizes.y == kSnow ? -0.1 : -0.01) : 0.0;
    const float sum = dot(strain, 1.0);
    if (over < min(sum, 0.0)) {
        strain += (over - sum) / 3.0;
        past = kind == kSand ? 0.0 : past;
    }
    return harder * (2.0 * strength.y * strain + strength.x * dot(strain, 1.0));
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= range.z)
        return;
    const uint slot = (range.x + id.x) % range.y;
    const uint at = slot * 48, own = slot * 80;
    const float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    if (positionAge.w >= velocityLife.w)
        return;
    const bool last = timing.z != 0.0;
    float3 position = positionAge.xyz;
    float3 velocity = velocityLife.xyz;
    if (isOnItsWay(positionAge.w)) {
        const int3 first = firstNodeOf(position);
        uint blocks[8];
        const bool together = blocksOf(first, blocks);
        float crowd = 0.0;
        float3x3 turns = 0.0;
        if (together) {
            float3 weights[3];
            weightsOf(position, first, weights);
            velocity = 0.0;
            for (int i = 0; i < 27; ++i) {
                const int3 k = int3(i % 3, i / 3 % 3, i / 9);
                const int3 node = first + k;
                const float weight = weights[k.x].x * weights[k.y].y * weights[k.z].z;
                const float3 off = float3(node) * lengths.x - position;
                const float4 held =
                    asfloat(nodes.Load4(nodeAt(blockIn(blocks, first, node), node)));
                velocity += held.xyz * weight;
                crowd += held.w * weight;
                turns[0] += held.x * weight * off;
                turns[1] += held.y * weight * off;
                turns[2] += held.z * weight * off;
            }
            crowd /= lengths.w;
            turns *= 4.0 / (lengths.x * lengths.x);
        } else {
            velocity += asfloat(matter.Load3(own + 68));
        }
        position += velocity * lengths.y;
        // What they run into pushes them out where the nodes did not hold them,
        // and that presses them as well.
        float3x3 pressedIn = 0.0;
        if (sizes.z != 0) {
            const float u = saturate(positionAge.w / velocityLife.w) * 63.0;
            const uint entry = min((uint)u, 62u);
            const float radius = asfloat(particles.Load(at + 32)) * meeting.z
                * lerp(asfloat(overLife.Load(entry * 32 + 16)),
                       asfloat(overLife.Load(entry * 32 + 48)), u - entry);
            for (uint i = 0; i < sizes.z; ++i) {
                float3 out_;
                float4 hit;
                if (trail.z != 0 && notes.Load(slot * 4) == 0) {
                    // As fast as it came: the nodes may have held it already.
                    // Lying there it falls by a step's worth, which is no hit.
                    const float weight = length(asfloat(matter.Load3(own + 68))) * timing.y;
                    float3 came = velocityLife.xyz;
                    if (meet(i, sizes.w != 0 ? radius : max(radius, timing.w), position, came, out_, hit)
                        && (sizes.w != 0 || hit.w > 2.0 * weight))
                        notes.Store(slot * 4, noteOf(sizes.w != 0, hit.xyz));
                }
                if (!meet(i, radius, position, velocity, out_, hit))
                    continue;
                const float3 push = out_ - position;
                const float far = length(push);
                if (far > 0.0) {
                    const float3 by = push * (min(far / lengths.x, 0.25) / far);
                    const float3 way = push / far;
                    pressedIn += float3x3(by * way.x, by * way.y, by * way.z);
                }
                position = out_;
                if (sizes.w != 0) {
                    particles.Store(at + 12, asuint(max(positionAge.w, velocityLife.w)));
                    particles.Store3(at, asuint(position));
                    return;
                }
            }
        }
        if (together) {
            const float per = 4.0 / (lengths.x * lengths.x);
            const float3 d = asfloat(matter.Load3(own));
            const float3 o = asfloat(matter.Load3(own + 12));
            float past = asfloat(matter.Load(own + 24));
            const float3x3 was = float3x3(d.x, o.x, o.z, o.x, d.y, o.y, o.z, o.y, d.z);
            float3x3 bend = turns * lengths.y;
            // No further in one part than it can be told what it was.
            bend = clamp(bend, -0.5, 0.5);
            bend[0][0] += 1.0;
            bend[1][1] += 1.0;
            bend[2][2] += 1.0;
            bend -= pressedIn;
            float3x3 now = mul(mul(bend, was), transpose(bend));
            // Seven times as long is as far as any goes: what pulls it back
            // grows without end, and would throw it.
            now *= min(50.0 / max(now[0][0] + now[1][1] + now[2][2], 1e-6), 1.0);
            float3 stretched = float3(now[0][0], now[1][1], now[2][2]);
            float3x3 pressed;
            if (sizes.y == kJelly) {
                // Neo-Hookean: nothing is lost, and no axes are needed.
                const float volume = sqrt(clamp(determinant(now), 0.01, 100.0));
                pressed = strength.y * now;
                const float all_ = strength.x * log(volume) - strength.y;
                pressed[0][0] += all_;
                pressed[1][1] += all_;
                pressed[2][2] += all_;
                pressed += strength.w * (turns + transpose(turns));
                matter.Store3(own, asuint(stretched));
                matter.Store3(own + 12, asuint(float3(now[0][1], now[1][2], now[2][0])));
            } else {
                const float3x3 axes =
                    axesOf(stretched, float3(now[0][1], now[1][2], now[2][0]));
                float3 strain = 0.5 * log(clamp(stretched, 1e-4, 1e4));
                const float3 by = bear(strain, past, crowd);
                const float3 kept = exp(2.0 * strain);
                const float3x3 scaled = float3x3(axes[0] * kept.x, axes[1] * kept.y,
                                                 axes[2] * kept.z);
                const float3x3 held = mul(transpose(axes), scaled);
                matter.Store3(own, asuint(float3(held[0][0], held[1][1], held[2][2])));
                matter.Store3(own + 12, asuint(float3(held[0][1], held[1][2], held[2][0])));
                matter.Store(own + 24, asuint(past));
                pressed = mul(transpose(axes),
                              float3x3(axes[0] * by.x, axes[1] * by.y, axes[2] * by.z));
            }
            const float3x3 more = turns - pressed * (per * lengths.y);
            matter.Store3(own + 32, asuint(more[0]));
            matter.Store3(own + 44, asuint(more[1]));
            matter.Store3(own + 56, asuint(more[2]));
            if (isLost(stretched) || isLost(more[0]) || isLost(more[1]) || isLost(more[2])) {
                // As one just born, rather than that it takes all others along.
                matter.Store4(own, asuint(float4(1, 1, 1, 0)));
                matter.Store4(own + 16, 0);
                matter.Store4(own + 32, 0);
                matter.Store4(own + 48, 0);
                matter.Store(own + 64, 0);
            }
        }
        particles.Store3(at, asuint(position));
        particles.Store3(at + 16, asuint(velocity));
    }
    if (last) {
        matter.Store3(own + 68, asuint(velocity));
        if (trail.y < trail.x)
            trails.Store3((slot * trail.x + trail.y) * 12, asuint(position));
    } else {
        claimFor(position);
    }
}
#endif

// ── A grid to be used again ──────────────────────────────────────────────────
#elif defined(PH_MATTER_CLEAR)
ByteAddressBuffer list : register(t0, space0);
RWByteAddressBuffer nodes : register(u0, space1);
RWByteAddressBuffer table : register(u1, space1);

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    const uint slot = list.Load(group.x * 4);
    nodes.Store4((slot * 64 + thread.x) * 16, 0);
    if (thread.x == 0)
        table.Store(slot * 4, kFree);
}

#elif defined(PH_MATTER_WIPE)
RWByteAddressBuffer nodes : register(u0, space1);
RWByteAddressBuffer table : register(u1, space1);

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    const uint slot = group.x + group.y * 1024;
    nodes.Store4((slot * 64 + thread.x) * 16, 0);
    if (thread.x == 0)
        table.Store(slot * 4, kFree);
}
#endif
