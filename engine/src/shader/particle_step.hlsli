// One step of a particle system (PhParticleSystem): what is born in it set
// where and how it begins, and everything alive moved on by it.
//
// A particle is 48 bytes: position and age, velocity and life, its size, its
// number and its colour as four halves. The table over life is 64 entries of
// 32 bytes: colour, size, speed.
//
// They are born on the settings' shape, or with one of PH_PARTICLES_FROM_* on
// something else (PhParticleSystem::Source).
//
// With PH_STEP_BIRTH and PH_STEP_MOVE a particle graph has its say, at each
// one's birth and at every step: the shader made of the graph includes this and
// defines what those call (PhShaderGraphProgram). It puts textures of its own
// first, so it says where all else is bound, too.

#include "particle_hash.hlsli"
#include "particle_spread.hlsli"
#include "gradient_noise.hlsli"
#include "points.hlsli"

#ifndef PH_STEP_BUFFER_0
#ifdef PH_PARTICLES_FROM_TEXTURE
#define PH_STEP_PICTURE t0
#define PH_STEP_SAMPLER s0
#define PH_STEP_BUFFER_0 t1
#define PH_STEP_BUFFER_1 t2
#define PH_STEP_BUFFER_2 t3
#define PH_STEP_BUFFER_3 t4
#define PH_STEP_BUFFER_4 t5
#define PH_STEP_BUFFER_5 t6
#else
#define PH_STEP_BUFFER_0 t0
#define PH_STEP_BUFFER_1 t1
#define PH_STEP_BUFFER_2 t2
#define PH_STEP_BUFFER_3 t3
#define PH_STEP_BUFFER_4 t4
#define PH_STEP_BUFFER_5 t5
#define PH_STEP_BUFFER_6 t6
#define PH_STEP_BUFFER_7 t7
#endif
#endif

#if defined(PH_PARTICLES_FROM_TEXTURE)
Texture2D picture : register(PH_STEP_PICTURE, space0);
SamplerState pictureSampler : register(PH_STEP_SAMPLER, space0);
#endif
ByteAddressBuffer overLife : register(PH_STEP_BUFFER_0, space0);
#if defined(PH_PARTICLES_FROM_MESH)
// PhMeshVertexLayout, and PhMeshSurfaceTable's triangles.
ByteAddressBuffer sourceVertices : register(PH_STEP_BUFFER_1, space0);
ByteAddressBuffer sourceTriangles : register(PH_STEP_BUFFER_2, space0);
#elif defined(PH_PARTICLES_FROM_POINTS)
// PhPointCloud::PackedPoint, or points.hlsli's.
ByteAddressBuffer sourcePoints : register(PH_STEP_BUFFER_1, space0);
#endif
#if defined(PH_PARTICLES_FROM_MESH) || defined(PH_PARTICLES_FROM_POINTS) || defined(PH_PARTICLES_FROM_TEXTURE)
#define PH_PARTICLES_FROM_SOURCE
#endif
// After the others, what they run into and what moves them, then those alive by
// where they are, and the meshes among what they run into.
#if defined(PH_PARTICLES_FROM_MESH)
ByteAddressBuffer colliders : register(PH_STEP_BUFFER_3, space0);
ByteAddressBuffer forces : register(PH_STEP_BUFFER_4, space0);
#define PH_GRID_POINTS PH_STEP_BUFFER_5
#define PH_GRID_PLACES PH_STEP_BUFFER_6
ByteAddressBuffer fields : register(PH_STEP_BUFFER_7, space0);
#elif defined(PH_PARTICLES_FROM_POINTS)
ByteAddressBuffer colliders : register(PH_STEP_BUFFER_2, space0);
ByteAddressBuffer forces : register(PH_STEP_BUFFER_3, space0);
#define PH_GRID_POINTS PH_STEP_BUFFER_4
#define PH_GRID_PLACES PH_STEP_BUFFER_5
ByteAddressBuffer fields : register(PH_STEP_BUFFER_6, space0);
#else
ByteAddressBuffer colliders : register(PH_STEP_BUFFER_1, space0);
ByteAddressBuffer forces : register(PH_STEP_BUFFER_2, space0);
#define PH_GRID_POINTS PH_STEP_BUFFER_3
#define PH_GRID_PLACES PH_STEP_BUFFER_4
ByteAddressBuffer fields : register(PH_STEP_BUFFER_5, space0);
#endif
#include "point_grid.hlsli"
#ifdef PH_PARTICLES_FROM_MESH
#define PH_SURFACE_OF_MESH
#endif
#include "surface_points.hlsli"

