#ifndef PH_FUZZ_HLSLI
#define PH_FUZZ_HLSLI

// The short fibres on top of cloth, as light that has gone through several of
// them comes back: brightest where the surface is seen at a slant ("Practical
// Multiple-Scattering Sheen Using Linearly Transformed Cosines", Zeltner,
// Burley and Chiang, 2022). It is a cosine lobe that a matrix has bent, as what
// a glossy surface sends of a light with an area is, and so goes the same way.
//
// The three fits (phFuzzShare, phFuzzNarrow, phFuzzLean) are those of MaterialX
// (mx_microfacet_sheen.glsl), written in HLSL:
//   Copyright Contributors to the MaterialX Project
//   SPDX-License-Identifier: Apache-2.0

#include "area_light.hlsli"

// How much of all light it sends to the eye.
float phFuzzShare(float NdotV, float roughness)
{
    const float r = roughness;
    const float wide =
        r * (0.0206607 + 1.58491 * r) / (0.0379424 + r * (1.32227 + r));
    const float middle =
        r * (-0.193854 + r * (-1.14885 + r * (1.7932 - 0.95943 * r * r))) /
        (0.046391 + r);
    const float least = r * (0.000654023 + (-0.0207818 + 0.119681 * r) * r) /
                        (1.26264 + r * (-1.92021 + r));
    const float off = (NdotV - middle) / wide;
    return saturate(exp(-0.5 * off * off) / (wide * sqrt(2.0 * 3.14159265359)) +
                    least);
}

float phFuzzNarrow(float NdotV, float roughness)
{
    return (2.58126 * NdotV + 0.813703 * roughness) * roughness /
           (1.0 + 0.310327 * NdotV * NdotV + 2.60994 * NdotV * roughness);
}

float phFuzzLean(float NdotV, float roughness)
{
    const float r = roughness;
    return sqrt(1.0 - NdotV) * (r - 1.0) * r * r * r /
           (0.0000254053 + 1.71228 * NdotV - 1.71506 * NdotV * r +
            1.34174 * r * r);
}

// For phAreaMirrored and phFuzzFrom; its size.x is phFuzzShare's.
PhAreaLobe phFuzzLobe(float NdotV, float roughness)
{
    const float r = clamp(roughness, 0.01, 1.0);
    const float seen = saturate(NdotV);
    const float narrow = phFuzzNarrow(seen, r);
    PhAreaLobe lobe;
    lobe.bend = float4(1.0 / narrow, 1.0 / narrow,
                       -phFuzzLean(seen, r) / narrow, 0.0);
    lobe.lean = float2(1.0, 0.0);
    lobe.stretch = float3(1.0, 0.0, 1.0);
    lobe.size = float2(phFuzzShare(seen, r), 0.0);
    return lobe;
}

// How thick the lobe is towards a light without a size. The cosine to it is in
// that already.
float phFuzzFrom(PhAreaLobe lobe, float3 normal, float3 toEye, float3 toLight)
{
    const float3 at = phAreaBend(lobe, mul(phAreaFrame(normal, toEye), toLight));
    const float far = dot(at, at);
    const float narrow = 1.0 / (lobe.bend.x * far);
    return max(at.z, 0.0) / 3.14159265359 * narrow * narrow;
}

#endif // PH_FUZZ_HLSLI
