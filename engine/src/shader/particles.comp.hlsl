// One step of a particle system (PhParticleSystem): what is born in it set
// where and how it begins, and everything alive moved on by it.
//
// A particle is 48 bytes: position and age, velocity and life, its size, its
// number and its colour as four halves. The table over life is 64 entries of
// 32 bytes: colour, size, speed.
//
// They are born on the settings' shape, or with one of PH_PARTICLES_FROM_* on
// something else (PhParticleSystem::Source).

#include "particle_hash.hlsli"

#if defined(PH_PARTICLES_FROM_TEXTURE)
Texture2D picture : register(t0, space0);
SamplerState pictureSampler : register(s0, space0);
ByteAddressBuffer overLife : register(t1, space0);
#else
ByteAddressBuffer overLife : register(t0, space0);
#endif
#if defined(PH_PARTICLES_FROM_MESH)
// PhMesh3d::Vertex, and PhMeshSurfaceTable's triangles.
ByteAddressBuffer sourceVertices : register(t1, space0);
ByteAddressBuffer sourceTriangles : register(t2, space0);
#elif defined(PH_PARTICLES_FROM_POINTS)
// PhPointCloud::PackedPoint.
ByteAddressBuffer sourcePoints : register(t1, space0);
#endif
#if defined(PH_PARTICLES_FROM_MESH) || defined(PH_PARTICLES_FROM_POINTS) || defined(PH_PARTICLES_FROM_TEXTURE)
#define PH_PARTICLES_FROM_SOURCE
#endif
// After the others, what they run into.
#if defined(PH_PARTICLES_FROM_MESH)
ByteAddressBuffer colliders : register(t3, space0);
#elif defined(PH_PARTICLES_FROM_SOURCE)
ByteAddressBuffer colliders : register(t2, space0);
#else
ByteAddressBuffer colliders : register(t1, space0);
#endif
RWByteAddressBuffer particles : register(u0, space1);
// Where each was, by its slot: a ring of trail.x points of 12 bytes, of which
// every step that is to be kept writes the next. Those from before its birth
// are where it was born.
RWByteAddressBuffer trails : register(u1, space1);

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
    // x: the picture holds linear light; y: its colour is scaled by its alpha.
    uint4 sourcePicture;
    // x: points kept of each, 0 for none; y: the one this step's end is, or
    // past them.
    uint4 trail;
    // x: how many things they run into; y: they die of it.
    uint2 met;
    // x: how much of the speed into one they come back with; y: friction.
    float2 rebound;
    // x: where in the colliders' frame the step begins; y: how much of it goes
    // by a second; z: a particle's radius, of its size.
    float4 meeting;
};

#include "particle_collide.hlsli"

static const float kPi = 3.14159265;

struct Birth
{
    float3 position;
    float3 direction;
};

// Up to `angle` away from `axis`, evenly over that part of the sphere.
float3 spreadFrom(float3 axis, float angle, inout Random random)
{
    const float z = lerp(1.0, cos(angle), next(random));
    const float turn = 2.0 * kPi * next(random);
    const float r = sqrt(saturate(1.0 - z * z));
    const float3 side = normalize(abs(axis.y) < 0.9 ? cross(axis, float3(0, 1, 0))
                                                    : cross(axis, float3(1, 0, 0)));
    const float3 other = cross(axis, side);
    return axis * z + (side * cos(turn) + other * sin(turn)) * r;
}