RWByteAddressBuffer particles : register(u0, space1);
// Where each was, by its slot: a ring of trail.x points of 12 bytes, of which
// every step that is to be kept writes the next. Those from before its birth
// are where it was born.
RWByteAddressBuffer trails : register(u1, space1);
// What became of each in this step, by its slot, for those born of it
// (particle_notes.hlsli).
RWByteAddressBuffer notes : register(u2, space1);

cbuffer Params : register(b0, space2)
{
    // The emitter at the step's start and at its end.
    float4x4 emitterFrom;
    float4x4 emitterTo;
    // x: the oldest number alive; y: its slot; z: how many; w: slots.
    uint4 range;
    // x: where in the range the new ones begin; y: how many of the new are
    // not in it; z: how many came at once, at the step's start; w: the seed.
    uint4 born;
    // x: when in the step (0..1) the first of the others was born; y: from
    // each to the next; z: the step in seconds; w: the time at its start.
    float4 timing;
    // xyz: the shape's size; w: which (PhParticleShape).
    float4 shape;
    // xy: speed; z: the spread in radians; w: on the surface only.
    float4 launch;
    // xy: lifetime; zw: size.
    float4 body;
    // xyz: gravity; w: drag.
    float4 fall;
    // xyz: wind; w: turbulence.
    float4 air;
    // x: a swirl's size; y: how fast they change; z: vortex; w: attraction.
    float4 swirl;
    float4 colorA;
    float4 colorB;
    // From the source to the space they move in, at the step's start and end.
    float4x4 sourceFrom;
    float4x4 sourceTo;
    // x: how many triangles or points; y: there is nothing to be born from;
    // z: more where it is bright; w: they take its colour.
    uint4 source;
    // x: the picture holds linear light; y: its colour is scaled by its alpha;
    // z: the points are in full, or the mesh's vertices are packed; w: 0, or
    // they are told how fast they would go, and something else moves them
    // (particle_matter.comp.hlsl): then how far apart they lie, a float. What
    // fills a shape is born evenly in it, as it would lie.
    uint4 sourcePicture;
    // x: points kept of each, 0 for none; y: the one this step's end is, or
    // past them; z: what becomes of them is written down; w: they are born of
    // others (particle_events.comp.hlsl), none of them here.
    uint4 trail;
    // x: how many things they run into; y: they die of it.
    uint2 met;
    // x: how much of the speed into one they come back with; y: friction.
    float2 rebound;
    // x: where in the colliders' and the forces' frame the step begins; y: how
    // much of it goes by a second; z: a particle's radius, of its size.
    float4 meeting;
    // x: how many forces there are; y: they take notice of one another;
    // z: the grid's places, less one.
    uint4 pulled;
    // x: how near they are when they do; y: repulsion; z: cohesion; w: how
    // fast they take after one another's velocity, a second.
    float4 flocking;
    // x: the speed they keep up, 0 for none; y: how fast they come to it, a
    // second; z: how strongly they are drawn to where they were born, an
    // acceleration for each metre, 0 for not; w: how fast that comes to rest, a
    // second.
    float4 cruising;
#ifdef PH_STEP_PARAMETERS
    PH_STEP_PARAMETERS
#endif
};

#include "particle_collide.hlsli"
#include "particle_notes.hlsli"

struct Birth
{
    float3 position;
    float3 direction;
};

// As at random, but evenly: the next is where the fewest are (Roberts 2018).
float3 evenly(uint number)
{
    // Whole numbers go round by themselves, as far as they may count.
    const uint3 at = number * uint3(3518319155u, 2882110345u, 2360945575u) + pcg(born.w);
    return (at >> 8) * (1.0 / 16777216.0);
}

// One of the places in a box where they lie side by side, `apart`, all of them
// before one comes again, and next to none of the last few.
float3 sideBySide(uint number, float3 size, float apart)
{
    const float3 many = max(round(size / apart), 1.0);
    if (many.x * many.y * many.z > 4e6)
        return evenly(number);
    const uint3 row = (uint3)many;
    const uint places = row.x * row.y * row.z;
    const uint at = number % places * (places % 1009 != 0 ? 1009 : 1013) % places;
    return (float3(at % row.x, at / row.x % row.y, at / (row.x * row.y)) + 0.5) / many;
}

