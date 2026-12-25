// Fragment stage for the built-in surface materials. Built once per family:
//   PH_SURFACE_UNLIT  texture * colour, no lighting
//   PH_SURFACE_LIT    Lambert + Blinn-Phong, direct light only
//   PH_SURFACE_PBR    OpenPBR-leaning microfacet model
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
// them. Lit has three, PBR has five plus the environment's two.
#ifdef PH_SURFACE_PBR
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
#else
#define PH_SHADOW_TEX_REG t3
#define PH_SHADOW_SMP_REG s3
#define PH_COOKIE_TEX_REG t4
#define PH_COOKIE_SMP_REG s4
#define PH_OCCLUSION_TEX_REG t5
#define PH_OCCLUSION_SMP_REG s5
#endif
#ifdef PH_SURFACE_PBR
#include "pbr_surface.hlsli"
#else
#include "environment.hlsli"
#include "lighting.hlsli"
#endif
#include "normal_map.hlsli"
#endif

#ifdef PH_SURFACE_SHADED
#define PH_FOG_REG b2
#else
#define PH_FOG_REG b1
#endif
#define PH_FOG_SPACE space3
#include "fog.hlsli"

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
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
// above -- t3 here, t7 once PBR's own maps and the environment are counted.
#endif

#ifdef PH_SURFACE_PBR
Texture2D metalnessRoughnessMap : register(t3, space2);
SamplerState metalnessRoughnessSmp : register(s3, space2);
Texture2D geometryOcclusionMap : register(t4, space2);
SamplerState geometryOcclusionSmp : register(s4, space2);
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
    float4 cameraPos;     // xyz=camera world position, w=1 when mirrored
    float4 emissionColor; // rgb=emission
    int4 flags;           // x=useBaseColorMap, y=useNormalMap,
                          // z=useEmissionColorMap, w=base colour map is linear
    float4 uvScaleOffset; // xy=scale, zw=offset
};
#endif

