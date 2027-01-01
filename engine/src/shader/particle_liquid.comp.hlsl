// What makes a liquid of particles (PhParticleSettings::liquid), after each
// step has moved them by themselves: no more of them in a place than there is
// room for (position based fluids, Macklin & Mueller 2013). They are in a grid
// by where the step took them (PhPointGrid), and everything here is in that
// order.
//
// With PH_LIQUID_FIND, which are near each is written down once. Then rounds of
// two passes, by turns from one buffer of places to the other: how crowded each
// is, and with PH_LIQUID_PUSH, how far those round it push it. After them, with
// PH_LIQUID_END, how far each has come is speed it gained, and it takes after
// those round it.
//
// Where others are born of it as it splashes, PH_LIQUID_STIR then writes down by
// slot how fast each is whipped up (Ihmsen et al., "Unified Spray, Foam and Air
// Bubbles for Particle-Based Fluids", 2012): how fast those round it come at it,
// which shuts air in, and how fast it goes as the tip of a wave.
//
// Lengths between two are in parts of the reach, which is twice what is between
// two at rest.

// Those near one that are written down, 26 or so at rest. Of more some,
// picked at random, each then counting for as many as it stands for.
static const uint kMostNear = 47;
// Of the `i`th: how many are written down and, 256 times that, 16 for each that
// is near it, or kNobody where there is none; then which. Those 64 that are worked on together have their firsts together, then
// their seconds.
uint nearPlace(uint i, uint which)
{
    return ((i / 64) * (kMostNear + 1) + which) * 256 + i % 64 * 4;
}

#if defined(PH_LIQUID_FIND)
#define PH_GRID_POINTS t0
#define PH_GRID_PLACES t1
#include "point_grid.hlsli"
RWByteAddressBuffer nearOnes : register(u0, space1);
RWByteAddressBuffer result : register(u1, space1);
#else
#include "particle_hash.hlsli"
static const uint kNobody = 0xffffffff;
// Where each is by now, and how hard it is pressed: 16 bytes.
ByteAddressBuffer nowAt : register(t0, space0);
ByteAddressBuffer nearOnes : register(t1, space0);
#if defined(PH_LIQUID_STIR)
// The grid's.
ByteAddressBuffer gridPoints : register(t2, space0);
ByteAddressBuffer particles : register(t3, space0);
RWByteAddressBuffer result : register(u0, space1);
#elif defined(PH_LIQUID_END)
// The grid's.
ByteAddressBuffer gridPoints : register(t2, space0);
RWByteAddressBuffer particles : register(u0, space1);
RWByteAddressBuffer trails : register(u1, space1);
#else
ByteAddressBuffer colliders : register(t2, space0);
ByteAddressBuffer fields : register(t3, space0);
#ifdef PH_LIQUID_PUSH
ByteAddressBuffer gridPoints : register(t4, space0);
// The step's own (particle_step.hlsli).
ByteAddressBuffer particles : register(t5, space0);
ByteAddressBuffer overLife : register(t6, space0);
#endif
#include "particle_collide.hlsli"
RWByteAddressBuffer result : register(u0, space1);
#endif
#endif

cbuffer Params : register(b0, space2)
{
    // x: the slot of the oldest alive; y: slots; z: how many; w: the seed.
    uint4 range;
    // x: the grid's places, less one; y: how many things they run into.
    uint4 counts;
    // x: the reach; y: a step in seconds; z: how much of the difference to
    // those round it one loses in a step; w: how strongly they hold together,
    // an acceleration.
    float4 liquid;
    // x: where in the colliders' frame the step ends; y: a particle's radius,
    // of its size; z: friction; w: metres to one of the space they move in.
    float4 meeting;
    // As the step's.
    uint4 trail;
    // x: of what would do for each by itself, how much this round pushes.
    float4 round;
};

// How much one counts to another at `q` of the reach. At rest, in a grid of
// half the reach, it comes to kAtRest with its own.
static const float kAtRest = 5.15625;
float weightAt(float q)
{
    const float left = saturate(1.0 - q * q);
    return left * left * left;
}

// How fast that falls off, from another kernel: this one's is nothing where
// two are in one place, which would leave them there.
float slopeAt(float q)
{
    const float left = saturate(1.0 - q);
    return 9.142857 / kAtRest * left * left;
}

#ifndef PH_LIQUID_FIND
struct Near
{
    float3 way; // from it
    float q;
    uint at;    // which it is
    float pressed;
};

// The `k`th of those near the `i`th. False for one that has gone too far.
bool nearIn(uint i, uint k, float3 position, out Near other)
{
    other.at = nearOnes.Load(nearPlace(i, k + 1));
    const float4 found = asfloat(nowAt.Load4(other.at * 16));
    other.pressed = found.w;
    other.way = 0;
    const float3 away = position - found.xyz;
    const float apart = length(away);
    other.q = apart / liquid.x;
    if (other.q >= 1.0)
        return false;
    if (other.q > 1e-5) {
        other.way = away / apart;
    } else {
        // In one place, the two go opposite ways.
        Random random = randomOf(min(i, other.at), range.w, 3);
        const float z = next(random) * 2.0 - 1.0;
        const float turn = next(random) * 6.2831853;
        other.way = float3(sqrt(1.0 - z * z) * float2(cos(turn), sin(turn)), z)
            * (i < other.at ? 1.0 : -1.0);
    }
    return true;
}
#endif

