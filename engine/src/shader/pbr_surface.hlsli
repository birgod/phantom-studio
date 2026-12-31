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
#ifdef PH_SURFACE_SUBSURFACE
#include "translucent.hlsli"
#endif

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
    // How much of what light does that the coat's underside throws back down is
    // counted: what is below is darker and deeper in colour.
    float coatDarkening;
    // What is left of white light that has gone through the coat to what is below
    // and out again, seen head on.
    float3 coatColor;
    float3 coatNormal; // as `normal`; the coat need not follow what it covers
    float coatAnisotropy; // as `anisotropy` and `tangent`
    float3 coatTangent;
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
    // How much of what it mirrors goes back to where it came from instead: road
    // signs, safety vests.
    float retroreflection;
    // Of a leaf, paper, cloth, whose other side is as good as here: how much of
    // what is not metal light goes into, the colour it comes out with, and how
    // much of it comes out on the far side.
    float thin;
    float3 thinColor;
    float thinThrough;
    float occlusion;
    float3 normal;   // world space, normalized
    float3 emission; // linear
#ifdef PH_SURFACE_TRANSMISSION
    // How much of what is not metal lets light through in place of scattering
    // it back, and the light that comes from behind that way.
    float transmission;
    float3 behind;
    // Of a pane, whose far side mirrors too, 1, and what is left of light that
    // goes through it once.
    float pane;
    float3 paneLeaves;
#endif
#ifdef PH_SURFACE_SUBSURFACE
    // How much of what is not metal light goes into and comes out of beside, and
    // the colour it comes out with.
    float subsurface;
    float3 subsurfaceColor;
    // How much of it comes out on the far side of something without thickness:
    // 0 has none come through, however thin it is.
    float subsurfaceThrough;
    // In metres, where nothing else tells how thick it is, and phScatterLength's.
    float thickness;
    float3 scatterLengths;
#endif
};

#ifdef PH_SURFACE_SUBSURFACE
// The light that goes into it there, of white; phShadePbr leaves it out.
static float3 phGiven = (float3)0.0;
// And what is left here of what goes into its far side, likewise.
static float3 phGivenBehind = (float3)0.0;
#endif

#ifdef PH_SURFACE_TRANSMISSION
// How much of `behind` phShadePbr has sent on to the eye.
static float3 phSentThrough = (float3)0.0;
#endif

// Whether it is the coat that mirrors what is in the view: there is one ray for
// both. What is drawn out has none, it would have to be many.
bool phCoatMirrors(PhPbrSurface surface) { return surface.coatWeight >= 0.5; }

// What of the light phShadePbr last came to the surface mirrors.
static float3 phShine = (float3)0.0;

// How rough what is below the coat looks: light goes in and out through it.
float phRoughnessBelow(PhPbrSurface surface)
{
    const float2 squares = float2(surface.roughness, surface.coatRoughness) *
                           float2(surface.roughness, surface.coatRoughness);
    const float both = min(squares.x * squares.x + 2.0 * squares.y * squares.y, 1.0);
    return lerp(surface.roughness, sqrt(sqrt(both)), surface.coatWeight);
}

// That much rougher where it bends a lot from one pixel to the next: a highlight
// smaller than a pixel would come and go as things move. What there is of it is
// spread instead (Tokuyoshi and Kaplanyan, "Improved Geometric Specular
// Antialiasing", 2019). Not within a branch.
float phSteady(float roughness, float3 N)
{
#ifdef PH_SURFACE_NO_TRIANGLES
    // Its neighbours on screen may be somewhere else altogether.
    return roughness;
#else
    const float3 across = ddx(N), down = ddy(N);
    const float bends = environmentTint.w * (dot(across, across) + dot(down, down));
    const float alpha = roughness * roughness;
    return bends > 0.0 ? sqrt(sqrt(saturate(alpha * alpha + min(2.0 * bends, 0.18))))
                       : roughness;
#endif
}