#ifdef PH_SURFACE_PBR
cbuffer MaterialBlock : register(b0, space3)
{
    float4 baseColor;      // rgb=colour, a=opacity
    float4 surfaceParams;  // x=baseMetalness, y=specularRoughness,
                           // z=geometryOcclusion, w=emissionLuminance
    float4 cameraPos;      // xyz=camera world position, w=1 when mirrored
    int4 flags;            // x=useBaseColorMap, y=useNormalMap,
                           // z=useMetalnessRoughnessMap,
                           // w=useGeometryOcclusionMap
    float4 emissionColor;  // rgb=emission
    int4 flags2;           // x=useEmissionColorMap, y=base colour map is linear
    float4 uvScaleOffset;  // xy=scale, zw=offset
    float4 specularParams; // x=specularWeight, y=specularIor,
                           // z=baseDiffuseRoughness, w=alphaCutoff (0: none)
    float4 specularColor;  // rgb=specular tint
    float4 coatParams;     // x=coatWeight, y=coatRoughness, z=coatIor
    float4 fuzzColor;      // rgb=fuzz tint, w=fuzzWeight
    float4 detailParams;   // x=fuzzRoughness, y=specularRoughnessAnisotropy,
                           // zw=cosine and sine of the tangent's rotation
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

// A base colour sample as linear light.
float3 baseColorToLinear(float3 sampled)
{
    return baseColorMapLinear() ? sampled : pow(max(sampled, 0.0), (float3)2.2);
}

#ifdef PH_SURFACE_UNLIT
float2 surfaceUv(Input input) { return input.texCoord; }
#else
float2 surfaceUv(Input input)
{
    return input.texCoord * uvScaleOffset.xy + uvScaleOffset.zw;
}
#endif

#ifdef PH_SURFACE_SHADED
// The normal of the side that is seen.
float3 surfaceNormal(Input input, float2 uv)
{
    float3 N = normalize(input.worldNormal);
    if (flags.y != 0)
        N = phLeantNormal(N, input.worldPos, uv,
                          phNormalOf(normalMap.Sample(normalSmp, uv).xyz));
    // What is mirrored has its triangles the other way round.
    return input.frontFace == (cameraPos.w < 0.5) ? N : -N;
}

float3 surfaceEmissive(float2 uv, float3 color, float strength, bool useMap)
{
    float3 e = color * strength;
    if (useMap)
        e *= emissionColorMap.Sample(emissionColorSmp, uv).rgb;
    return e;
}

#endif

// ── Main ──────────────────────────────────────────────────────────────────────

float4 main(Input input) : SV_Target
{
    float2 uv = surfaceUv(input);

#ifdef PH_SURFACE_UNLIT
    float4 texColor = (flags.x != 0)
        ? baseColorMap.Sample(baseColorSmp, uv)
        : (float4)1.0;
    float4 tinted = baseColor * input.vertexColor;
    float alpha = texColor.a * tinted.a;
    // A cutout: what is not there is not drawn, depth included.
    if (unlitParams.x > 0.0 && alpha < unlitParams.x)
        discard;
    // Unlit colours are authored in display space, but this target is linear
    // HDR. Decode with the same 2.2 the post chain re-encodes with, so an
    // unlit surface arrives on screen exactly as authored -- provided tone
    // mapping is off. A tone curve is a deliberate look, and it applies here
    // too: "unlit" means no lights, not no grade. A map of linear light is
    // taken as it is; the colours still decode (a power law carries the
    // product through, so a signal map gives what it always did).
    float3 texLight = (flags.x != 0) ? baseColorToLinear(texColor.rgb) : (float3)1.0;
    return float4(phFogged(texLight * pow(max(tinted.rgb, 0.0), (float3)2.2),
                           input.worldPos), alpha);
#else

    // The fallback white texture is bound wherever a map is absent, so the
    // base colour slot is always sampled.
    float4 baseSample = baseColorMap.Sample(baseColorSmp, uv);
    float3 albedo = baseColorToLinear(baseSample.rgb) * baseColor.rgb *
                    input.vertexColor.rgb;
    float alpha = baseColor.a * baseSample.a * input.vertexColor.a;
#ifdef PH_SURFACE_PBR
    float alphaCutoff = specularParams.w;
#else
    float alphaCutoff = litParams.w;
#endif
    // A cutout: what is not there is not drawn, depth included.
    if (alphaCutoff > 0.0 && alpha < alphaCutoff)
        discard;

    float3 N = surfaceNormal(input, uv);
    float3 V = normalize(cameraPos.xyz - input.worldPos);

#ifdef PH_SURFACE_LIT
    float specularStrength = litParams.x;
    float shininess = max(litParams.y, 1.0);

    const float open = phAmbientOcclusion(input.worldPos);
    const float lamp = phLampOcclusion(open);
    const float3 facet = phFacet(input.worldPos);
    float3 Lo = (float3)0.0;
    for (int i = 0; i < lightCount.x; ++i)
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
    }

    float3 ambient = ambientColor.rgb * albedo * open;
    float3 emissive = surfaceEmissive(uv, emissionColor.rgb, litParams.z,
                                      flags.z != 0);
    return float4(phFogged(ambient + Lo + emissive, input.worldPos), alpha);
#endif

#ifdef PH_SURFACE_PBR
    float metalness = surfaceParams.x;
    float specularRoughness = surfaceParams.y;
    if (flags.z != 0)
    {
        // glTF packing: green is roughness, blue is metalness.
        float4 mr = metalnessRoughnessMap.Sample(metalnessRoughnessSmp, uv);
        metalness *= mr.b;
        specularRoughness *= mr.g;
    }

    float occlusion = surfaceParams.z;
    if (flags.w != 0)
        occlusion *= geometryOcclusionMap.Sample(geometryOcclusionSmp, uv).r;

    PhPbrSurface surface;
    surface.baseColor = albedo;
    surface.metalness = metalness;
    surface.roughness = specularRoughness;
    surface.diffuseRoughness = specularParams.z;
    surface.specularWeight = specularParams.x;
    surface.specularIor = specularParams.y;
    surface.specularColor = specularColor.rgb;
    surface.coatWeight = coatParams.x;
    surface.coatRoughness = coatParams.y;
    surface.coatIor = coatParams.z;
    surface.fuzzWeight = fuzzColor.w;
    surface.fuzzColor = fuzzColor.rgb;
    surface.fuzzRoughness = detailParams.x;
    surface.anisotropy = detailParams.y;
    surface.tangent = float3(1.0, 0.0, 0.0);
    if (detailParams.y > 0.0)
    {
        const float3x3 along = phAlongTexture(N, input.worldPos, uv);
        surface.tangent =
            along[0] * detailParams.z + along[1] * detailParams.w;
    }
    surface.occlusion = occlusion;
    surface.normal = N;
    surface.emission = surfaceEmissive(uv, emissionColor.rgb, surfaceParams.w,
                                       flags2.x != 0);
    return float4(phFogged(phShadePbr(surface, input.worldPos, V), input.worldPos),
                  alpha);
#endif

#endif // PH_SURFACE_UNLIT
}