#if !defined(PH_LIQUID_END) && !defined(PH_LIQUID_FIND) && !defined(PH_LIQUID_STIR)
struct Walls
{
    float filled; // of what is round a place, the part they take
    float3 slope; // how fast that falls off, and which way
};

// What they run into counts as liquid at rest: with nothing there, those along
// it would lie as crowded as what is missing leaves room for.
Walls wallsAt(float3 position)
{
    Walls walls;
    walls.filled = 0.0;
    walls.slope = 0;
    for (uint i = 0; i < counts.y; ++i) {
        const uint at = i * 208;
        const float4 shape = asfloat(colliders.Load4(at + 192));
        const float4 from = float4(position, 1.0);
        float least;
        const float4 surface = outOf((uint)shape.w, shape.xyz,
            along(mul(rowsAt(at), from), mul(rowsAt(at + 48), from), meeting.x), least);
        const float s = max(surface.w / (liquid.x * meeting.w), 0.0);
        if (s >= 1.0)
            continue;
        // All beyond a flat one so far off: the weight's integral.
        const float s2 = s * s;
        const float part = 0.5 - 1.23046875 * s
            * (1.0 + s2 * (-4.0 / 3.0 + s2 * (1.2 + s2 * (-4.0 / 7.0 + s2 / 9.0))));
        const float left = (1.0 - s2) * (1.0 - s2);
        const float3 way = mul((float3x3)rowsAt(at + 144), surface.xyz);
        // Two that meet in a corner share what is behind both.
        walls.slope += way * (1.23046875 * left * left / max(length(way), 1e-12));
        walls.filled += part * (1.0 - walls.filled);
    }
    return walls;
}
#endif

#if defined(PH_LIQUID_STIR)
uint slotOf(uint i)
{
    return (range.x + gridPoints.Load(i * 32 + 12)) % range.y;
}
#endif

#if defined(PH_LIQUID_END)
// By how much a push may make one faster in a step: those that were put into
// one another are to come apart, not to burst.
static const float kMostGained = 0.1;

float3 noFaster(float3 velocity, float most)
{
    const float speed = length(velocity);
    return speed > most ? velocity * (most / speed) : velocity;
}

// Of the `i`th, with how far it was pushed to where it is `now`.
float3 velocityOf(uint i, float3 now, bool young, float allowed)
{
    const float3 before = asfloat(gridPoints.Load3(i * 32 + 16));
    // Where many are born at once, they first make room.
    if (young)
        return before;
    const float3 pushed = (now - asfloat(gridPoints.Load3(i * 32))) / liquid.y;
    return noFaster(before + pushed, length(before) + allowed);
}
#endif

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= range.z)
        return;
#ifdef PH_LIQUID_FIND
    const uint4 bits = gridPoints.Load4(i * 32);
    if (bits.w == kNobody) {
        nearOnes.Store(nearPlace(i, 0), kNobody);
        return;
    }
    const float3 position = asfloat(bits.xyz);
    result.Store4(i * 16, uint4(bits.xyz, 0));
    const int3 middle = cubeOf(position, liquid.x);
    float count = 0.0;
    uint met = 0;
    Random random = randomOf(bits.w, range.w, 4);
    for (uint which = 0; which < 27; ++which) {
        const Cube cube = cubeRound(middle, which, counts.x);
        for (uint k = 0; k < cube.count; ++k) {
            Neighbour other;
            uint at;
            if (!neighbourIn(cube, k, liquid.x, other, at) || other.number == bits.w)
                continue;
            const float3 away = position - other.position;
            if (dot(away, away) >= liquid.x * liquid.x)
                continue;
            count += cube.each;
            // Any of those met so far as likely as any other: the first alone
            // would all be on one side.
            const uint to = met < kMostNear ? met : (uint)(next(random) * (met + 1));
            ++met;
            if (to < kMostNear)
                nearOnes.Store(nearPlace(i, to + 1), at / 32);
        }
    }
    nearOnes.Store(nearPlace(i, 0),
                   min(met, kMostNear) | ((uint)min(count * 16.0, 16777214.0) << 8));
#else
    const uint found = nearOnes.Load(nearPlace(i, 0));
    if (found == kNobody)
        return;
    const uint count = found & 255;
    const float each = (found >> 8) / (16.0 * max(count, 1u));
    const float4 here = asfloat(nowAt.Load4(i * 16));
    const float3 position = here.xyz;
#endif

