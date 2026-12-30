#ifndef PH_PBR_SURFACE_HLSLI
#define PH_PBR_SURFACE_HLSLI

// The PBR shading model (OpenPBR-leaning microfacet), from what a surface is at
// a point to the light it sends to the eye: every light with its shadow and its
// cookie, then the environment. Says nothing of where the values come from, so
// the built-in material (surface.frag.hlsl) and a shader graph's generated one
// are lit by the same code.
//
// The including shader names five pairs of registers: the environment's here,
// the atlases' and the occlusion's in lighting.hlsli.

#include "brdf.hlsli"
#include "environment.hlsli"
#include "fuzz.hlsli"
#include "thin_film.hlsli"
#include "lighting.hlsli"
#include "mirrored.hlsli"
#include "normal_map.hlsli"
#include "decal.hlsli"

#if !defined(PH_IRRADIANCE_TEX_REG) || !defined(PH_IRRADIANCE_SMP_REG) || \
    !defined(PH_REFLECTION_TEX_REG) || !defined(PH_REFLECTION_SMP_REG)
#error "define PH_IRRADIANCE_/PH_REFLECTION_ TEX_REG and SMP_REG before including pbr_surface.hlsli"
#endif
// Prefiltered scene environment. Bound for every lit material, standing in for
// the light arriving from directions no light source accounts for.
Texture2D envIrradianceMap : register(PH_IRRADIANCE_TEX_REG, space2);
SamplerState envIrradianceSmp : register(PH_IRRADIANCE_SMP_REG, space2);
Texture2D envReflectionMap : register(PH_REFLECTION_TEX_REG, space2);
SamplerState envReflectionSmp : register(PH_REFLECTION_SMP_REG, space2);

// All that lights a surface is read from. For a shader that may do without some
// of it, where it never comes: for Metal shadercross numbers the buffer of the
// lights by how many pictures are read.
float4 phReadLightMaps()
{
    return envIrradianceMap.SampleLevel(envIrradianceSmp, (float2)0.0, 0) +
           envReflectionMap.SampleLevel(envReflectionSmp, (float2)0.0, 0) +
           shadowAtlasMap.SampleLevel(shadowAtlasSmp, (float2)0.0, 0) +
           cookieAtlasMap.SampleLevel(cookieAtlasSmp, (float2)0.0, 0) +
           occlusionMap.SampleLevel(occlusionSmp, (float2)0.0, 0);
}

// The light that comes from all round onto what faces along `N`. Without an
// environment the flat ambient colour, whichever way that is.
float3 phLightAround(float3 N)
{
    if (!phHasEnvironment())
        return ambientColor.rgb;
    const float2 uv =
        phEnvEquirectangularUv(phEnvRotateAboutY(N, environmentParams.y));
    return envIrradianceMap.SampleLevel(envIrradianceSmp, uv, 0).rgb *
           environmentTint.rgb * environmentParams.x;
}

// What is all round as a surface at `worldPos` mirrors it along `way`; from as
// wide about that as it is rough. Without an environment, as above.
float3 phMirroredAround(float3 worldPos, float3 way, float roughness)
{
    if (!phHasEnvironment())
        return ambientColor.rgb;
    const float2 uv = phEnvEquirectangularUv(phEnvRotateAboutY(
        phEnvironmentWay(worldPos, way), environmentParams.y));
    // Roughness picks the mip: level 0 is the mirror, the last is fully
    // diffuse. Trilinear filtering blends between them.
    const float mip = roughness * max(environmentParams.z - 1.0, 0.0);
    return envReflectionMap.SampleLevel(envReflectionSmp, uv, mip).rgb *
           environmentTint.rgb * environmentParams.x;
}

// As phMirroredAround, by a surface that is rougher along `along` than across it
// (phStretchedAlpha): what is all round is drawn out that way. Read at several
// places, each as a surface as smooth as this one is across, tipped along.
#define PH_STRETCHED_READS 12
float3 phMirroredStretched(float3 worldPos, float3 N, float3 V, float3 along,
                           float2 alpha)
{
    if (!phHasEnvironment())
        return ambientColor.rgb;
    const float spread = sqrt(max(alpha.x * alpha.x - alpha.y * alpha.y, 0.0));
    float3 sum = (float3)0.0;
    float weight = 0.0;
    for (int k = 0; k < PH_STRETCHED_READS; ++k)
    {
        const float u = (k + 0.5) / PH_STRETCHED_READS * 2.0 - 1.0;
        const float rest = 1.0 / sqrt(1.0 - u * u);
        const float3 H = normalize(N + along * (u * rest * spread));
        const float3 L = reflect(-V, H);
        const float NdotL = dot(N, L);
        if (NdotL <= 0.0)
            continue;
        // Wide enough to reach towards the next.
        const float apart =
            spread * rest * rest * rest * 2.0 / PH_STRETCHED_READS;
        const float wide = min(max(alpha.y * rest, 0.25 * apart), 1.0);
        sum += phMirroredAround(worldPos, L, sqrt(wide)) * NdotL;
        weight += NdotL;
    }
    return weight > 0.0 ? sum / weight
                        : phMirroredAround(worldPos, reflect(-V, N),
                                           sqrt(alpha.x));
}

