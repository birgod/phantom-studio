// A system's particles (particles.comp.hlsl) as points (points.hlsli) as they
// are at the moment drawn, a little after the last step: in the space they move
// in, in the colour they are drawn in, and one that has died not shown.

#include "points.hlsli"

ByteAddressBuffer particles : register(t0, space0);
ByteAddressBuffer overLife : register(t1, space0);
RWByteAddressBuffer points : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    // x: the slot of the oldest; y: slots; z: how many.
    uint4 range;
    // x: seconds since the last step.
    float4 looks;
};

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= range.z)
        return;
    const uint at = ((range.x + i) % range.y) * 48;
    const float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    const uint4 rest = particles.Load4(at + 32);
    const float age = positionAge.w + looks.x;

    Point p = newPoint();
    p.size = 0;
    if (age < velocityLife.w) {
        const float x = saturate(age / velocityLife.w) * 63.0;
        const uint entry = min((uint)x, 62u);
        const float4 life = lerp(asfloat(overLife.Load4(entry * 32)),
                                 asfloat(overLife.Load4(entry * 32 + 32)), x - entry);
        const float2 factors = lerp(asfloat(overLife.Load2(entry * 32 + 16)),
                                    asfloat(overLife.Load2(entry * 32 + 48)), x - entry);
        p.velocity = velocityLife.xyz * factors.y;
        p.position = positionAge.xyz + p.velocity * looks.x;
        // Shown however small: a line may lead to it.
        p.size = max(asfloat(rest.x) * factors.x, 1e-20);
        p.color = float4(f16tof32(rest.z), f16tof32(rest.z >> 16),
                         f16tof32(rest.w), f16tof32(rest.w >> 16)) * life;
    }
    storePoint(points, i, p);
}
