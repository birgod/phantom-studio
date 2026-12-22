// One step of a particle system (PhParticleSystem): what is born in it set
// where and how it begins, and everything alive moved on by it.
//
// A particle is 48 bytes: position and age, velocity and life, its size, its
// number and its colour as four halves. The table over life is 64 entries of
// 32 bytes: colour, size, speed.

#include "particle_hash.hlsli"

ByteAddressBuffer overLife : register(t0, space0);
RWByteAddressBuffer particles : register(u0, space1);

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
};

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

float speedFactor(float u)
{
    const float x = saturate(u) * 63.0;
    const uint i = min((uint)x, 62u);
    return lerp(asfloat(overLife.Load(i * 32 + 20)),
                asfloat(overLife.Load(i * 32 + 52)), x - i);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= range.z)
        return;
    const uint number = range.x + i;
    const uint at = ((range.y + i) % range.w) * 48;

    float3 position, velocity;
    float age, life;
    float dt = timing.z;

    if (i >= born.x) {
        const uint n = i - born.x + born.y;
        const float when = n < born.z
            ? 0.0 : saturate(timing.x + (n - born.z) * timing.y);
        Random random = randomOf(number, born.w, 0);
        const Birth birth = birthOf(random);
        const float4x4 emitter = emitterFrom + (emitterTo - emitterFrom) * when;
        position = mul(emitter, float4(birth.position, 1.0)).xyz;
        const float3 way = mul((float3x3)emitter, birth.direction);
        velocity = way / max(length(way), 1e-6) * between(random, launch.xy);
        life = max(between(random, body.xy), 1e-3);
        const float size = between(random, body.zw);
        const float4 color = lerp(colorA, colorB, next(random));
        const uint4 halves = f32tof16(color);
        particles.Store4(at + 32, uint4(asuint(size), number,
                                        halves.x | (halves.y << 16),
                                        halves.z | (halves.w << 16)));
        particles.Store(at + 28, asuint(life));
        age = 0.0;
        dt *= 1.0 - when;
    } else {
        const float4 positionAge = asfloat(particles.Load4(at));
        const float4 velocityLife = asfloat(particles.Load4(at + 16));
        position = positionAge.xyz;
        age = positionAge.w;
        velocity = velocityLife.xyz;
        life = velocityLife.w;
        if (age >= life)
            return;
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
    position += velocity * speedFactor(age / life) * dt;
    age += dt;

    particles.Store4(at, asuint(float4(position, age)));
    particles.Store3(at + 16, asuint(velocity));
}
