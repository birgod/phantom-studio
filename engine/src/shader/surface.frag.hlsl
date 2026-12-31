// Fragment stage for the built-in surface materials. Built once per family:
//   PH_SURFACE_UNLIT  texture * colour, no lighting
//   PH_SURFACE_LIT    Lambert + Blinn-Phong, direct light only
//   PH_SURFACE_PBR    OpenPBR-leaning microfacet model
// and PBR once more with PH_SURFACE_TRANSMISSION, for what is seen through,
// with PH_SURFACE_SUBSURFACE, for what light goes into, and with
// PH_SURFACE_PLAIN, for all that has no coat, film, fuzz or brushing, sends no
// light back to where it came from and is no thin sheet. Most have none of
// those, and what a GPU has to be ready for costs it time even where it is not
// gone into.
//
// The three share the vertex inputs, the texture-sampling helpers and (for the
// lit ones) the scene light loop, so those are written once here rather than
// copied into three files that then drift apart.

#if !defined(PH_SURFACE_UNLIT) && !defined(PH_SURFACE_LIT) && !defined(PH_SURFACE_PBR)
#error "surface.frag.hlsl needs one of PH_SURFACE_UNLIT / PH_SURFACE_LIT / PH_SURFACE_PBR"
#endif

#if defined(PH_SURFACE_LIT) || defined(PH_SURFACE_PBR)
#define PH_SURFACE_SHADED 1
// The shadow atlas, the cookie atlas and the view's occlusion are the last three
// samplers each shaded variant declares, so where they land depends on how many maps come before
// them. Lit has three, PBR has eleven plus the environment's two, and a plain one
// the first five of those: on Metal none may be declared that is not read.
#ifdef PH_SURFACE_PLAIN
#define PH_IRRADIANCE_TEX_REG t5
#define PH_IRRADIANCE_SMP_REG s5
#define PH_REFLECTION_TEX_REG t6
#define PH_REFLECTION_SMP_REG s6
#define PH_SHADOW_TEX_REG t7
#define PH_SHADOW_SMP_REG s7
#define PH_COOKIE_TEX_REG t8
#define PH_COOKIE_SMP_REG s8
#define PH_OCCLUSION_TEX_REG t9
#define PH_OCCLUSION_SMP_REG s9
#define PH_LIGHTS_REG t10
#elif defined(PH_SURFACE_PBR)
#define PH_IRRADIANCE_TEX_REG t11
#define PH_IRRADIANCE_SMP_REG s11
#define PH_REFLECTION_TEX_REG t12
#define PH_REFLECTION_SMP_REG s12
#define PH_SHADOW_TEX_REG t13
#define PH_SHADOW_SMP_REG s13
#define PH_COOKIE_TEX_REG t14
#define PH_COOKIE_SMP_REG s14
// The last there is: a stage may have sixteen.
#define PH_OCCLUSION_TEX_REG t15
#define PH_OCCLUSION_SMP_REG s15
// Buffers come after all of the pictures.
#define PH_LIGHTS_REG t16
#else
#define PH_SHADOW_TEX_REG t3
#define PH_SHADOW_SMP_REG s3
#define PH_COOKIE_TEX_REG t4
#define PH_COOKIE_SMP_REG s4
#define PH_OCCLUSION_TEX_REG t5
#define PH_OCCLUSION_SMP_REG s5
#define PH_LIGHTS_REG t6
#endif
#ifdef PH_SURFACE_PBR
#include "pbr_surface.hlsli"
#else
#include "environment.hlsli"
#include "lighting.hlsli"
#endif
#include "facing.hlsli"
#include "normal_map.hlsli"
#include "decal.hlsli"
#endif

#ifdef PH_SURFACE_SHADED
#define PH_FOG_REG b2
#else
#define PH_FOG_REG b1
#endif
#define PH_FOG_SPACE space3
#include "fog.hlsli"
#include "blended.hlsli"

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
#ifdef PH_SURFACE_UV2
    float2 secondTexCoord : TEXCOORD8;
#endif
#ifdef PH_SURFACE_SHADED
    bool frontFace : SV_IsFrontFace;
#endif
};

