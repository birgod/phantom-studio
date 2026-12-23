// Where each particle of a system (PhParticleSystem) puts its copy of a mesh
// (PhMeshPlacements). particles.comp.hlsl says what the buffers it reads hold.

#include "particle_hash.hlsli"

ByteAddressBuffer particles : register(t0, space0);
ByteAddressBuffer overLife : register(t1, space0);
RWByteAddressBuffer placements : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    // From the space the particles move in to the world.
    float4x4 model;
    // x: the slot of the oldest; y: slots; z: how many; w: the seed.
    uint4 range;
    // x: seconds since the last step; y: how long a stretched one is, in
    // seconds of its flight, below 0 for one that turns; z: brightness; w: the
    // size's scale.
    float4 looks;
    // Radians, and radians a second.
    float4 turning;
    float4 tint;
};

// `angle` round `axis`.
float3x3 turnRound(float3 axis, float angle)
{
    float s, c;
    sincos(angle, s, c);
    const float3 a = axis * (1.0 - c);
    return float3x3(a.x * axis.x + c, a.x * axis.y - s * axis.z, a.x * axis.z + s * axis.y,
                    a.y * axis.x + s * axis.z, a.y * axis.y + c, a.y * axis.z - s * axis.x,
                    a.z * axis.x - s * axis.y, a.z * axis.y + s * axis.x, a.z * axis.z + c);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= range.z)
        return;
    const uint at = ((range.x + i) % range.y) * 48;
    const uint to = i * 64;
    const float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    const uint4 rest = particles.Load4(at + 32);
    const float age = positionAge.w + looks.x;
    if (age >= velocityLife.w) {
        placements.Store4(to, uint4(0, 0, 0, 0));
        placements.Store4(to + 16, uint4(0, 0, 0, 0));
        placements.Store4(to + 32, uint4(0, 0, 0, 0));
        placements.Store4(to + 48, uint4(0, 0, 0, 0));
        return;
    }

    const float x = saturate(age / velocityLife.w) * 63.0;
    const uint entry = min((uint)x, 62u);
    const float4 life = lerp(asfloat(overLife.Load4(entry * 32)),
                             asfloat(overLife.Load4(entry * 32 + 32)), x - entry);
    const float2 factors = lerp(asfloat(overLife.Load2(entry * 32 + 16)),
                                asfloat(overLife.Load2(entry * 32 + 48)), x - entry);
    const float3 moving = velocityLife.xyz * factors.y;
    const float3 center = positionAge.xyz + moving * looks.x;
    const float size = asfloat(rest.x) * factors.x * looks.w;

    float3x3 turned = float3x3(1, 0, 0, 0, 1, 0, 0, 0, 1);
    float along = size;
    if (looks.y >= 0.0) {
        const float speed = length(moving);
        if (speed > 1e-6) {
            // Its front (+Z) the way it flies, upright as far as it can be.
            const float3 front = moving / speed;
            const float3 right = normalize(
                cross(abs(front.y) < 0.999 ? float3(0, 1, 0) : float3(0, 0, -front.y), front));
            turned = transpose(float3x3(right, cross(front, right), front));
        }
        along += speed * looks.y;
    } else {
        Random random = randomOf(rest.y, range.w, 1);
        const float turn = between(random, turning.xy) + between(random, turning.zw) * age;
        const float z = next(random) * 2.0 - 1.0;
        const float round = next(random) * 6.2831853;
        const float r = sqrt(saturate(1.0 - z * z));
        turned = turnRound(float3(r * cos(round), r * sin(round), z), turn);
    }
    const float3x3 shape = mul(turned, float3x3(size, 0, 0, 0, size, 0, 0, 0, along));
    const float4x4 placed = mul(model, float4x4(float4(shape[0], center.x),
                                                float4(shape[1], center.y),
                                                float4(shape[2], center.z),
                                                float4(0, 0, 0, 1)));

    const float4 color = float4(f16tof32(rest.z), f16tof32(rest.z >> 16),
                                f16tof32(rest.w), f16tof32(rest.w >> 16)) * tint * life;
    placements.Store4(to, asuint(placed[0]));
    placements.Store4(to + 16, asuint(placed[1]));
    placements.Store4(to + 32, asuint(placed[2]));
    // Authored for the display, kept as light.
    placements.Store4(to + 48, asuint(float4(pow(max(color.rgb, 0.0), 2.2) * looks.z,
                                             saturate(color.a))));
}