// In the emitter's own space.
Birth birthOf(uint number, inout Random random)
{
    const int kind = (int)shape.w;
    const bool surface = launch.w > 0.5;
    Birth birth;
    birth.position = 0;
    birth.direction = float3(0, 1, 0);
    float angle = launch.z;
    if (kind == 1) { // Sphere
        birth.direction = spreadFrom(float3(0, 1, 0), kPi, random);
        const float r = surface ? 1.0 : pow(next(random), 1.0 / 3.0);
        birth.position = birth.direction * shape.x * r;
        if (sourcePicture.w != 0 && !surface) {
            const float3 at = evenly(number);
            const float up = 2.0 * at.x - 1.0, out2 = sqrt(max(1.0 - up * up, 0.0));
            birth.direction = float3(out2 * cos(2.0 * kPi * at.y), up, out2 * sin(2.0 * kPi * at.y));
            birth.position = birth.direction * shape.x * pow(at.z, 1.0 / 3.0);
        }
    } else if (kind == 2) { // Box
        float3 at = float3(next(random), next(random), next(random));
        if (sourcePicture.w != 0)
            at = sideBySide(number, shape.xyz, asfloat(sourcePicture.w));
        birth.position = (at - 0.5) * shape.xyz;
        if (surface) {
            // A face, as often as it is large.
            const float3 area = shape.yzx * shape.zxy;
            const float pick = next(random) * (area.x + area.y + area.z);
            const float side = next(random) < 0.5 ? -0.5 : 0.5;
            if (pick < area.x)
                birth.position.x = side * shape.x;
            else if (pick < area.x + area.y)
                birth.position.y = side * shape.y;
            else
                birth.position.z = side * shape.z;
        }
    } else if (kind == 3 || kind == 4) { // Cone, Circle
        const float turn = 2.0 * kPi * next(random);
        const float r = surface ? 1.0 : sqrt(next(random));
        const float3 out3 = float3(cos(turn), 0, sin(turn));
        birth.position = out3 * shape.x * r;
        if (kind == 3) {
            birth.direction = float3(0, cos(angle * r), 0) + out3 * sin(angle * r);
            angle = 0.0;
        }
    } else if (kind == 5) { // Line
        birth.position.x = (next(random) - 0.5) * shape.x;
    }
    if (angle > 0.0)
        birth.direction = spreadFrom(birth.direction, angle, random);
    return birth;
}

#ifdef PH_PARTICLES_FROM_SOURCE
struct Origin
{
    float3 position; // in the source's own space
    float3 normal;   // zero where it has none
    float4 color;    // as authored: a display's signal
};

// False where nothing is born.
bool originOf(inout Random random, out Origin origin)
{
    origin.position = 0;
    origin.normal = 0;
    origin.color = 1;
#if defined(PH_PARTICLES_FROM_MESH)
    surfacePointOf(random, source.x, sourcePicture.z != 0, origin.position, origin.normal, origin.color);
    return true;
#elif defined(PH_PARTICLES_FROM_POINTS)
    if (sourcePicture.z == 0) {
        const uint at = min((uint)(next(random) * source.x), source.x - 1) * 20;
        origin.position = asfloat(sourcePoints.Load3(at));
        origin.color = unpackColor(sourcePoints.Load(at + 12));
        return true;
    }
    // Tried here and there until one is shown: which are is known nowhere. Few
    // shown give few.
    for (int i = 0; i < 32; ++i) {
        const Point on =
            loadPoint(sourcePoints, min((uint)(next(random) * source.x), source.x - 1));
        if (on.size > 0.0) {
            origin.position = on.position;
            origin.color = on.color;
            // One that is not turned has no way of its own.
            if (any(on.rotation.xyz != 0.0))
                origin.normal = turnBy(on.rotation, float3(0, 1, 0));
            return true;
        }
    }
    return false;
#else
    // Tried here and there until somewhere takes it: no table of a picture
    // that changes every frame. One that shows little gives few.
    for (int i = 0; i < 32; ++i) {
        const float2 uv = float2(next(random), next(random));
        float4 texel = picture.SampleLevel(pictureSampler, uv, 0);
        if (sourcePicture.y != 0 && texel.a > 0.0)
            texel.rgb /= texel.a;
        const float3 light = sourcePicture.x != 0
            ? max(texel.rgb, 0.0) : pow(max(texel.rgb, 0.0), 2.2);
        float chance = texel.a;
        if (source.z != 0)
            chance *= dot(light, float3(0.2126, 0.7152, 0.0722));
        if (next(random) < chance) {
            origin.position = float3(uv.x, 1.0 - uv.y, 0.0);
            origin.color = float4(pow(light, 1.0 / 2.2), 1.0);
            return true;
        }
    }
    return false;
#endif
}
#endif