struct PhPbrSurface
{
    float3 baseColor; // linear
    float metalness;
    float roughness;
    float diffuseRoughness;
    float specularWeight;
    float specularIor;
    float3 specularColor;
    float coatWeight;
    float coatRoughness;
    float coatIor;
    // What is left of white light that has gone through the coat to what is below
    // and out again, seen head on.
    float3 coatColor;
    float3 coatNormal; // as `normal`; the coat need not follow what it covers
    // A film between the coat and what is below: how much of it there is, how
    // thick, in nanometres, and its index of refraction.
    float filmWeight;
    float filmThickness;
    float filmIor;
    float fuzzWeight;
    float3 fuzzColor;
    float fuzzRoughness;
    // How much smoother it is across `tangent` than along it, 0 to 1: brushed
    // metal, whose scratches go across it, hair, satin.
    float anisotropy;
    float3 tangent; // world space; what of it goes along the surface counts
    float occlusion;
    float3 normal;   // world space, normalized
    float3 emission; // linear
#ifdef PH_SURFACE_TRANSMISSION
    // How much of what is not metal lets light through in place of scattering
    // it back, and the light that comes from behind that way.
    float transmission;
    float3 behind;
#endif
#ifdef PH_SURFACE_SUBSURFACE
    // How much of what is not metal light goes into and comes out of beside.
    float subsurface;
#endif
};

#ifdef PH_SURFACE_SUBSURFACE
// The light that goes into it there, of white; phShadePbr leaves it out.
static float3 phGiven = (float3)0.0;
#endif

#ifdef PH_SURFACE_TRANSMISSION
// How much of `behind` phShadePbr has sent on to the eye.
static float3 phSentThrough = (float3)0.0;
#endif

// Whether it is the coat that mirrors what is in the view: there is one ray for
// both. Brushed metal has none, it would have to be many.
bool phCoatMirrors(PhPbrSurface surface) { return surface.coatWeight >= 0.5; }
float3 phSeenSurface(PhPbrSurface surface)
{
    if (phCoatMirrors(surface))
        return phSeenOf(surface.coatNormal, surface.coatRoughness);
    return phSeenOf(surface.normal, surface.anisotropy > 0.0 ? 1.0 : surface.roughness);
}

// The surface with the decals there are at that place. Once for each, and not
// within a branch, where neighbouring pixels may not go along.
PhPbrSurface phDecoratedPbr(PhPbrSurface surface, float3 worldPos)
{
#ifdef PH_SURFACE_NO_TRIANGLES
    // Its neighbours on screen may be somewhere else altogether.
    const float3 across = (float3)0.0, down = (float3)0.0;
#else
    const float3 across = ddx(worldPos), down = ddy(worldPos);
#endif
    PhDecorated made;
    made.baseColor = surface.baseColor;
    made.metalness = surface.metalness;
    made.roughness = surface.roughness;
    made.normal = surface.normal;
    made.emission = surface.emission;
    made.inner = 1.0;
    made.outer = 1.0;
    phDecorate(made, worldPos, across, down);
    surface.baseColor = made.baseColor;
    surface.metalness = made.metalness;
    surface.roughness = made.roughness;
    surface.normal = made.normal;
    surface.emission = made.emission;
    surface.coatWeight *= made.outer;
    surface.filmWeight *= made.outer;
    surface.fuzzWeight *= made.outer;
    surface.anisotropy *= made.outer;
#ifdef PH_SURFACE_TRANSMISSION
    surface.transmission *= made.inner;
#endif
#ifdef PH_SURFACE_SUBSURFACE
    surface.subsurface *= made.inner;
#endif
    return surface;
}

// How many times its thickness light goes in a coat that comes in at the cosine
// `mu`.
float phCoatWay(float mu, float ior)
{
    return 1.0 / sqrt(max(1.0 - (1.0 - mu * mu) / (ior * ior), 1e-4));
}