// ── Textures ──────────────────────────────────────────────────────────────────
// Each variant declares exactly the sampler slots its pipeline reports, so the
// binding numbers and PhSurfaceMaterial3dResource::fragmentSamplerCount() agree.

Texture2D baseColorMap : register(t0, space2);
SamplerState baseColorSmp : register(s0, space2);

#ifdef PH_SURFACE_SHADED
Texture2D normalMap : register(t1, space2);
SamplerState normalSmp : register(s1, space2);
Texture2D emissionColorMap : register(t2, space2);
SamplerState emissionColorSmp : register(s2, space2);
// The shadow atlas itself is declared by lighting.hlsli, at the register named
// above -- t3 here, t13 once PBR's own maps and the environment are counted.
#endif

#ifdef PH_SURFACE_PBR
Texture2D metalnessRoughnessMap : register(t3, space2);
SamplerState metalnessRoughnessSmp : register(s3, space2);
Texture2D geometryOcclusionMap : register(t4, space2);
SamplerState geometryOcclusionSmp : register(s4, space2);
#endif

#if defined(PH_SURFACE_PBR) && !defined(PH_SURFACE_PLAIN)
Texture2D anisotropyMap : register(t5, space2);
SamplerState anisotropySmp : register(s5, space2);
#ifdef PH_SURFACE_TRANSMISSION
// There are no more than sixteen, and glass has no fibres: in place of the two
// maps of those is what is behind.
#define PH_BEHIND_TEX_REG t6
#define PH_BEHIND_SMP_REG s6
#define PH_BEHIND_DEPTH_TEX_REG t7
#define PH_BEHIND_DEPTH_SMP_REG s7
#include "transmission.hlsli"
#include "pbr_inside.hlsli"
#elif defined(PH_SURFACE_SUBSURFACE)
// Here the light it gets, in place of the first of them.
#define PH_GIVEN_TEX_REG t6
#define PH_GIVEN_SMP_REG s6
#include "subsurface.hlsli"
#include "pbr_inside.hlsli"
Texture2D fuzzRoughnessMap : register(t7, space2);
SamplerState fuzzRoughnessSmp : register(s7, space2);
#else
Texture2D fuzzColorMap : register(t6, space2);
SamplerState fuzzColorSmp : register(s6, space2);
Texture2D fuzzRoughnessMap : register(t7, space2);
SamplerState fuzzRoughnessSmp : register(s7, space2);
#endif
Texture2D coatWeightMap : register(t8, space2);
SamplerState coatWeightSmp : register(s8, space2);
Texture2D coatRoughnessMap : register(t9, space2);
SamplerState coatRoughnessSmp : register(s9, space2);
Texture2D coatNormalMap : register(t10, space2);
SamplerState coatNormalSmp : register(s10, space2);
// The environment's two are pbr_surface.hlsli's, at the registers named above.
#endif

// ── Material parameters ───────────────────────────────────────────────────────

#ifdef PH_SURFACE_UNLIT
cbuffer MaterialBlock : register(b0, space3)
{
    float4 baseColor;   // rgb=colour, a=opacity
    int4 flags;         // x=useBaseColorMap, y=base colour map is linear
    float4 unlitParams; // x=alphaCutoff (0: none)
};
#endif

#ifdef PH_SURFACE_LIT
cbuffer MaterialBlock : register(b0, space3)
{
    float4 baseColor;     // rgb=colour, a=opacity
    float4 litParams;     // x=specular, y=shininess, z=emissionLuminance,
                          // w=alphaCutoff (0: none)
    float4 cameraPos;     // xyz=camera world position, w=facing
    float4 emissionColor; // rgb=emission
    int4 flags;           // x=useBaseColorMap, y=useNormalMap,
                          // z=useEmissionColorMap (2: it is linear), w=base
                          // colour map is linear
    float4 uvAxes[3];     // see mapUv
    float4 uvOffsets[2];  // the last: which maps lie by the second set
};
#endif

