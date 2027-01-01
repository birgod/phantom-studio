// Particles born of others (PhParticleEvents), after both have gone a step:
// while those live, where they die, where they hit something or where, being a
// liquid, they are whipped up. Of that last the notes are how fast each is
// (particle_liquid.comp.hlsl).
//
// How many are born follows from what the GPU alone knows. So with
// PH_EVENTS_COUNT it is written down for each of the others, then, by eights,
// how many that comes to, up to one number for all; with PH_EVENTS_TALLY, which
// slots the new ones have. With PH_EVENTS_BEAR each slot finds out whether one
// of those is its own, and by going down again, whose it is. No thread's turn
// matters to any of it. PH_EVENTS_CLEAR has none alive.

#include "particle_notes.hlsli"
#include "particle_spread.hlsli"

// First how many were born before this step and how many are in it, then the
// levels: of each of the others, of each eight, and so on.
#if defined(PH_EVENTS_CLEAR)
RWByteAddressBuffer born : register(u0, space1);
RWByteAddressBuffer particles : register(u1, space1);
#elif defined(PH_EVENTS_COUNT)
ByteAddressBuffer others : register(t0, space0);
ByteAddressBuffer otherNotes : register(t1, space0);
RWByteAddressBuffer born : register(u0, space1);
#elif defined(PH_EVENTS_BEAR)
ByteAddressBuffer others : register(t0, space0);
ByteAddressBuffer otherNotes : register(t1, space0);
ByteAddressBuffer born : register(t2, space0);
RWByteAddressBuffer particles : register(u0, space1);
RWByteAddressBuffer trails : register(u1, space1);
RWByteAddressBuffer notes : register(u2, space1);
#else
RWByteAddressBuffer born : register(u0, space1);
#endif

cbuffer Params : register(b0, space2)
{
    // From the space the others move in to that of the new ones, and the
    // emitter in that.
    float4x4 fromOthers;
    float4x4 emitter;
    // Of the others, x: the slot of the oldest; y: slots; z: how many.
    uint4 range;
    // x: slots; y: the seed; z: which event (PhParticleEvent); w: they take the
    // others' colour.
    uint4 own;
    // x: how many at each event, or a second while those live or splash; y: a
    // step in seconds; z: how much of their velocity they take along; w: how
    // fast one is whipped up where the first come, three times that where all.
    float4 birth;
    // xy: speed; z: the spread in radians; w: how far from what splashes.
    float4 launch;
    // xy: lifetime; zw: size.
    float4 body;
    float4 colorA;
    float4 colorB;
    // x: points kept of the way each came; y: what becomes of them is written
    // down; z: how many levels there are; w: the one being added up.
    uint4 trail;
    // Where each level begins, in bytes, then where the last ends.
    uint4 levels[3];
};

static const uint kAlive = 0;
static const uint kDeath = 1;
static const uint kHit = 2;
static const uint kSplash = 3;

// More than there are slots, and eight of them are still a number.
static const uint kMost = 1u << 24;

uint levelAt(uint level)
{
    return levels[level / 4][level % 4];
}

#if defined(PH_EVENTS_COUNT) || defined(PH_EVENTS_BEAR)
struct Other
{
    float3 position;
    float3 velocity;
    float age, life;
    uint number;
    uint note;
    uint slot;
};

Other otherAt(uint i)
{
    Other other;
    other.slot = (range.x + i) % range.y;
    const float4 positionAge = asfloat(others.Load4(other.slot * 48));
    const float4 velocityLife = asfloat(others.Load4(other.slot * 48 + 16));
    other.position = positionAge.xyz;
    other.age = positionAge.w;
    other.velocity = velocityLife.xyz;
    other.life = velocityLife.w;
    other.number = others.Load(other.slot * 48 + 36);
    other.note = otherNotes.Load(other.slot * 4);
    return other;
}

// While one lives, they come at moments of its own: how many have by the
// step's start.
float comeBefore(Other other, out float phase)
{
    Random random = randomOf(other.number, own.y, 5);
    phase = next(random);
    return floor(max(other.age - birth.y, 0.0) * birth.x + phase);
}

uint countOf(Other other)
{
    if (own.z == kAlive) {
        if (other.age >= other.life && (other.note & kNoteDied) == 0)
            return 0;
        float phase;
        const float before = comeBefore(other, phase);
        return (uint)clamp(floor(min(other.age, other.life) * birth.x + phase) - before,
                           0.0, (float)kMost);
    }
    if (own.z == kSplash) {
        if (other.age >= other.life)
            return 0;
        const float much = saturate((asfloat(other.note) / max(birth.w, 1e-6) - 1.0) * 0.5);
        Random random = randomOf(other.number, own.y ^ asuint(other.age), 6);
        return (uint)min(birth.x * birth.y * much + next(random), (float)kMost);
    }
    if ((other.note & (own.z == kDeath ? kNoteDied : kNoteHit)) == 0)
        return 0;
    // A part of one is one now and then.
    Random random = randomOf(other.number, own.y ^ asuint(other.age), 6);
    return (uint)min(birth.x + next(random), (float)kMost);
}
#endif

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
#if defined(PH_EVENTS_CLEAR)
    if (i == 0)
        born.Store2(0, uint2(0, 0));
    if (i < own.x) {
        particles.Store4(i * 48, uint4(0, 0, 0, asuint(1e9)));
        particles.Store4(i * 48 + 16, uint4(0, 0, 0, 0));
        particles.Store4(i * 48 + 32, uint4(0, 0, 0, 0));
    }
