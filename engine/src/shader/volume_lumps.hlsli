#ifndef PH_VOLUME_LUMPS_HLSLI
#define PH_VOLUME_LUMPS_HLSLI

#include "gradient_noise.hlsli"

// Lumps of smoke that are smaller than its cells.

// 0 to 1: lumps, with smaller ones on them. `p` is by their size, `drift` how
// far they have gone.
float lumps(float3 p, float3 drift)
{
    p -= drift;
    const float sum = noiseAt(p).w + 0.5 * noiseAt(p * 2.03 + 17.1 - drift).w;
    return saturate(0.5 + 0.6 * sum);
}

// What is there takes it, and what is thin is gone.
float bitten(float there, float bites)
{
    return saturate((there - bites) / max(1.0 - bites, 1e-3));
}

// What is left of `thick`, by what a lump of it hides that is `size` metres
// large, thin or thick as smoke may be.
float bittenSmoke(float thick, float bites, float size)
{
    const float hides = 1.0 - exp(-thick * size);
    return thick * bitten(hides, bites) / max(hides, 1e-6);
}

#endif // PH_VOLUME_LUMPS_HLSLI
