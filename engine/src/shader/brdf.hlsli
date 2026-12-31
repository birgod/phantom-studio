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

// What such a boundary mirrors at a grazing angle. Schlick's 1 is right for all
// that is denser than what is round it, but where there is next to no boundary
// it would leave a rim: this goes along with Fresnel's own to within 0.03.
float phF90OfDielectric(float F0) { return F0 / (F0 + 0.002); }

// What a surface mirrors by the angle, a sum of lobes as MaterialX has them:
// from `head` head on to `rim` at a grazing angle as Schlick has it, less `dip`
// about 82 degrees, where a metal has the colour of its edge (Hoffman, "Fresnel
// Equations Considered Harmful", 2019).
struct PhMirror
{
    float3 head;
    float3 rim;
    float3 dip;
};

float3 phMirrorAt(PhMirror mirror, float cosTheta)
{
    const float x = saturate(cosTheta);
    const float off = 1.0 - x;
    const float off5 = off * off * off * off * off;
    return max(lerp(mirror.head, mirror.rim, off5) - mirror.dip * (x * off5 * off), 0.0);
}

// Of light that is the same all round: `size` is phAreaSize's for that angle and
// roughness. The dip has no table: it is what it is at the angle that the share
// of the rim in `size` tells of.
float3 phMirrorOfAll(PhMirror mirror, float2 size, float NdotV, float roughness)
{
    float3 all = mirror.head * size.x + mirror.rim * size.y;
    if (any(mirror.dip > 0.0))
    {
        const float whole = size.x + size.y;
        const float off = pow(saturate(size.y / max(whole, 1e-4)), 0.2);
        const float slant = 1.0 - NdotV;
        const float less = 1.0 - 0.3 * saturate(2.5 * roughness) * slant * slant * slant;
        all -= mirror.dip * (whole * less * (1.0 - off) * pow(off, 6.0));
    }
    return max(all, 0.0);
}

// What `mirror` has to have for its edge to be `tint` times what it would be.
float3 phDipOf(float3 head, float3 rim, float3 tint)
{
    const float x = 1.0 / 7.0;
    return lerp(head, rim, pow(1.0 - x, 5.0)) * (1.0 - min(tint, 1.0)) /
           (x * pow(1.0 - x, 6.0));
}

// Multiple-scattering compensation. A single-scatter GGX lobe drops the light
// that would have bounced between microfacets again, so rough metal reads far
// too dark; scaling by this puts that energy back.
float3 phEnergyCompensation(float3 head, float3 rim, float2 size)
{
    const float kept = clamp(size.x + size.y, 1e-3, 1.0);
    return 1.0 + (head + (rim - head) / 21.0) * ((1.0 - kept) / kept);
}

// Diffuse light off something dusty: Oren-Nayar as Fujii has it, with the light
// that goes from one grain to the next, as OpenPBR has it. A roughness of 0 is
// Lambert.
static const float kDustyOne = 0.5 - 2.0 / (3.0 * PH_PI);
static const float kDustyAll = 2.0 / 3.0 - 28.0 / (15.0 * PH_PI);

// How much of light that comes at that angle leaves without going on to another
// grain.
float phDustyLeaves(float cosTheta, float roughness)
{
    const float x = clamp(cosTheta, 1e-3, 1.0);
    const float A = 1.0 / (1.0 + kDustyOne * roughness);
    const float side = sqrt(max(1.0 - x * x, 0.0));
    const float G = side * (acos(x) - side * x) +
                    2.0 * ((side / x) * (1.0 - side * side * side) - side) / 3.0;
    return A * (1.0 + roughness * G / PH_PI);
}

// The colour of what goes on: it has met more than one.
float3 phDustyGoesOn(float3 color, float roughness, out float mean)
{
    mean = (1.0 + kDustyAll * roughness) / (1.0 + kDustyOne * roughness);
    return color * color * mean / (1.0 - color * max(1.0 - mean, 0.0));
}

// Of a lamp; to be divided by pi.
float3 phDiffuse(float3 color, float NdotL, float NdotV, float LdotV, float roughness)
{
    if (roughness <= 0.0)
        return color;
    const float s = LdotV - NdotL * NdotV;
    const float t = s > 0.0 ? s / max(max(NdotL, NdotV), 1e-4) : s;
    float mean;
    const float3 more = phDustyGoesOn(color, roughness, mean);
    return color * ((1.0 + roughness * t) / (1.0 + kDustyOne * roughness)) +
           more * (max(1.0 - phDustyLeaves(NdotV, roughness), 0.0) *
                   max(1.0 - phDustyLeaves(NdotL, roughness), 0.0) /
                   max(1.0 - mean, 1e-4));
}

// Of light from all round.
float3 phDiffuseOfAll(float3 color, float NdotV, float roughness)
{
    if (roughness <= 0.0)
        return color;
    float mean;
    const float3 more = phDustyGoesOn(color, roughness, mean);
    return lerp(more, color, phDustyLeaves(NdotV, roughness));
}

#endif // PH_BRDF_HLSLI