#ifdef PH_SURFACE_PBR
cbuffer MaterialBlock : register(b0, space3)
{
    float4 baseColor;      // rgb=colour, a=opacity
    float4 surfaceParams;  // x=baseMetalness, y=specularRoughness,
                           // z=geometryOcclusion, w=emissionLuminance
    float4 cameraPos;      // xyz=camera world position, w=facing
    int4 flags;            // x=useBaseColorMap, y=useNormalMap,
                           // z=useMetalnessRoughnessMap,
                           // w=useGeometryOcclusionMap
    float4 emissionColor;  // rgb=emission, w=as specularColor's, the sine
    int4 flags2;           // x=useEmissionColorMap (2: it is linear), y=base
                           // colour map is linear, z=which maps lie by the
                           // second set, w=which of the coat's there are:
                           // 1 weight, 2 roughness, 4 normal
    float4 specularParams; // x=specularWeight, y=specularIor,
                           // z=baseDiffuseRoughness, w=alphaCutoff (0: none)
    float4 specularColor;  // rgb=specular tint, w=coatRoughnessAnisotropy
                           // times the cosine of its tangent's rotation
    float4 coatParams;     // x=coatWeight, y=coatRoughness, z=coatIor,
                           // w=coatDarkening
    float4 fuzzColor;      // rgb=fuzz tint, w=fuzzWeight
    float4 detailParams;   // x=fuzzRoughness, y=specularRoughnessAnisotropy,
                           // zw=cosine and sine of the tangent's rotation
    int4 flags3;           // x=useAnisotropyMap, y=useFuzzColorMap,
                           // z=fuzz colour map is linear, w=useFuzzRoughnessMap
    float4 coatColor;      // rgb=coat tint, w=thinFilmWeight
    float4 filmParams;     // x=thinFilmThickness in nanometres, y=thinFilmIor,
                           // z=specularRetroreflection, w=how much of what goes
                           // into something thin comes out on its far side
    float4 thinColor;      // rgb=subsurfaceColor, w=subsurfaceWeight; 0 unless
                           // geometryThinWalled
    float4 uvAxes[11];     // see mapUv
    float4 uvOffsets[6];
#ifdef PH_SURFACE_TRANSMISSION
    float4 transmissionParams; // x=transmissionWeight, y=transmissionDepth,
                               // z=geometryThickness, w: 1 what is behind is
                               // there
    float4 transmissionColor;  // rgb, w=1 when the opacity counts
    float4 behindRows[4];      // PhSpotView
    float4 behindArea;
    float4 paneParams; // x=1 by the Abbe number, y: 1 geometryThinWalled
#endif
#ifdef PH_SURFACE_SUBSURFACE
    float4 subsurfaceParams; // x=subsurfaceWeight, y=how much of it comes out
                             // on the far side, z=geometryThickness, w: 1 the
                             // light is there
    float4 subsurfaceColor;
    float4 subsurfaceRadius; // rgb, metres
    float4 givenRows[4];     // PhSpotView
    float4 givenArea;
#endif
};
#endif

// ── Shared helpers ────────────────────────────────────────────────────────────

// Whether the base colour map holds linear light already (a float texture:
// a render texture, an HDR video; phHoldsLinearLight) rather than a picture
// authored for display.
bool baseColorMapLinear()
{
#if defined(PH_SURFACE_UNLIT)
    return flags.y != 0;
#elif defined(PH_SURFACE_LIT)
    return flags.w != 0;
#else
    return flags2.y != 0;
#endif
}

// What a map of colours says as linear light.
float3 mapToLinear(float3 sampled, bool isLinear)
{
    return isLinear ? sampled : pow(max(sampled, 0.0), (float3)2.2);
}

float3 baseColorToLinear(float3 sampled)
{
    return mapToLinear(sampled, baseColorMapLinear());
}

#ifdef PH_SURFACE_SHADED
// Where a map is read, by the register it is at: PhUvPlacement, the offsets two
// to a vector.
float2 mapUv(Input input, int map)
{
    float2 uv = input.texCoord;
#ifdef PH_SURFACE_UV2
    // A bit for each.
#ifdef PH_SURFACE_PBR
    const int second = flags2.z;
#else
    const int second = (int)uvOffsets[1].w;
#endif
    if (((second >> map) & 1) != 0)
        uv = input.secondTexCoord;
#endif
    const float4 offsets = uvOffsets[map / 2];
    return float2(dot(uvAxes[map].xy, uv), dot(uvAxes[map].zw, uv)) +
           (map % 2 == 0 ? offsets.xy : offsets.zw);
}