// Where one was born, were it now: what it drew at random follows from its
// number, so nothing of it is kept, and it is on the source as that is bent and
// where it has gone. At the step's start and at its end; false where there is
// no such place any more.
bool homeOf(uint number, out float3 homeFrom, out float3 homeTo)
{
    Random random = randomOf(number, born.w, 0);
    homeFrom = 0;
    homeTo = 0;
    if (source.y != 0)
        return false;
#ifdef PH_PARTICLES_FROM_SOURCE
    Origin origin;
    if (!originOf(random, origin))
        return false;
    homeFrom = mul(sourceFrom, float4(origin.position, 1.0)).xyz;
    homeTo = mul(sourceTo, float4(origin.position, 1.0)).xyz;
#else
    const Birth birth = birthOf(number, random);
    homeFrom = mul(emitterFrom, float4(birth.position, 1.0)).xyz;
    homeTo = mul(emitterTo, float4(birth.position, 1.0)).xyz;
#endif
    return true;
}

#define PH_FORCES_OF_AIR
#include "particle_forces.hlsli"
#include "particle_flock.hlsli"

// On the size and the speed.
float2 factorsAt(float u)
{
    const float x = saturate(u) * 63.0;
    const uint i = min((uint)x, 62u);
    return lerp(asfloat(overLife.Load2(i * 32 + 16)),
                asfloat(overLife.Load2(i * 32 + 48)), x - i);
}

void keep(uint slot, uint which, float3 position)
{
    trails.Store3((slot * trail.x + which) * 12, asuint(position));
}

#if defined(PH_STEP_BIRTH) || defined(PH_STEP_MOVE)
#define PH_STEP_GRAPH

// One as a graph is given it, and may leave it.
struct StepParticle
{
    float3 position;
    float3 velocity;
    float3 force; // on top of the settings', which it is not told
    float size;
    float4 color;
    float life;    // in seconds; its birth may change it
    bool ends;     // here and now
    float age;     // in seconds
    uint number;
    float3 emitter; // where that is
    float time;
};
void phStepBirth(inout StepParticle p);
#ifdef PH_STEP_BIRTH
// What the graph makes of one that is born, at `when` in the step.
void bornByGraph(uint number, float when, inout float3 position, inout float3 velocity,
                 inout float size, inout float4 color, inout float life)
{
    StepParticle p;
    p.position = position;
    p.velocity = velocity;
    p.force = 0.0;
    p.size = size;
    p.color = color;
    p.life = life;
    p.ends = false;
    p.age = 0.0;
    p.number = number;
    p.emitter = float3(emitterFrom[0][3], emitterFrom[1][3], emitterFrom[2][3])
        + float3(emitterTo[0][3] - emitterFrom[0][3], emitterTo[1][3] - emitterFrom[1][3],
                 emitterTo[2][3] - emitterFrom[2][3]) * when;
    p.time = timing.w + timing.z * when;
    phStepBirth(p);
    position = p.position;
    velocity = p.velocity;
    size = p.size;
    color = p.color;
    // ⚠️ No longer than the settings let one live: which numbers can be
    // alive follows from those.
    life = clamp(p.life, 1e-3, max(max(body.x, body.y), 1e-3));
}
#endif
void phStepMove(inout StepParticle p);

