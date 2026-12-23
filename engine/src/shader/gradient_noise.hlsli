#ifndef PH_GRADIENT_NOISE_HLSLI
#define PH_GRADIENT_NOISE_HLSLI

// Gradient noise in space.

#include "particle_hash.hlsli"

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

// Gradient noise at `p`: its slope, and in w how high it is, about -1 to 1.
float4 noiseAt(float3 p)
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
    float4 noise = 0;
    [unroll] for (int i = 0; i < 8; ++i) {
        const int3 corner = int3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
        const float3 far = (float3)corner;
        const float3 g = gradientOf(pcg((uint)(cell.x + corner.x) + hzy[i >> 1]));
        const float value = dot(g, f - far);
        const float3 w = lerp(1.0 - u, u, far);
        const float3 dw = lerp(-du, du, far);
        noise.xyz += g * (w.x * w.y * w.z);
        noise.xyz += value * float3(dw.x * w.y * w.z, w.x * dw.y * w.z, w.x * w.y * dw.z);
        noise.w += value * (w.x * w.y * w.z);
    }
    return noise;
}

float3 noiseSlope(float3 p)
{
    return noiseAt(p).xyz;
}

// A field that goes round and never in or out: the cross product of two
// slopes has no divergence.
float3 curl(float3 p, float moved)
{
    return cross(noiseSlope(p + float3(0, moved, 0)),
                 noiseSlope(p.yzx + float3(31.7 - moved, 47.3, 19.1)));
}

#endif // PH_GRADIENT_NOISE_HLSLI