float3 phSeenSurface(PhPbrSurface surface)
{
    if (phCoatMirrors(surface))
        return phSeenOf(surface.coatNormal,
                        surface.coatAnisotropy > 0.0 ? 1.0 : surface.coatRoughness);
    return phSeenOf(surface.normal,
                    surface.anisotropy > 0.0 ? 1.0 : phRoughnessBelow(surface));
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
    surface.retroreflection *= made.outer;
    surface.thin *= made.inner;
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

// What is below the coat, by what the coat's underside throws back at it: OpenPBR's
// coat_darkening. `F0` is what the coat mirrors head on.
float3 phDarkenedBelow(PhPbrSurface surface, float F0)
{
    const float amount = surface.coatWeight * surface.coatDarkening;
    if (amount <= 0.0)
        return (float3)1.0;
    const float ior = max(surface.coatIor, 1.0);
    const float back = 1.0 - (1.0 - F0) / (ior * ior);
    float3 color = lerp(surface.baseColor, surface.thinColor, surface.thin);
#ifdef PH_SURFACE_SUBSURFACE
    color = lerp(color, surface.subsurfaceColor, surface.subsurface);
#endif
    color = lerp(color, surface.baseColor * surface.specularWeight, surface.metalness);
    return lerp((float3)1.0, (1.0 - back) / (1.0 - saturate(color) * back), amount);
}

#ifdef PH_SURFACE_TRANSMISSION
// What both sides of a pane mirror of light, back and forth between them, that
// each mirrors `one` of; `leaves` is left of what goes through once.
float3 phOfBothSides(float3 one, float3 leaves)
{
    const float3 twice = leaves * leaves;
    const float3 goes = 1.0 - one;
    return one + goes * goes * twice * one / max(1.0 - one * one * twice, 1e-4);
}
#endif

// What is below the coat mirrors, compensated and by how much of it is metal.
// `passes` is what it leaves of light for what is not metal to scatter.
PhMirror phMirrorBelow(PhPbrSurface surface, float NdotV, float roughness, float2 size,
                       out float3 passes)
{
    // Under a coat it borders on that and not on air. Which of the two is the
    // denser does not matter head on, and inside there is no angle at which all
    // is mirrored: it is as if it were always the lower.
    const float ior = max(surface.specularIor, 1.0);
    const float across = ior / max(surface.coatIor, 1.0);
    const float seen = lerp(ior, max(across, 1.0 / across), surface.coatWeight);
    const float weak = min(phF0FromIor(seen) * surface.specularWeight, 0.99999);

    PhMirror other;
    other.head = (float3)weak;
    other.rim = (float3)phF90OfDielectric(weak);
    other.dip = (float3)0.0;
    PhMirror metal;
    metal.head = surface.baseColor;
    metal.rim = (float3)1.0;
    metal.dip = phDipOf(metal.head, metal.rim, surface.specularColor);
    if (surface.filmWeight > 0.0)
    {
        // Its colours are in what is mirrored head on, for this angle; the film
        // is there whatever is below it.
        const float film = surface.filmWeight;
        if (surface.metalness < 1.0)
            other.head = lerp(other.head, phFilmedF0(NdotV, other.head, surface.filmThickness,
                                                     surface.filmIor), film);
        if (surface.metalness > 0.0)
            metal.head = lerp(metal.head, phFilmedF0(NdotV, metal.head, surface.filmThickness,
                                                     surface.filmIor), film);
        other.rim = lerp(other.rim, (float3)1.0, film);
        metal.dip *= 1.0 - film;
    }
#ifdef PH_SURFACE_TRANSMISSION
    if (surface.pane > 0.0)
    {
        const float share = surface.pane * surface.transmission;
        other.head = lerp(other.head, phOfBothSides(other.head, surface.paneLeaves), share);
        other.rim = lerp(other.rim, phOfBothSides(other.rim, surface.paneLeaves), share);
    }
#endif
    const float3 more = phEnergyCompensation(other.head, other.rim, size);
    passes = saturate(1.0 - (other.head * size.x + other.rim * size.y) * more);

    // A sum of the two, so all that they come to is as well.
    const float share = surface.metalness;
    const float3 one = more * surface.specularColor * (1.0 - share);
    const float3 two = phEnergyCompensation(metal.head, metal.rim, size) *
                       (surface.specularWeight * share);
    PhMirror both;
    both.head = other.head * one + metal.head * two;
    both.rim = other.rim * one + metal.rim * two;
    both.dip = metal.dip * two;
    return both;
}

// How a surface looks to a light without a surface of its own: `V` is the way to
// the eye, or for what goes back to where it came from that on the light's side.
float3 phHighlight(PhMirror mirror, PhLightSample light, float3 N, float3 V,
                   float NdotV, float NdotL, float alpha, bool stretched,
                   float2 alphas, float3x3 ways)
{
    const float3 H = normalize(V + light.L);
    const float VdotH = max(dot(V, H), 0.0);
    float D, Vis;
    if (stretched)
    {
        const float3 eyeWay = float3(mul(ways, V).xy, NdotV);
        const float3 lightWay = float3(mul(ways, light.L).xy, NdotL);
        const float2 wide = phAlphaOf(light, alphas);
        D = phDistributionGGXStretched(mul(ways, H), wide);
        Vis = phVisibilitySmithGGXStretched(eyeWay, lightWay, wide);
    }
    else
    {
        const float wide = phAlphaOf(light, alpha).x;
        D = phDistributionGGX(max(dot(N, H), 0.0), wide);
        Vis = phVisibilitySmithGGXCorrelated(NdotV, NdotL, wide);
    }
    return D * Vis * phMirrorAt(mirror, VdotH);
}

// Of a surface that is decorated already. `V` points from the surface to the
// eye, normalized.
float3 phShadeDecorated(PhPbrSurface surface, float3 worldPos, float3 V)
{
    if (mirrorParams.x == 1.0)
        return phSeenSurface(surface);
    float metalness = surface.metalness;
    // Of a thin one some is what comes out again on this side of light that went
    // in.
    const float3 albedo =
        lerp(surface.baseColor, surface.thinColor * (1.0 - surface.thinThrough),
             surface.thin * (1.0 - metalness));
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

    float specularRoughness = phSteady(clamp(phRoughnessBelow(surface), 0.03, 1.0), N);
    float alphaR = specularRoughness * specularRoughness;

    // What it mirrors, and what that leaves for the rest: all that is below takes
    // what the one above does not send back, whichever way the light comes.
    const float2 size = phAreaSize(NdotV, specularRoughness);
    float3 passes;
    const PhMirror mirror =
        phMirrorBelow(surface, NdotV, specularRoughness, size, passes);
    const float3 mirrors = phMirrorOfAll(mirror, size, NdotV, specularRoughness);

    float coatWeight = surface.coatWeight;
    float coatRoughness =
        phSteady(clamp(surface.coatRoughness, 0.03, 1.0), surface.coatNormal);
    float coatAlpha = coatRoughness * coatRoughness;
    float coatF0 = phF0FromIor(max(surface.coatIor, 1.0));
    const float3 coatN = surface.coatNormal;
    const float coatNdotV = max(dot(coatN, V), 1e-4);
    const float coatF90 = phF90OfDielectric(coatF0);
    const float2 coatSize = phAreaSize(coatNdotV, coatRoughness);
    const float coatEnergy =
        phEnergyCompensation((float3)coatF0, (float3)coatF90, coatSize).x;
    // What it mirrors of light that is the same all round; the rest it lets
    // through, to what is below and out again.
    const float coatMirrors = coatWeight * coatEnergy *
                              (coatF0 * coatSize.x + coatF90 * coatSize.y);
    // What gets by it, to and from what is below.
    const float3 coatAttenuation = (1.0 - coatMirrors) * phDarkenedBelow(surface, coatF0);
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
    const bool coatStretched = coatWeight > 0.0 && surface.coatAnisotropy > 0.0;
    const float2 coatAlphas =
        phStretchedAlpha(coatRoughness, surface.coatAnisotropy);
    const float3x3 coatWays = phAreaFrame(coatN, surface.coatTangent);
    const float3 coatEyeWay = float3(mul(coatWays, V).xy, coatNdotV);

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
    // MaterialX's way of having light go back: as if the eye were across.
    const float retro = surface.retroreflection;
    const float3 across = retro > 0.0 ? reflect(-V, N) : V;

    // What falls on its other side and comes out on this.
    float3 behindLo = (float3)0.0;
#ifdef PH_SURFACE_SUBSURFACE
    // The pass that draws what each point is given has no use for it.
    const bool fromBehind = surface.subsurfaceThrough > 0.0 && surface.subsurface > 0.0 &&
                            mirrorParams.w <= 0.5;
#else
    const bool fromBehind = surface.thin * surface.thinThrough > 0.0;
#endif

#ifdef PH_SURFACE_NO_TRIANGLES
    // Its neighbours on screen may be somewhere else altogether.
    const float3 facet = N;
#else
    const float3 facet = phFacet(worldPos);
#endif
    float3 Lo = (float3)0.0;
    float3 mirroredLo = (float3)0.0; // what of that it mirrors
    float3 fuzzLight = (float3)0.0;
    PhLightWalk walk = phLightsAt(worldPos);
    int i;
    while (phNextLight(walk, i))
    {
        PhLightSample light;
        if (!phSampleLight(i, worldPos, light))
            continue;

        const float3 falls =
            phFallingOnAll(i, worldPos, N, coatN, coatWeight > 0.0, fromBehind, light);
        const float NdotL = falls.x;
        const float coatNdotL = falls.y;
        const float back = falls.z;
        const float falling = max(NdotL, coatNdotL);
#ifdef PH_SURFACE_SUBSURFACE
        if (back > 0.0)
            behindLo += light.radiance * back *
                        phThroughInside(i, worldPos, surface.scatterLengths,
                                        surface.thickness);
        if (falling <= 0.0)
            continue;
#else
        if (max(falling, back) <= 0.0)
            continue;
#endif
        // Of a sheet it is the same on both sides, but for what the view shows.
        float shadow =
            phShadowBehind(i, worldPos, falling > 0.0 ? falling : back, facet);
#ifndef PH_SURFACE_SUBSURFACE
        behindLo += light.radiance * (back * shadow);
#endif
        shadow = min(shadow, phShadowSeen(i));
        if (falling <= 0.0 || shadow <= 0.0)
            continue;

        float3 H = normalize(V + light.L);
        float VdotH = max(dot(V, H), 0.0);

        // Of a surface light, how much each of what is there mirrors of what its
        // points send: the coat, what is below it, that again of what goes back
        // to where it came from, and the fuzz.
        const bool isArea = phIsAreaLight(i);
        float3 byCoat = (float3)0.0;
        float3 byBelow = (float3)0.0;
        float3 byBack = (float3)0.0;
        float3 byFuzz = (float3)0.0;
        if (isArea)
        {
            const PhAreaShape shape = phAreaOf(i, worldPos);
            [loop] for (int k = 0; k < 4; ++k)
            {
                const bool isThere = k == 0   ? coatNdotL > 0.0
                                     : k == 1 ? NdotL > 0.0
                                     : k == 2 ? NdotL > 0.0 && retro > 0.0
                                              : NdotL > 0.0 && fuzzy;
                if (!isThere)
                    continue;
                PhAreaLobe lobe = fuzz;
                const float3 eye = k == 2 ? across : V;
                if (k < 3)
                {
                    const bool draws = k == 0 ? coatStretched : stretched;
                    const float2 wide = k == 0 ? coatAlphas : alphas;
                    lobe = phAreaLobe(k == 0 ? coatNdotV : NdotV,
                                      draws    ? sqrt(sqrt(wide.x * wide.y))
                                      : k == 0 ? coatRoughness
                                               : specularRoughness);
                    if (draws)
                        lobe = phAreaStretched(lobe, wide, k == 0 ? coatN : N, eye,
                                               k == 0 ? coatWays[0] : ways[0]);
                }
                const float3 shone =
                    phAreaShone(i, shape, light.side, k == 0 ? coatN : N, eye, lobe);
                if (k == 0)
                    byCoat = shone * (coatF0 * coatSize.x + coatF90 * coatSize.y);
                else if (k == 1)
                    byBelow = shone;
                else if (k == 2)
                    byBack = shone;
                else
                    byFuzz = shone;
            }
        }

        if (coatNdotL > 0.0)
        {
            float3 shone;
            if (isArea)
                shone = light.shine * byCoat;
            else
            {
                const float coatF = coatF0 + (coatF90 - coatF0) *
                                    pow(clamp(1.0 - VdotH, 0.0, 1.0), 5.0);
                float coatD, coatVis;
                if (coatStretched)
                {
                    const float3 lightWay =
                        float3(mul(coatWays, light.L).xy, coatNdotL);
                    const float2 coatWide = phAlphaOf(light, coatAlphas);
                    coatD = phDistributionGGXStretched(mul(coatWays, H), coatWide);
                    coatVis = phVisibilitySmithGGXStretched(coatEyeWay, lightWay,
                                                            coatWide);
                }
                else
                {
                    const float coatWide = phAlphaOf(light, coatAlpha).x;
                    coatD = phDistributionGGX(max(dot(coatN, H), 0.0), coatWide);
                    coatVis = phVisibilitySmithGGXCorrelated(coatNdotV, coatNdotL,
                                                             coatWide);
                }
                shone = light.radiance * (coatD * coatVis * coatF * coatNdotL);
            }
            shone *= coatWeight * coatEnergy * shadow * lamp;
            Lo += shone;
            mirroredLo += shone;
        }
        if (NdotL <= 0.0)
            continue;

        // What the coat leaves of what this light scatters below it, and mirrors.
        const float3 coatLeaves =
            tinted ? phCoatLeaves(surface, phCoatWay(max(dot(coatN, light.L), 0.0),
                                                     coatIor) + wayOut)
                   : (float3)1.0;
        const float3 diffuse =
            phDiffuse(albedo, NdotL, NdotV, dot(light.L, V), surface.diffuseRoughness) *
            passes * coatLeaves * (body / PH_PI);
#ifdef PH_SURFACE_SUBSURFACE
        phGiven += passes * coatLeaves * light.radiance * coatAttenuation *
                   (NdotL / PH_PI * shadow * lamp * underFuzz);
#endif

        if (isArea)
        {
            const float3 mirrored = mirrors * lerp(byBelow, byBack, retro) *
                                    coatMirrored * coatAttenuation;
            Lo += (diffuse * light.radiance * (NdotL * coatAttenuation) +
                   mirrored * light.shine) *
                  (shadow * lamp);
            mirroredLo += mirrored * light.shine * (shadow * lamp);
            if (fuzzy)
                fuzzLight += light.shine * (byFuzz * shadow * lamp);
            continue;
        }

        float3 specular = phHighlight(mirror, light, N, V, NdotV, NdotL, alphaR,
                                      stretched, alphas, ways);
        if (retro > 0.0)
            specular = lerp(specular,
                            phHighlight(mirror, light, N, across, NdotV, NdotL, alphaR,
                                        stretched, alphas, ways),
                            retro);
        specular *= coatLeaves;
        float3 contribution = (diffuse + specular) * coatAttenuation;

        Lo += contribution * light.radiance * (NdotL * shadow * lamp);
        mirroredLo += specular * coatAttenuation * light.radiance * (NdotL * shadow * lamp);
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
    float4 below = phCoatMirrors(surface) ? (float4)0.0 : found;
    const float4 above = phCoatMirrors(surface) ? found : (float4)0.0;

    // Split sum: the prefiltered radiance times `mirrors`, the BRDF's response
    // over the hemisphere; and what it scatters of light from all round.
    const float3 scatters = phDiffuseOfAll(albedo, NdotV, surface.diffuseRoughness) *
                            passes * coatScattered * body;
    // Where light comes from something in the view it does not come from all
    // round. Both this and the creases tell of the same things.
    const float4 bounced = phBouncedHere(worldPos);
    const float around = min(occlusion, 1.0 - bounced.a);
    const float3 thrown = bounced.rgb * surface.occlusion;
    const float3 openBelow =
        phOpenTo(phOpenToMirror(occlusion, NdotV, alphaR), mirrors);
    const float openAbove = phOpenToMirror(occlusion, coatNdotV, coatAlpha);
    const float3 openAround = phOpenTo(around, albedo);
    float3 ambient;
    float3 mirroredAround; // what of that it mirrors
    if (phHasEnvironment())
    {
        float3 irradiance = phLightAround(N);
        float3 prefiltered;
        if (stretched)
            prefiltered = phMirroredStretched(worldPos, N, V, ways[0], alphas);
        else
            prefiltered =
                phMirroredAround(worldPos, reflect(-V, N), specularRoughness);
        prefiltered *= 1.0 - below.a;
        if (retro > 0.0)
            prefiltered = lerp(prefiltered,
                               phMirroredAround(worldPos, V, specularRoughness), retro);
        float3 specularIBL = prefiltered * mirrors * coatMirrored;

        const float3 diffuseIBL = scatters * irradiance;
#ifdef PH_SURFACE_SUBSURFACE
        phGiven += passes * coatScattered *
                   (irradiance * phOpenTo(around, surface.subsurfaceColor) + thrown) *
                   coatAttenuation * underFuzz;
#endif

        ambient = (diffuseIBL * openAround + specularIBL * openBelow) * coatAttenuation;
        mirroredAround = specularIBL * openBelow * coatAttenuation;
        if (coatWeight > 0.0)
        {
            float3 onCoat;
            if (coatStretched)
                onCoat = phMirroredStretched(worldPos, coatN, V, coatWays[0], coatAlphas);
            else
                onCoat = phMirroredAround(worldPos, reflect(-V, coatN), coatRoughness);
            onCoat *= coatMirrors * openAbove * (1.0 - above.a);
            ambient += onCoat;
            mirroredAround += onCoat;
        }
    }
    else
    {
        ambient = ambientColor.rgb * albedo * coatScattered * coatAttenuation *
                  (lerp(openAround, openBelow, metalness) *
                   lerp(1.0, surface.specularWeight, metalness));
#ifdef PH_SURFACE_TRANSMISSION
        ambient *= lerp(1.0 - surface.transmission, 1.0, metalness);
#elif defined(PH_SURFACE_SUBSURFACE)
        ambient *= lerp(1.0 - surface.subsurface, 1.0, metalness);
        phGiven += (ambientColor.rgb * phOpenTo(around, surface.subsurfaceColor) + thrown) *
                   coatScattered * coatAttenuation * underFuzz;
#endif
        mirroredAround = ambient * metalness;
    }
    // What the view shows is what it would mirror, and none of what goes back.
    below.rgb *= 1.0 - retro;
    const float3 mirroredHere =
        below.rgb * mirrors * coatMirrored * coatAttenuation + above.rgb * coatMirrors;
    ambient += mirroredHere;
    phShine = (mirroredLo + mirroredAround + mirroredHere) * underFuzz;
    ambient += thrown * scatters * coatAttenuation;
    if (fromBehind)
    {
        // It goes out through what is on top of this side alone. The creases are
        // those of this side, too, for of the other nobody knows any.
        const float3 leaves = coatAttenuation *
                              (tinted ? phCoatLeaves(surface, wayOut) : (float3)1.0);
        const float3 round = phLightAround(-N) *
                             (phHasEnvironment() ? passes : (float3)1.0) * occlusion;
        behindLo *= passes / PH_PI;
#ifdef PH_SURFACE_SUBSURFACE
        phGivenBehind = (behindLo + round * phLeftInside(surface.thickness,
                                                         surface.scatterLengths)) *
                        leaves * underFuzz;
#else
        ambient += (behindLo + round) * leaves * surface.thinColor *
                   (surface.thin * surface.thinThrough * body);
#endif
    }
#ifdef PH_SURFACE_TRANSMISSION
    // Through the coat of this side alone.
    phSentThrough = passes * coatAttenuation *
                    (tinted ? phCoatLeaves(surface, wayOut) : (float3)1.0) *
                    (surface.transmission * (1.0 - metalness) * underFuzz);
#endif
    if (fuzzy)
        ambient = ambient * underFuzz + fuzzTint * phLightAround(N) * occlusion;
#ifdef PH_SURFACE_TRANSMISSION
    ambient += surface.behind * phSentThrough;
#endif
    // What shines below the coat goes out through it.
    const float gets = (1.0 - coatF0) * (1.0 - pow(1.0 - saturate(coatNdotV), 5.0));
    const float3 leaving = lerp((float3)1.0, surface.coatColor * gets, coatWeight);
    return ambient + Lo * underFuzz + fuzzTint * fuzzLight + surface.emission * leaving;
}

float3 phShadePbr(PhPbrSurface surface, float3 worldPos, float3 V)
{
    return phShadeDecorated(phDecoratedPbr(surface, worldPos), worldPos, V);
}

#endif // PH_PBR_SURFACE_HLSLI