uint2 packedColor(float4 color)
{
    const uint4 halves = f32tof16(color);
    return uint2(halves.x | (halves.y << 16), halves.z | (halves.w << 16));
}
#endif

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= range.z)
        return;
    const uint slot = (range.y + i) % range.w;
    const uint at = slot * 48;
    const uint number = trail.w == 0 ? range.x + i : particles.Load(at + 36);
    if (trail.z != 0)
        notes.Store(slot * 4, 0);

    float3 position, velocity;
    float age, life, size;
    float dt = timing.z;
    float when = 0.0;

    if (i >= born.x) {
        const uint n = i - born.x + born.y;
        when = n < born.z
            ? 0.0 : saturate(timing.x + (n - born.z) * timing.y);
        Random random = randomOf(number, born.w, 0);
        const float4x4 emitter = emitterFrom + (emitterTo - emitterFrom) * when;
        float3 way;
        float4 own = 1.0;
        bool comes = source.y == 0;
#ifdef PH_PARTICLES_FROM_SOURCE
        Origin origin;
        comes = originOf(random, origin) && comes;
        const float4x4 placed = sourceFrom + (sourceTo - sourceFrom) * when;
        position = mul(placed, float4(origin.position, 1.0)).xyz;
        way = turnNormal(placed, origin.normal);
        if (dot(way, way) < 1e-24)
            way = mul((float3x3)emitter, float3(0, 1, 0));
        way = spreadFrom(way / max(length(way), 1e-12), launch.z, random);
        if (source.w != 0)
            own = origin.color;
#else
        const Birth birth = birthOf(number, random);
        position = mul(emitter, float4(birth.position, 1.0)).xyz;
        way = mul((float3x3)emitter, birth.direction);
#endif
        if (!comes) {
            // Dead from the start, and long enough for no trail: its number is
            // counted all the same.
            particles.Store4(at, asuint(float4(position, 1e9)));
            particles.Store4(at + 16, uint4(0, 0, 0, 0));
            particles.Store4(at + 32, uint4(0, number, 0, 0));
            return;
        }
        velocity = way / max(length(way), 1e-6) * between(random, launch.xy);
        life = max(between(random, body.xy), 1e-3);
        size = between(random, body.zw);
        float4 color = lerp(colorA, colorB, next(random)) * own;
#ifdef PH_STEP_BIRTH
        bornByGraph(number, when, position, velocity, size, color, life);
#endif
        const uint4 halves = f32tof16(color);
        particles.Store4(at + 32, uint4(asuint(size), number,
                                        halves.x | (halves.y << 16),
                                        halves.z | (halves.w << 16)));
        particles.Store(at + 28, asuint(life));
        for (uint which = 0; which < trail.x; ++which)
            keep(slot, which, position);
        age = 0.0;
        dt *= 1.0 - when;
    } else {
        const float4 positionAge = asfloat(particles.Load4(at));
        const float4 velocityLife = asfloat(particles.Load4(at + 16));
        position = positionAge.xyz;
        age = positionAge.w;
        velocity = velocityLife.xyz;
        life = velocityLife.w;
        size = asfloat(particles.Load(at + 32));
#ifdef PH_STEP_BIRTH
        if (trail.w != 0 && age == 0.0 && life > 0.0) {
            const uint2 halves = particles.Load2(at + 40);
            float4 color =
                f16tof32(uint4(halves.x, halves.x >> 16, halves.y, halves.y >> 16) & 0xffff);
            bornByGraph(number, 0.0, position, velocity, size, color, life);
            particles.Store(at + 28, asuint(life));
            particles.Store(at + 32, asuint(size));
            particles.Store2(at + 40, packedColor(color));
        }
#endif
        if (age >= life) {
            // Its trail catches up with where it died.
            if (trail.x != 0) {
                particles.Store(at + 12, asuint(age + dt));
                if (trail.y < trail.x)
                    keep(slot, trail.y, position);
            }
            return;
        }
    }

    float4 struck = 0.0;
    float3 force = fall.xyz;
#ifdef PH_STEP_MOVE
    {
        const uint2 halves = particles.Load2(at + 40);
        StepParticle p;
        p.position = position;
        p.velocity = velocity;
        p.force = 0.0;
        p.size = size;
        p.color = f16tof32(uint4(halves.x, halves.x >> 16, halves.y, halves.y >> 16) & 0xffff);
        p.life = life;
        p.ends = false;
        p.age = age;
        p.number = number;
        p.emitter = float3(emitterTo[0][3], emitterTo[1][3], emitterTo[2][3]);
        p.time = timing.w + timing.z * when;
        phStepMove(p);
        position = p.position;
        velocity = p.velocity;
        force += p.force;
        size = p.size;
        particles.Store(at + 32, asuint(size));
        particles.Store2(at + 40, packedColor(p.color));
        if (p.ends) {
            particles.Store4(at, asuint(float4(position, max(age, life))));
            if (trail.z != 0)
                notes.Store(slot * 4, noteOf(true, 0.0));
            particles.Store3(at + 16, asuint(velocity));
            if (trail.y < trail.x)
                keep(slot, trail.y, position);
            return;
        }
    }