float3 ofSeenSide(Input input, float3 normal)
{
    return phIsOutside(input.frontFace, cameraPos.w) ? normal : -normal;
}

// The normal of the side that is seen.
float3 surfaceNormal(Input input)
{
    const float2 uv = mapUv(input, 1);
    float3 N = normalize(input.worldNormal);
    if (flags.y != 0)
        N = phLeantNormal(N, input.worldPos, uv,
                          phNormalOf(normalMap.Sample(normalSmp, uv).xyz));
    return ofSeenSide(input, N);
}

#if defined(PH_SURFACE_PBR) && !defined(PH_SURFACE_PLAIN)
// The coat's: the mesh's own without a map of its own, for it fills what is
// uneven below it.
float3 coatNormal(Input input)
{
    const float2 uv = mapUv(input, 10);
    float3 N = normalize(input.worldNormal);
    if ((flags2.w & 4) != 0)
        N = phLeantNormal(
            N, input.worldPos, uv,
            phNormalOf(coatNormalMap.Sample(coatNormalSmp, uv).xyz));
    return ofSeenSide(input, N);
}
#endif

float3 surfaceEmissive(Input input, float3 color, float strength, int useMap)
{
    float3 e = color * strength;
    if (useMap != 0)
        e *= mapToLinear(
            emissionColorMap.Sample(emissionColorSmp, mapUv(input, 2)).rgb,
            useMap == 2);
    return e;
}

#endif

// ── Main ──────────────────────────────────────────────────────────────────────