#if defined(PH_LIQUID_PUSH)
    const float pressed = here.w;
    const uint number = gridPoints.Load(i * 32 + 12);
    float3 push = wallsAt(position).slope * pressed;
    const uint at = ((range.x + number) % range.y) * 48;
    for (uint k = 0; k < count; ++k) {
        Near other;
        if (!nearIn(i, k, position, other))
            continue;
        // A little more the nearer they are, or those at the surface,
        // which nothing presses, would gather in clumps.
        const float close = weightAt(other.q) / 0.753571;
        const float apart = 0.002 * close * close * close * close;
        push += other.way * (slopeAt(other.q) * each
            * (pressed + other.pressed + apart));
    }
    const float much = length(push);
    if (much > 0.25)
        push *= 0.25 / much;
    float3 to = position;
    if (counts.y == 0) {
        to += push * liquid.x;
    } else {
        const float u = saturate(asfloat(particles.Load(at + 12))
                                 / asfloat(particles.Load(at + 28))) * 63.0;
        const uint entry = min((uint)u, 62u);
        const float size = asfloat(particles.Load(at + 32))
            * lerp(asfloat(overLife.Load(entry * 32 + 16)),
                   asfloat(overLife.Load(entry * 32 + 48)), u - entry);
        // As they are at the step's end.
        Surfaces surfaces;
        surfaces.count = counts.y;
        surfaces.deadly = false;
        surfaces.bounce = 0.0;
        surfaces.friction = meeting.z;
        surfaces.from = meeting.x;
        surfaces.pace = 0.0;
        float3 velocity = push * liquid.x / liquid.y;
        float4 struck;
        travel(to, velocity, 1.0, 0.0, size * meeting.y, liquid.y, surfaces, struck);
    }
    // Of the last round: it is in its first step.
    const bool young = asfloat(particles.Load(at + 12)) <= 1.01 * liquid.y;
    result.Store4(i * 16, asuint(float4(to, young ? 1.0 : 0.0)));
#elif defined(PH_LIQUID_END)
    const float allowed = kMostGained * liquid.x / liquid.y;
    const float3 own = velocityOf(i, position, here.w > 0.0, allowed);
    float3 others = 0, together = 0;
    float weights = 0.0;
    if (liquid.z > 0.0 || liquid.w != 0.0) {
        for (uint k = 0; k < count; ++k) {
            Near other;
            if (!nearIn(i, k, position, other))
                continue;
            const float weight = weightAt(other.q) * each;
            others += (velocityOf(other.at, position - other.way * other.q * liquid.x,
                                  other.pressed > 0.0, allowed) - own) * weight;
            weights += weight;
            // Most where they are as far apart as at rest.
            const float both = 4.0 * (1.0 - other.q) * other.q;
            together -= other.way * (both * both * both * each / kAtRest);
        }
    }
    const uint number = gridPoints.Load(i * 32 + 12);
    const uint slot = (range.x + number) % range.y;
    const uint at = slot * 48;
    float3 velocity = own;
    velocity += others * (liquid.z / max(weights, kAtRest));
    velocity += noFaster(together * liquid.w * liquid.y, allowed);
    particles.Store3(at, asuint(position));
    particles.Store3(at + 16, asuint(velocity));
    if (trail.y < trail.x)
        trails.Store3((slot * trail.x + trail.y) * 12, asuint(position));
#elif defined(PH_LIQUID_STIR)
    const uint slot = slotOf(i);
    const float3 velocity = asfloat(particles.Load3(slot * 48 + 16));
    float crowd = 1.0, weights = 0.0, rush = 0.0;
    float3 outwards = 0;
    for (uint k = 0; k < count; ++k) {
        Near other;
        if (!nearIn(i, k, position, other))
            continue;
        const float weight = (1.0 - other.q) * each;
        const float3 apart = velocity - asfloat(particles.Load3(slotOf(other.at) * 48 + 16));
        // Twice as much head on, nothing going away.
        rush += weight * max(length(apart) - dot(apart, other.way), 0.0) * 0.5;
        weights += weight;
        outwards += other.way * weight;
        crowd += weightAt(other.q) * each;
    }
    // Those few that fly by themselves have nothing to shut air in with.
    rush /= max(weights, 3.0);
    const float full = crowd / kAtRest;
    const float speed = length(velocity);
    // A level surface is four fifths full.
    const float tip = saturate((0.7 - full) / 0.2) * saturate(weights - 0.5)
        * step(0.6 * speed * length(outwards), dot(velocity, outwards));
    // Under water there is little air to be shut in.
    const float air = lerp(0.3, 1.0, saturate((1.0 - full) * 4.0));
    result.Store(slot * 4, asuint(rush * air + 0.5 * speed * tip));
#elif !defined(PH_LIQUID_FIND)
    const Walls walls = wallsAt(position);
    float crowd = 1.0, slopes = 0.0;
    float3 slope = walls.slope;
    for (uint k = 0; k < count; ++k) {
        Near other;
        if (!nearIn(i, k, position, other))
            continue;
        const float steep = slopeAt(other.q);
        crowd += weightAt(other.q) * each;
        slope += other.way * (steep * each);
        slopes += steep * steep * each;
    }
    // Only ever apart: too few round one is the surface, not a pull.
    const float over = max(crowd / kAtRest + walls.filled - 1.0, 0.0);
    const float pressed = round.x * over / (slopes + dot(slope, slope) + 0.1);
    result.Store4(i * 16, asuint(float4(position, pressed)));
#endif
}