// What the coat leaves of light that goes through it so far: `ways` is 2 for
// there and back, head on.
float3 phCoatLeaves(PhPbrSurface surface, float ways)
{
    return lerp((float3)1.0,
                pow(clamp(surface.coatColor, 1e-4, 1.0), (float3)(0.5 * ways)),
                surface.coatWeight);
}

// Of a surface that is decorated already. `V` points from the surface to the
// eye, normalized.
float3 phShadeDecorated(PhPbrSurface surface, float3 worldPos, float3 V)
{
    if (mirrorParams.x == 1.0)
        return phSeenSurface(surface);
    float3 albedo = surface.baseColor;
    float metalness = surface.metalness;
    // How much of it scatters light.
#ifdef PH_SURFACE_TRANSMISSION
    const float body = (1.0 - metalness) * (1.0 - surface.transmission);
#elif defined(PH_SURFACE_SUBSURFACE)
    const float body = (1.0 - metalness) * (1.0 - surface.subsurface);
#else
    const float body = 1.0 - metalness;
#endif
    // The lesser of what the material says and the view shows: both are of the
    // same creases.
    const float open = phAmbientOcclusion(worldPos);
    const float lamp = phLampOcclusion(open);
    float occlusion = min(surface.occlusion, open);
    float3 N = surface.normal;
    float NdotV = max(dot(N, V), 1e-4);

    float specularRoughness = clamp(surface.roughness, 0.03, 1.0);
    float alphaR = specularRoughness * specularRoughness;

    // Dielectric reflectance from the index of refraction, tinted and scaled by
    // the specular controls; metals reflect their own base colour instead.
    float dielectricF0 = phF0FromIor(max(surface.specularIor, 1.0));
    float3 F0 =
        lerp(dielectricF0 * surface.specularWeight * surface.specularColor,
             albedo, metalness);
    if (surface.filmWeight > 0.0)
        F0 = lerp(F0,
                  phFilmedF0(NdotV, F0, surface.filmThickness, surface.filmIor),
                  surface.filmWeight);
    float3 energy = phEnergyCompensation(F0, NdotV, specularRoughness);

    float coatWeight = surface.coatWeight;
    float coatRoughness = clamp(surface.coatRoughness, 0.03, 1.0);
    float coatAlpha = coatRoughness * coatRoughness;
    float coatF0 = phF0FromIor(max(surface.coatIor, 1.0));
    const float3 coatN = surface.coatNormal;
    const float coatNdotV = max(dot(coatN, V), 1e-4);
    const float2 coatSize = phEnvBRDFApprox(coatNdotV, coatRoughness);
    // What it mirrors of light that is the same all round; the rest it lets
    // through, to what is below and out again.
    const float coatMirrors = coatWeight * (coatF0 * coatSize.x + coatSize.y);
    float coatAttenuation = 1.0 - coatMirrors;
    // Clear ones leave light as it is.
    const bool tinted = coatWeight > 0.0 && any(surface.coatColor < 1.0);
    const float coatIor = max(surface.coatIor, 1.0);
    const float wayOut = tinted ? phCoatWay(coatNdotV, coatIor) : 1.0;
    // Of light that is mirrored below it, which goes in as it comes out, and of
    // light from all round that is scattered there: the mean of all ways in.
    float3 coatMirrored = (float3)1.0;
    float3 coatScattered = (float3)1.0;
    if (tinted)
    {
        coatMirrored = phCoatLeaves(surface, 2.0 * wayOut);
        const float dense = coatIor * coatIor;
        const float wayIn = 2.0 * dense * (1.0 - sqrt(max(1.0 - 1.0 / dense, 0.0)));
        coatScattered = phCoatLeaves(surface, wayIn + wayOut);
    }

    // On top of all, coat included: what it sends to the eye does not come from
    // below.
    const bool fuzzy = surface.fuzzWeight > 0.0;
    const PhAreaLobe fuzz = phFuzzLobe(NdotV, surface.fuzzRoughness);
    const float3 fuzzTint =
        surface.fuzzColor * (surface.fuzzWeight * fuzz.size.x);
    const float underFuzz = 1.0 - surface.fuzzWeight * fuzz.size.x;

    const bool stretched = surface.anisotropy > 0.0;
    const float2 alphas =
        phStretchedAlpha(specularRoughness, surface.anisotropy);
    const float3x3 ways = phAreaFrame(N, surface.tangent);
    const float3 eyeWay = float3(mul(ways, V).xy, NdotV);

#ifdef PH_SURFACE_NO_TRIANGLES
    // Its neighbours on screen may be somewhere else altogether.
    const float3 facet = N;
#else
    const float3 facet = phFacet(worldPos);
#endif
    float3 Lo = (float3)0.0;
    float3 fuzzLight = (float3)0.0;
    PhLightWalk walk = phLightsAt(worldPos);
    int i;
    while (phNextLight(walk, i))
    {
        PhLightSample light;
        if (!phSampleLight(i, worldPos, light))
            continue;

        float NdotL = phFalling(i, worldPos, N, light);
        const float coatNdotL =
            coatWeight > 0.0 ? phFalling(i, worldPos, coatN, light) : 0.0;
        const float falling = max(NdotL, coatNdotL);
        if (falling <= 0.0)
            continue;

        float shadow = phShadowFactor(i, worldPos, falling, facet);
        if (shadow <= 0.0)
            continue;

        float3 H = normalize(V + light.L);
        float NdotH = max(dot(N, H), 0.0);
        float VdotH = max(dot(V, H), 0.0);

        if (coatNdotL > 0.0)
        {
            float3 shone;
            if (phIsAreaLight(i))
            {
                const PhAreaLobe coat = phAreaLobe(coatNdotV, coatRoughness);
                shone = light.shine *
                        ((coatF0 * coat.size.x + coat.size.y) *
                         phAreaShone(i, phAreaOf(i, worldPos), light.side,
                                     coatN, V, coat));
            }
            else
            {
                const float coatF = coatF0 + (1.0 - coatF0) *
                                    pow(clamp(1.0 - VdotH, 0.0, 1.0), 5.0);
                const float coatD = phDistributionGGX(
                    max(dot(coatN, H), 0.0), coatAlpha);
                const float coatVis = phVisibilitySmithGGXCorrelated(
                    coatNdotV, coatNdotL, coatAlpha);
                shone = light.radiance * (coatD * coatVis * coatF * coatNdotL);
            }
            Lo += shone * (coatWeight * shadow * lamp);
        }
        if (NdotL <= 0.0)
            continue;

        // What the coat leaves of what this light scatters below it, and mirrors.
        const float3 coatLeaves =
            tinted ? phCoatLeaves(surface, phCoatWay(max(dot(coatN, light.L), 0.0),
                                                     coatIor) + wayOut)
                   : (float3)1.0;
        float3 F = phFresnelSchlick(VdotH, F0);
        float3 kD = ((float3)1.0 - F) * body;
        float diffuseTerm = phDiffuseOrenNayar(NdotL, NdotV, dot(light.L, V),
                                               surface.diffuseRoughness);
        float3 diffuse = kD * albedo * coatLeaves * (diffuseTerm / PH_PI);
#ifdef PH_SURFACE_SUBSURFACE
        phGiven += ((float3)1.0 - F) * coatLeaves * light.radiance *
                   (NdotL / PH_PI * shadow * lamp * coatAttenuation * underFuzz);
#endif

        if (phIsAreaLight(i))
        {
            const PhAreaShape shape = phAreaOf(i, worldPos);
            PhAreaLobe lobe = phAreaLobe(NdotV, specularRoughness);
            if (stretched)
            {
                const float2 size = lobe.size;
                lobe = phAreaStretchedLobe(NdotV, alphas, N, V, ways[0]);
                lobe.size = size;
            }
            float3 mirrored = (F0 * lobe.size.x + lobe.size.y) * energy *
                              phAreaShone(i, shape, light.side, N, V, lobe) *
                              coatMirrored * coatAttenuation;
            Lo += (diffuse * light.radiance * (NdotL * coatAttenuation) +
                   mirrored * light.shine) *
                  (shadow * lamp);
            if (fuzzy)
                fuzzLight += light.shine *
                             (phAreaShone(i, shape, light.side, N, V, fuzz) *
                              shadow * lamp);
            continue;
        }

        float D, Vis;
        if (stretched)
        {
            const float3 lightWay = float3(mul(ways, light.L).xy, NdotL);
            D = phDistributionGGXStretched(mul(ways, H), alphas);
            Vis = phVisibilitySmithGGXStretched(eyeWay, lightWay, alphas);
        }
        else
        {
            D = phDistributionGGX(NdotH, alphaR);
            Vis = phVisibilitySmithGGXCorrelated(NdotV, NdotL, alphaR);
        }
        float3 specular = D * Vis * F * energy * coatLeaves;
        float3 contribution = (diffuse + specular) * coatAttenuation;

        Lo += contribution * light.radiance * (NdotL * shadow * lamp);
        if (fuzzy)
            fuzzLight += light.radiance *
                         (phFuzzFrom(fuzz, N, V, light.L) * shadow * lamp);
    }

    // Indirect light. With an environment bound this is real image-based
    // lighting: the diffuse half reads the cosine-convolved irradiance for the
    // surface normal, the specular half reads the reflection prefiltered at
    // this roughness and weights it by the analytic BRDF response. Without one
    // it falls back to the flat ambient colour, which is the same term with all
    // the direction thrown away.
    // What the view shows of it is taken from there, and is as bright as it is
    // there: the creases round the surface do not darken it again.
    const float4 found = phMirroredHere(worldPos);
    const float4 below = phCoatMirrors(surface) ? (float4)0.0 : found;
    const float4 above = phCoatMirrors(surface) ? found : (float4)0.0;

    // Split sum: the prefiltered radiance times the BRDF's response over the
    // hemisphere. Fresnel here uses the roughness-aware form, so a rough
    // surface does not gain a rim it should not have.
    const float3 F_ibl = F0 + (max((float3)(1.0 - specularRoughness), F0) - F0) *
                                  pow(clamp(1.0 - NdotV, 0.0, 1.0), 5.0);
    const float2 dfg = phEnvBRDFApprox(NdotV, specularRoughness);
    const float3 mirrors = F_ibl * dfg.x + dfg.y;
    // Where light comes from something in the view it does not come from all
    // round. Both this and the creases tell of the same things.
    const float4 bounced = phBouncedHere(worldPos);
    const float around = min(occlusion, 1.0 - bounced.a);
    const float3 thrown = bounced.rgb * surface.occlusion;
    float3 ambient;
    if (phHasEnvironment())
    {
        float3 irradiance = phLightAround(N);
        float3 prefiltered;
        if (stretched)
            prefiltered = phMirroredStretched(worldPos, N, V, ways[0], alphas);
        else
            prefiltered =
                phMirroredAround(worldPos, reflect(-V, N), specularRoughness);
        float3 specularIBL =
            prefiltered * mirrors * coatMirrored * (1.0 - below.a);

        float3 kD_ibl = ((float3)1.0 - F_ibl) * body;
        float3 diffuseIBL = kD_ibl * albedo * coatScattered * irradiance;
#ifdef PH_SURFACE_SUBSURFACE
        phGiven += ((float3)1.0 - F_ibl) * coatScattered *
                   (irradiance * around + thrown) * (coatAttenuation * underFuzz);
#endif

        ambient = (diffuseIBL * around + specularIBL * occlusion) * coatAttenuation;
        if (coatWeight > 0.0)
            ambient += phMirroredAround(worldPos, reflect(-V, coatN),
                                        coatRoughness) *
                       (coatMirrors * occlusion * (1.0 - above.a));
    }
    else
    {
        ambient = ambientColor.rgb * albedo * coatScattered *
                  (lerp(around, occlusion, metalness) * coatAttenuation);
#ifdef PH_SURFACE_TRANSMISSION
        ambient *= lerp(1.0 - surface.transmission, 1.0, metalness);
#elif defined(PH_SURFACE_SUBSURFACE)
        ambient *= lerp(1.0 - surface.subsurface, 1.0, metalness);
        phGiven += (ambientColor.rgb * around + thrown) * coatScattered *
                   (coatAttenuation * underFuzz);
#endif
    }
    ambient += below.rgb * mirrors * coatMirrored * coatAttenuation + above.rgb * coatMirrors;
    ambient += thrown * ((float3)1.0 - F_ibl) * albedo * coatScattered * (body * coatAttenuation);
#ifdef PH_SURFACE_TRANSMISSION
    // Through the coat of this side alone.
    phSentThrough = saturate((float3)1.0 - mirrors) *
                    (tinted ? phCoatLeaves(surface, wayOut) : (float3)1.0) *
                    (surface.transmission * (1.0 - metalness) * coatAttenuation * underFuzz);
#endif
    if (fuzzy)
        ambient = ambient * underFuzz + fuzzTint * phLightAround(N) * occlusion;
#ifdef PH_SURFACE_TRANSMISSION
    ambient += surface.behind * phSentThrough;
#endif
    return ambient + Lo * underFuzz + fuzzTint * fuzzLight + surface.emission;
}

float3 phShadePbr(PhPbrSurface surface, float3 worldPos, float3 V)
{
    return phShadeDecorated(phDecoratedPbr(surface, worldPos), worldPos, V);
}

#endif // PH_PBR_SURFACE_HLSLI