float4 main(Input input, out uint covered : SV_Coverage) : SV_Target
{
#ifdef PH_SURFACE_UNLIT
    float4 texColor = (flags.x != 0)
        ? baseColorMap.Sample(baseColorSmp, input.texCoord)
        : (float4)1.0;
    float4 tinted = baseColor * input.vertexColor;
    float alpha = texColor.a * tinted.a;
    // A cutout: what is not there is not drawn, depth included.
    covered = phCutOut(alpha, unlitParams.x);
    if (phLaid() == PH_LAID_DEPTH)
        return 0.0;
    // Unlit colours are authored in display space, but this target is linear
    // HDR. Decode with the same 2.2 the post chain re-encodes with, so an
    // unlit surface arrives on screen exactly as authored -- provided tone
    // mapping is off. A tone curve is a deliberate look, and it applies here
    // too: "unlit" means no lights, not no grade. A map of linear light is
    // taken as it is; the colours still decode (a power law carries the
    // product through, so a signal map gives what it always did).
    float3 texLight = (flags.x != 0) ? baseColorToLinear(texColor.rgb) : (float3)1.0;
    return phBlended(phFogged(texLight * pow(max(tinted.rgb, 0.0), (float3)2.2),
                              input.worldPos), (float3)0.0, input.worldPos, alpha);
#else

    // The fallback white texture is bound wherever a map is absent, so the
    // base colour slot is always sampled.
    float4 baseSample = baseColorMap.Sample(baseColorSmp, mapUv(input, 0));
    const float3 drawnColor = baseColorToLinear(baseSample.rgb);
    float3 albedo = drawnColor * baseColor.rgb * input.vertexColor.rgb;
    float alpha = baseColor.a * baseSample.a * input.vertexColor.a;
#ifdef PH_SURFACE_PBR
    float alphaCutoff = specularParams.w;
#else
    float alphaCutoff = litParams.w;
#endif
    // A cutout: what is not there is not drawn, depth included.
    covered = phCutOut(alpha, alphaCutoff);
    if (phLaid() == PH_LAID_DEPTH)
        return 0.0;

    float3 N = surfaceNormal(input);
    float3 V = normalize(cameraPos.xyz - input.worldPos);

#ifdef PH_SURFACE_LIT
    float specularStrength = litParams.x;
    float shininess = max(litParams.y, 1.0);
    // Of a decal its colour, its glow and what leans it: it has no roughness.
    PhDecorated made;
    made.baseColor = albedo;
    made.metalness = 0.0;
    made.roughness = 1.0;
    made.normal = N;
    made.emission = surfaceEmissive(input, emissionColor.rgb, litParams.z, flags.z);
    made.inner = 1.0;
    made.outer = 1.0;
    phDecorate(made, input.worldPos, ddx(input.worldPos), ddy(input.worldPos));
    albedo = made.baseColor;
    N = made.normal;

    const float open = phAmbientOcclusion(input.worldPos);
    const float lamp = phLampOcclusion(open);
    const float3 facet = phFacet(input.worldPos);
    float3 Lo = (float3)0.0;
    float3 shine = (float3)0.0;
    PhLightWalk walk = phLightsAt(input.worldPos);
    int i;
    while (phNextLight(walk, i))
    {
        PhLightSample light;
        if (!phSampleLight(i, input.worldPos, light))
            continue;

        float NdotL = phFalling(i, input.worldPos, N, light);
        if (NdotL <= 0.0)
            continue;

        float shadow = phShadowFactor(i, input.worldPos, NdotL, facet);
        if (shadow <= 0.0)
            continue;

        float3 H = normalize(V + phHighlightWay(i, input.worldPos, N, V, light));
        float spec = pow(max(dot(N, H), 0.0), shininess) * specularStrength;

        Lo += (albedo + (float3)spec) * light.radiance * (NdotL * shadow * lamp);
        shine += spec * light.radiance * (NdotL * shadow * lamp);
    }

    float3 ambient = ambientColor.rgb * albedo * phOpenTo(open, albedo);
    return phBlended(phFogged(ambient + Lo + made.emission, input.worldPos), shine,
                     input.worldPos, alpha);
#endif

#ifdef PH_SURFACE_PBR
    float metalness = surfaceParams.x;
    float specularRoughness = surfaceParams.y;
    if (flags.z != 0)
    {
        // glTF packing: green is roughness, blue is metalness.
        float4 mr = metalnessRoughnessMap.Sample(metalnessRoughnessSmp,
                                                 mapUv(input, 3));
        metalness *= mr.b;
        specularRoughness *= mr.g;
    }

    float occlusion = surfaceParams.z;
    if (flags.w != 0)
        occlusion *= geometryOcclusionMap.Sample(geometryOcclusionSmp,
                                                 mapUv(input, 4)).r;

    PhPbrSurface surface;
    surface.baseColor = albedo;
    surface.metalness = metalness;
    surface.roughness = specularRoughness;
    surface.diffuseRoughness = specularParams.z;
    surface.specularWeight = specularParams.x;
    surface.specularIor = specularParams.y;
    surface.specularColor = specularColor.rgb;
#ifdef PH_SURFACE_PLAIN
    surface.coatWeight = 0.0;
    surface.coatRoughness = 0.0;
    surface.coatIor = 1.0;
    surface.coatDarkening = 0.0;
    surface.coatColor = (float3)1.0;
    surface.coatNormal = N;
    surface.coatAnisotropy = 0.0;
    surface.coatTangent = float3(1.0, 0.0, 0.0);
    surface.filmWeight = 0.0;
    surface.filmThickness = 0.0;
    surface.filmIor = 1.0;
    surface.fuzzWeight = 0.0;
    surface.fuzzColor = (float3)0.0;
    surface.fuzzRoughness = 0.5;
    surface.anisotropy = 0.0;
    surface.tangent = float3(1.0, 0.0, 0.0);
    surface.retroreflection = 0.0;
    surface.thin = 0.0;
    surface.thinColor = (float3)0.0;
    surface.thinThrough = 0.0;
#else
    surface.coatWeight = coatParams.x;
    surface.coatRoughness = coatParams.y;
    surface.coatIor = coatParams.z;
    surface.coatDarkening = coatParams.w;
    surface.coatColor = coatColor.rgb;
    surface.filmWeight = coatColor.w;
    surface.filmThickness = filmParams.x;
    surface.filmIor = filmParams.y;
    surface.coatNormal = N;
    surface.coatAnisotropy = length(float2(specularColor.w, emissionColor.w));
    surface.coatTangent = float3(1.0, 0.0, 0.0);
    if (coatParams.x > 0.0)
    {
        if ((flags2.w & 1) != 0)
            surface.coatWeight *=
                coatWeightMap.Sample(coatWeightSmp, mapUv(input, 8)).r;
        if ((flags2.w & 2) != 0)
            surface.coatRoughness *=
                coatRoughnessMap.Sample(coatRoughnessSmp, mapUv(input, 9)).g;
        surface.coatNormal = coatNormal(input);
        if (surface.coatAnisotropy > 0.0)
        {
            const float3x3 along =
                phAlongTexture(surface.coatNormal, input.worldPos, input.texCoord);
            surface.coatTangent =
                along[0] * specularColor.w + along[1] * emissionColor.w;
        }
    }
    surface.fuzzWeight = fuzzColor.w;
    surface.fuzzColor = fuzzColor.rgb;
    surface.fuzzRoughness = detailParams.x;
#if !defined(PH_SURFACE_TRANSMISSION) && !defined(PH_SURFACE_SUBSURFACE)
    if (flags3.y != 0)
    {
        const float3 fibres = mapToLinear(
            fuzzColorMap.Sample(fuzzColorSmp, mapUv(input, 6)).rgb, flags3.z != 0);
        const float3 tint = surface.fuzzColor * fibres;
        // As dark as they are, so few: what is below shows then.
        const float most = max(tint.r, max(tint.g, tint.b));
        surface.fuzzWeight = min(surface.fuzzWeight * most, 1.0);
        surface.fuzzColor = most > 0.0 ? tint / most : (float3)0.0;
    }
#endif
#ifndef PH_SURFACE_TRANSMISSION
    if (flags3.w != 0)
        surface.fuzzRoughness *=
            fuzzRoughnessMap.Sample(fuzzRoughnessSmp, mapUv(input, 7)).a;
#endif
    surface.anisotropy = detailParams.y;
    surface.tangent = float3(1.0, 0.0, 0.0);
    if (detailParams.y > 0.0)
    {
        float2 way = float2(1.0, 0.0);
        if (flags3.x != 0)
        {
            const float3 drawn =
                anisotropyMap.Sample(anisotropySmp, mapUv(input, 5)).rgb;
            surface.anisotropy *= drawn.b;
            way = drawn.rg * 2.0 - 1.0;
            // None at all, but for what eight bits leave of it.
            if (dot(way, way) < 1e-3)
                way = float2(1.0, 0.0);
        }
        way = float2(way.x * detailParams.z - way.y * detailParams.w,
                     way.x * detailParams.w + way.y * detailParams.z);
        // The mesh's own way, however the maps lie on it.
        const float3x3 along =
            phAlongTexture(N, input.worldPos, input.texCoord);
        surface.tangent = along[0] * way.x + along[1] * way.y;
    }
    surface.retroreflection = filmParams.z;
    surface.thin = thinColor.w;
    // The veins of a leaf show from either side.
    surface.thinColor = thinColor.rgb * drawnColor * input.vertexColor.rgb;
    surface.thinThrough = filmParams.w;
#endif
    surface.occlusion = occlusion;
    surface.normal = N;
    surface.emission = surfaceEmissive(input, emissionColor.rgb,
                                       surfaceParams.w, flags2.x);
#ifdef PH_SURFACE_TRANSMISSION
    PhSpotView view;
    view.rows = behindRows;
    view.area = behindArea;
    surface.transmission = transmissionParams.x;
    surface.pane = paneParams.y;
    return phShadeThrough(surface, view, transmissionParams.w > 0.5, transmissionColor.rgb,
                          transmissionParams.y, transmissionParams.z, paneParams.x,
                          input.worldPos, V,
                          transmissionColor.w < 0.5 ? 1.0 : alpha);
#elif defined(PH_SURFACE_SUBSURFACE)
    PhSpotView view;
    view.rows = givenRows;
    view.area = givenArea;
    surface.subsurface = subsurfaceParams.x;
    surface.subsurfaceThrough = subsurfaceParams.y;
    surface.thickness = subsurfaceParams.z;
    return phShadeScattering(surface, view, subsurfaceParams.w > 0.5, subsurfaceColor.rgb,
                             subsurfaceRadius.rgb, input.worldPos, V, alpha);
#else
    const float3 seen = phFogged(phShadePbr(surface, input.worldPos, V), input.worldPos);
    return phBlended(seen, phShine, input.worldPos, alpha);
#endif
#endif

#endif // PH_SURFACE_UNLIT
}