// In the emitter's own space.
Birth birthOf(inout Random random)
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
    } else if (kind == 2) { // Box
        const float3 at = float3(next(random), next(random), next(random));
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

float4 unpackColor(uint c)
{
    return float4(c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff, c >> 24) / 255.0;
}

// False where nothing is born.
bool originOf(inout Random random, out Origin origin)
{
    origin.position = 0;
    origin.normal = 0;
    origin.color = 1;
#if defined(PH_PARTICLES_FROM_MESH)
    // The first triangle whose share of the area reaches a number drawn from
    // all 32 bits: a mesh may have more triangles than a float tells apart.
    random.state = pcg(random.state);
    uint low = 0, high = source.x - 1;
    while (low < high) {
        const uint middle = (low + high) / 2;
        if (sourceTriangles.Load(middle * 16 + 12) < random.state)
            low = middle + 1;
        else
            high = middle;
    }
    const uint3 corner = sourceTriangles.Load3(low * 16);
    float3 weight;
    const float r = sqrt(next(random));
    const float s = next(random);
    weight = float3(1.0 - r, r * (1.0 - s), r * s);
    const float3 a = asfloat(sourceVertices.Load3(corner.x * 48));
    const float3 b = asfloat(sourceVertices.Load3(corner.y * 48));
    const float3 c = asfloat(sourceVertices.Load3(corner.z * 48));
    origin.position = a * weight.x + b * weight.y + c * weight.z;
    origin.normal = asfloat(sourceVertices.Load3(corner.x * 48 + 12)) * weight.x
                  + asfloat(sourceVertices.Load3(corner.y * 48 + 12)) * weight.y
                  + asfloat(sourceVertices.Load3(corner.z * 48 + 12)) * weight.z;
    if (dot(origin.normal, origin.normal) < 1e-12)
        origin.normal = cross(b - a, c - a);
    origin.color = asfloat(sourceVertices.Load4(corner.x * 48 + 24)) * weight.x
                 + asfloat(sourceVertices.Load4(corner.y * 48 + 24)) * weight.y
                 + asfloat(sourceVertices.Load4(corner.z * 48 + 24)) * weight.z;
    return true;
#elif defined(PH_PARTICLES_FROM_POINTS)
    const uint at = min((uint)(next(random) * source.x), source.x - 1) * 20;
    origin.position = asfloat(sourcePoints.Load3(at));
    origin.color = unpackColor(sourcePoints.Load(at + 12));
    return true;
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

// A normal as `m` leaves it: at a right angle to what it was at one to.
float3 turnNormal(float4x4 m, float3 n)
{
    const float3 a = m[0].xyz, b = m[1].xyz, c = m[2].xyz;
    const float3 turned = float3(dot(cross(b, c), n), dot(cross(c, a), n), dot(cross(a, b), n));
    return dot(a, cross(b, c)) < 0.0 ? -turned : turned;
}
#endif

float3 gradientOf(uint h)
{
    // One of the twelve edges of a cube, four of them twice (Perlin 2002).
    const uint k = h >> 28;
    const float a = (k & 1) ? -1.0 : 1.0;
    const float b = (k & 2) ? -1.0 : 1.0;
    if (k < 4)
        return float3(a, b, 0);
    if (k < 8)
        return float3(a, 0, b);
    if (k < 12)
        return float3(0, a, b);
    return k < 14 ? float3(a, 1, 0) : float3(0, a, 1);
}

// The slope of gradient noise at `p`.
float3 noiseSlope(float3 p)
{
    const float3 base = floor(p);
    const int3 cell = (int3)base;
    const float3 f = p - base;
    const float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    const float3 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    // The corners share what they can of the hash, which is most of the cost.
    const uint2 hz = uint2(pcg((uint)cell.z), pcg((uint)cell.z + 1));
    const uint4 hzy = uint4(pcg((uint)cell.y + hz.x), pcg((uint)cell.y + 1 + hz.x),
                            pcg((uint)cell.y + hz.y), pcg((uint)cell.y + 1 + hz.y));
    float3 slope = 0;
    [unroll] for (int i = 0; i < 8; ++i) {
        const int3 corner = int3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
        const float3 far = (float3)corner;
        const float3 g = gradientOf(pcg((uint)(cell.x + corner.x) + hzy[i >> 1]));
        const float value = dot(g, f - far);
        const float3 w = lerp(1.0 - u, u, far);
        const float3 dw = lerp(-du, du, far);
        slope += g * (w.x * w.y * w.z);
        slope += value * float3(dw.x * w.y * w.z, w.x * dw.y * w.z, w.x * w.y * dw.z);
    }
    return slope;
}

// A field that goes round and never in or out: the cross product of two
// slopes has no divergence.
float3 curl(float3 p, float moved)
{
    return cross(noiseSlope(p + float3(0, moved, 0)),
                 noiseSlope(p.yzx + float3(31.7 - moved, 47.3, 19.1)));
}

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

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= range.z)
        return;
    const uint number = range.x + i;
    const uint slot = (range.y + i) % range.w;
    const uint at = slot * 48;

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
        const Birth birth = birthOf(random);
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
        const float4 color = lerp(colorA, colorB, next(random)) * own;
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

    float3 force = fall.xyz;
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
    // What the air does over the step exactly, however strong it is.
    if (fall.w > 0.0)
        velocity = air.xyz + (velocity - air.xyz) * exp(-fall.w * dt);
    velocity += force * dt;
    const float2 factors = factorsAt(age / life);
    age += dt;
    if (met.x == 0) {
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
                    size * factors.x * meeting.z, dt, surfaces))
            age = max(age, life);
    }

    particles.Store4(at, asuint(float4(position, age)));
    particles.Store3(at + 16, asuint(velocity));
    if (trail.y < trail.x)
        keep(slot, trail.y, position);
}
