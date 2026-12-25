#ifndef PH_PARTICLE_SPREAD_HLSLI
#define PH_PARTICLE_SPREAD_HLSLI

// Which way a particle sets off.

#include "particle_hash.hlsli"

static const float kPi = 3.14159265;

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

#endif // PH_PARTICLE_SPREAD_HLSLI
