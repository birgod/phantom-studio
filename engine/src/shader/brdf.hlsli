#ifndef PH_BRDF_HLSLI
#define PH_BRDF_HLSLI

// Microfacet BRDF terms shared by the built-in surface shaders. Split out from
// the surface shader because the environment/IBL pass needs the same terms.

static const float PH_PI = 3.14159265359;

// Trowbridge-Reitz (GGX) normal distribution.
float phDistributionGGX(float NdotH, float alpha)
{
    float a2 = alpha * alpha;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PH_PI * d * d, 1e-7);
}

// Height-correlated Smith visibility, with the 1/(4 NdotL NdotV) of the
// microfacet denominator already folded in: specular = D * V * F.
//
// The separable Smith form this replaces double-counts shadowing against
// masking on rough surfaces, which is visible as grazing angles going too dark.
float phVisibilitySmithGGXCorrelated(float NdotV, float NdotL, float alpha)
{
    float a2 = alpha * alpha;
    float lambdaV = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
    float lambdaL = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
    return 0.5 / max(lambdaV + lambdaL, 1e-7);
}

// The squares of the roughnesses along a surface's tangent and across it, as
// OpenPBR has them: at 0 both are the roughness's, at 1 there is none across.
// Scratches go across: they are what makes it rough along the tangent.
float2 phStretchedAlpha(float roughness, float anisotropy)
{
    const float across = 1.0 - saturate(anisotropy);
    const float along =
        roughness * roughness * sqrt(2.0 / (1.0 + across * across));
    // As smooth as pbr_surface.hlsli lets any be.
    return clamp(float2(along, along * across), 0.0009, 1.0);
}

// GGX with a roughness each way; x along the tangent, y across it, z along the
// normal.
float phDistributionGGXStretched(float3 H, float2 alpha)
{
    const float area = alpha.x * alpha.y;
    const float3 v = float3(alpha.y * H.x, alpha.x * H.y, area * H.z);
    const float share = area / max(dot(v, v), 1e-20);
    return area * share * share / PH_PI;
}

// phVisibilitySmithGGXCorrelated's.
float phVisibilitySmithGGXStretched(float3 V, float3 L, float2 alpha)
{
    const float lambdaV = L.z * length(float3(alpha * V.xy, V.z));
    const float lambdaL = V.z * length(float3(alpha * L.xy, L.z));
    return 0.5 / max(lambdaV + lambdaL, 1e-7);
}

float3 phFresnelSchlick(float cosTheta, float3 F0)
{
    float f = pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
    return F0 + ((float3)1.0 - F0) * f;
}

// Normal-incidence reflectance of a dielectric boundary. OpenPBR states the
// specular lobe by index of refraction rather than a bare 0.04, so glass (1.5),
// water (1.33) and gemstones are stated by the number that describes them.
float phF0FromIor(float ior)
{
    float f = (ior - 1.0) / (ior + 1.0);
    return f * f;
}

// Karis' analytic fit to the split-sum environment BRDF: x scales F0, y is the
// additive bias. Used both for image-based lighting and, below, to recover the
// energy a single-scatter GGX lobe loses on rough surfaces.
float2 phEnvBRDFApprox(float NdotV, float roughness)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

// Multiple-scattering compensation. A single-scatter GGX lobe drops the light
// that would have bounced between microfacets again, so rough metal reads far
// too dark; scaling by this puts that energy back.
float3 phEnergyCompensation(float3 F0, float NdotV, float roughness)
{
    float2 dfg = phEnvBRDFApprox(NdotV, roughness);
    return (float3)1.0 + F0 * (1.0 / max(dfg.x, 1e-4) - 1.0);
}

// Oren-Nayar retroreflection, in Fujii's compact qualitative form. OpenPBR
// gives the diffuse lobe its own roughness; at zero this collapses to Lambert.
float phDiffuseOrenNayar(float NdotL, float NdotV, float LdotV,
                         float roughness)
{
    if (roughness <= 0.0)
        return 1.0;

    float s = LdotV - NdotL * NdotV;
    float t = (s <= 0.0) ? 1.0 : max(NdotL, NdotV);

    float sigma2 = roughness * roughness;
    float A = 1.0 - 0.5 * sigma2 / (sigma2 + 0.33);
    float B = 0.45 * sigma2 / (sigma2 + 0.09);
    return A + B * s / max(t, 1e-4);
}

#endif // PH_BRDF_HLSLI