#elif defined(PH_EVENTS_COUNT)
    // Up to a whole eight.
    if (i < ((range.z + 7) & ~7u))
        born.Store(levelAt(0) + i * 4, i < range.z ? min(countOf(otherAt(i)), kMost) : 0);
#elif defined(PH_EVENTS_TALLY)
    if (i == 0) {
        const uint2 last = born.Load2(0);
        born.Store2(0, uint2(last.x + last.y, min(born.Load(levelAt(trail.z - 1)), own.x)));
    }
#elif defined(PH_EVENTS_BEAR)
    if (i >= own.x)
        return;
    const uint2 fresh = born.Load2(0);
    uint place = (i + own.x - fresh.x % own.x) % own.x;
    if (place >= fresh.y)
        return;
    uint whose = 0;
    for (int level = (int)trail.z - 2; level >= 0; --level) {
        whose *= 8;
        const uint4 low = born.Load4(levelAt(level) + whose * 4);
        const uint4 high = born.Load4(levelAt(level) + whose * 4 + 16);
        for (uint k = 0; k < 7; ++k) {
            const uint held = k < 4 ? low[k] : high[k - 4];
            if (place < held)
                break;
            place -= held;
            ++whose;
        }
    }
    const Other other = otherAt(whose);
    float3 at = other.position;
    // It is told by what bore it, not by how many there were before: those are
    // others when a moment is sought.
    uint which = place;
    if (own.z == kAlive) {
        // Along the way it went in the step.
        float phase;
        const float before = comeBefore(other, phase);
        const float age = (before + 1.0 + place - phase) / birth.x;
        which = (uint)before + place;
        at -= other.velocity * clamp(other.age - age, 0.0, birth.y);
    }
    const uint number = pcg(other.number
        ^ pcg(which ^ (own.z == kAlive ? 0 : pcg(asuint(other.age)))));
    if (own.z == kSplash) {
        // Anywhere about it, and at any time in the step.
        Random about = randomOf(number, own.y, 8);
        const float z = next(about) * 2.0 - 1.0;
        const float turn = next(about) * 6.2831853;
        at += float3(sqrt(1.0 - z * z) * float2(cos(turn), sin(turn)), z)
            * (launch.w * pow(next(about), 1.0 / 3.0));
        at -= other.velocity * (next(about) * birth.y);
    }
    const float3 position = mul(fromOthers, float4(at, 1.0)).xyz;
    // Off what it hit, or up as the emitter has it.
    float3 way = mul((float3x3)emitter, float3(0, 1, 0));
    if (own.z == kHit) {
        // As a normal goes: what lies along the surface still does.
        const float3x3 turn = (float3x3)fromOthers;
        const float3 normal = normalOfNote(other.note);
        way = normal.x * cross(turn._m01_m11_m21, turn._m02_m12_m22)
            + normal.y * cross(turn._m02_m12_m22, turn._m00_m10_m20)
            + normal.z * cross(turn._m00_m10_m20, turn._m01_m11_m21);
    }
    Random random = randomOf(number, own.y, 0);
    way = spreadFrom(way / max(length(way), 1e-12), launch.z, random);
    const float3 velocity = way * between(random, launch.xy)
        + mul((float3x3)fromOthers, other.velocity) * birth.z;
    const float life = max(between(random, body.xy), 1e-3);
    const float size = between(random, body.zw);
    float4 color = lerp(colorA, colorB, next(random));
    if (own.w != 0) {
        const uint2 halves = others.Load2(other.slot * 48 + 40);
        color *= f16tof32(uint4(halves.x, halves.x >> 16, halves.y, halves.y >> 16) & 0xffff);
    }
    const uint4 halves = f32tof16(color);
    // It sets off with the next step.
    particles.Store4(i * 48, asuint(float4(position, 0.0)));
    particles.Store4(i * 48 + 16, asuint(float4(velocity, life)));
    particles.Store4(i * 48 + 32, uint4(asuint(size), number, halves.x | (halves.y << 16),
                                        halves.z | (halves.w << 16)));
    for (uint kept = 0; kept < trail.x; ++kept)
        trails.Store3((i * trail.x + kept) * 12, asuint(position));
    if (trail.y != 0)
        notes.Store(i * 4, 0);
#else
    // Each of a level is eight of the one below, and 0 up to a whole eight.
    const uint from = levelAt(trail.w - 1), to = levelAt(trail.w);
    if (to + i * 4 >= levelAt(trail.w + 1))
        return;
    uint sum = 0;
    if (from + i * 32 < to) {
        const uint4 both = born.Load4(from + i * 32) + born.Load4(from + i * 32 + 16);
        sum = min(both.x + both.y + both.z + both.w, kMost);
    }
    born.Store(to + i * 4, sum);
#endif
}