#endif
    if (air.w != 0.0)
        force += air.w * curl(position / swirl.x, timing.w * swirl.y);
    if (swirl.z != 0.0 || swirl.w != 0.0) {
        const float3 origin = float3(emitterTo[0][3], emitterTo[1][3], emitterTo[2][3]);
        const float3 up = float3(emitterTo[0][1], emitterTo[1][1], emitterTo[2][1]);
        const float3 axis = up / max(length(up), 1e-6);
        const float3 away = position - origin;
        const float3 across = away - axis * dot(axis, away);
        // Both fade out at the middle, where they have no direction.
        force += swirl.z * cross(axis, across) / sqrt(dot(across, across) + 1e-4);
        force -= swirl.w * away / sqrt(dot(away, away) + 1e-4);
    }
    float drag = fall.w;
    float3 wind = air.xyz;
    if (pulled.x != 0) {
        const Pull pull = pullAt(position, pulled.x, meeting.x + meeting.y * timing.z * when,
                                 meeting.y, timing.w + timing.z * when);
        if (pull.ends) {
            particles.Store4(at, asuint(float4(position, max(age, life))));
            if (trail.z != 0)
                notes.Store(slot * 4, noteOf(true, 0.0));
            particles.Store3(at + 16, asuint(velocity));
            if (trail.y < trail.x)
                keep(slot, trail.y, position);
            return;
        }
        force += pull.push;
        // All the air there is, each wind by how firmly it takes hold.
        if (pull.grip > 0.0) {
            wind = (wind * drag + pull.blow) / (drag + pull.grip);
            drag += pull.grip;
        }
    }
    // Those born in this step are in no grid yet.
    if (pulled.y != 0 && i < born.x) {
        const Flock flock = flockAt(position, i, flocking.x, pulled.z, born.w);
        if (flock.any) {
            float3 push = flock.push * flocking.y + flock.pull * flocking.z;
            // In a crowd it would throw them past everyone in one step.
            const float most = 0.5 * flocking.x / (timing.z * timing.z);
            const float much = length(push);
            force += much > most ? push * (most / much) : push;
            velocity = lerp(flock.pace, velocity, exp(-flocking.w * dt));
        }
    }
    // What the air does over the step exactly, however strong it is.
    if (drag > 0.0)
        velocity = wind + (velocity - wind) * exp(-drag * dt);
    if (cruising.x > 0.0) {
        const float speed = length(velocity);
        if (speed > 1e-6)
            velocity *= lerp(cruising.x, speed, exp(-cruising.y * dt)) / speed;
    }
    const float2 factors = factorsAt(age / life);
    float3 homeFrom, homeTo;
    if (cruising.z > 0.0 && homeOf(number, homeFrom, homeTo)) {
        // A spring, at rest where it goes along with its home. No stiffer than
        // steps of this length can follow.
        const float3 pace = (homeTo - homeFrom) / timing.z;
        const float most = 1.0 / (max(abs(factors.y), 1.0) * timing.z * timing.z);
        velocity = pace + (velocity - pace) * exp(-cruising.w * dt);
        force += min(cruising.z, most) * (lerp(homeFrom, homeTo, when) - position);
    }
    velocity += force * dt;
    age += dt;
    if (sourcePicture.w != 0) {
    } else if (met.x == 0) {
        position += velocity * factors.y * dt;
    } else {
        Surfaces surfaces;
        surfaces.count = met.x;
        surfaces.deadly = met.y != 0;
        surfaces.bounce = rebound.x;
        surfaces.friction = rebound.y;
        surfaces.from = meeting.x + meeting.y * timing.z * when;
        surfaces.pace = meeting.y;
        if (!travel(position, velocity, factors.y, force * dt,
                    size * factors.x * meeting.z, dt, surfaces, struck))
            age = max(age, life);
    }

    particles.Store4(at, asuint(float4(position, age)));
    particles.Store3(at + 16, asuint(velocity));
    if (trail.z != 0)
        notes.Store(slot * 4, noteOf(age >= life, struck.xyz));
    if (trail.y < trail.x)
        keep(slot, trail.y, position);
}
