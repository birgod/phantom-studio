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
// The shadow atlas and the cookie atlas are the last two samplers each shaded
// variant declares, so where they land depends on how many maps come before
// them. Lit has three, PBR has five plus the environment's two.
#ifdef PH_SURFACE_PBR
#define PH_SHADOW_TEX_REG t7
#define PH_SHADOW_SMP_REG s7
#define PH_COOKIE_TEX_REG t8
#define PH_COOKIE_SMP_REG s8
#else
#define PH_SHADOW_TEX_REG t3
#define PH_SHADOW_SMP_REG s3
#define PH_COOKIE_TEX_REG t4
#define PH_COOKIE_SMP_REG s4
#endif
#include "brdf.hlsli"
#include "environment.hlsli"
#include "lighting.hlsli"
#endif

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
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

// Prefiltered scene environment. Bound for every lit material, standing in for
// the light arriving from directions no light source accounts for.
Texture2D envIrradianceMap : register(t5, space2);
SamplerState envIrradianceSmp : register(s5, space2);
Texture2D envReflectionMap : register(t6, space2);
SamplerState envReflectionSmp : register(s6, space2);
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
    float4 cameraPos;     // xyz=camera world position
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
    float4 cameraPos;      // xyz=camera world position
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
// Tangent frame derived from screen-space derivatives, so a mesh needs no
// authored tangents to take a normal map.
float3 surfaceNormal(Input input, float2 uv)
{
    float3 N = normalize(input.worldNormal);
    if (flags.y == 0)
        return N;

    float3 tangentNormal = normalMap.Sample(normalSmp, uv).xyz * 2.0 - 1.0;

    float3 Q1 = ddx(input.worldPos);
    float3 Q2 = ddy(input.worldPos);
    float2 st1 = ddx(uv);
    float2 st2 = ddy(uv);

    float3 T = normalize(Q1 * st2.y - Q2 * st1.y);
    float3 B = -normalize(cross(N, T));
    // GLSL mat3(T,B,N) has columns T,B,N; HLSL float3x3(T,B,N) has rows T,B,N,
    // so mul(tangentNormal, TBN) reproduces GLSL's TBN * tangentNormal.
    float3x3 TBN = float3x3(T, B, N);
    return normalize(mul(tangentNormal, TBN));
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
    return float4(texLight * pow(max(tinted.rgb, 0.0), (float3)2.2), alpha);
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
    float NdotV = max(dot(N, V), 1e-4);

#ifdef PH_SURFACE_LIT
    float specularStrength = litParams.x;
    float shininess = max(litParams.y, 1.0);

    float3 Lo = (float3)0.0;
    for (int i = 0; i < lightCount.x; ++i)
    {
        PhLightSample light;
        if (!phSampleLight(i, input.worldPos, light))
            continue;

        float NdotL = max(dot(N, light.L), 0.0);
        if (NdotL <= 0.0)
            continue;

        float shadow = phShadowFactor(i, input.worldPos, NdotL);
        if (shadow <= 0.0)
            continue;

        float3 H = normalize(V + light.L);
        float spec = pow(max(dot(N, H), 0.0), shininess) * specularStrength;

        Lo += (albedo + (float3)spec) * light.radiance * NdotL * shadow;
    }

    float3 ambient = ambientColor.rgb * albedo;
    float3 emissive = surfaceEmissive(uv, emissionColor.rgb, litParams.z,
                                      flags.z != 0);
    return float4(ambient + Lo + emissive, alpha);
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
    specularRoughness = clamp(specularRoughness, 0.03, 1.0);
    float alphaR = specularRoughness * specularRoughness;

    float occlusion = surfaceParams.z;
    if (flags.w != 0)
        occlusion *= geometryOcclusionMap.Sample(geometryOcclusionSmp, uv).r;

    float specularWeight = specularParams.x;
    float baseDiffuseRoughness = specularParams.z;

    // Dielectric reflectance from the index of refraction, tinted and scaled by
    // the specular controls; metals reflect their own base colour instead.
    float dielectricF0 = phF0FromIor(max(specularParams.y, 1.0));
    float3 F0 = lerp(dielectricF0 * specularWeight * specularColor.rgb, albedo,
                     metalness);
    float3 energy = phEnergyCompensation(F0, NdotV, specularRoughness);

    float coatWeight = coatParams.x;
    float coatRoughness = clamp(coatParams.y, 0.03, 1.0);
    float coatAlpha = coatRoughness * coatRoughness;
    float coatF0 = phF0FromIor(max(coatParams.z, 1.0));
    // What the coat lets through, averaged over the hemisphere well enough for
    // a real-time layer: everything below is attenuated by it.
    float coatAttenuation =
        1.0 - coatWeight * coatF0 * (1.0 - phEnvBRDFApprox(NdotV, coatRoughness).y);

    float3 Lo = (float3)0.0;
    for (int i = 0; i < lightCount.x; ++i)
    {
        PhLightSample light;
        if (!phSampleLight(i, input.worldPos, light))
            continue;

        float NdotL = max(dot(N, light.L), 0.0);
        if (NdotL <= 0.0)
            continue;

        float shadow = phShadowFactor(i, input.worldPos, NdotL);
        if (shadow <= 0.0)
            continue;

        float3 H = normalize(V + light.L);
        float NdotH = max(dot(N, H), 0.0);
        float VdotH = max(dot(V, H), 0.0);

        float3 F = phFresnelSchlick(VdotH, F0);
        float D = phDistributionGGX(NdotH, alphaR);
        float Vis = phVisibilitySmithGGXCorrelated(NdotV, NdotL, alphaR);
        float3 specular = D * Vis * F * energy;

        float3 kD = ((float3)1.0 - F) * (1.0 - metalness);
        float diffuseTerm = phDiffuseOrenNayar(NdotL, NdotV, dot(light.L, V),
                                               baseDiffuseRoughness);
        float3 diffuse = kD * albedo * (diffuseTerm / PH_PI);

        float3 contribution = (diffuse + specular) * coatAttenuation;

        if (coatWeight > 0.0)
        {
            float coatF = coatF0 + (1.0 - coatF0) *
                          pow(clamp(1.0 - VdotH, 0.0, 1.0), 5.0);
            float coatD = phDistributionGGX(NdotH, coatAlpha);
            float coatVis =
                phVisibilitySmithGGXCorrelated(NdotV, NdotL, coatAlpha);
            contribution += (float3)(coatD * coatVis * coatF * coatWeight);
        }

        Lo += contribution * light.radiance * NdotL * shadow;
    }

    // Indirect light. With an environment bound this is real image-based
    // lighting: the diffuse half reads the cosine-convolved irradiance for the
    // surface normal, the specular half reads the reflection prefiltered at
    // this roughness and weights it by the analytic BRDF response. Without one
    // it falls back to the flat ambient colour, which is the same term with all
    // the direction thrown away.
    float3 ambient;
    if (phHasEnvironment())
    {
        float rotation = environmentParams.y;
        float3 envScale = environmentTint.rgb * environmentParams.x;

        float2 irradianceUv =
            phEnvEquirectangularUv(phEnvRotateAboutY(N, rotation));
        float3 irradiance =
            envIrradianceMap.SampleLevel(envIrradianceSmp, irradianceUv, 0).rgb *
            envScale;

        float3 R = reflect(-V, N);
        float2 reflectionUv =
            phEnvEquirectangularUv(phEnvRotateAboutY(R, rotation));
        // Roughness picks the mip: level 0 is the mirror, the last is fully
        // diffuse. Trilinear filtering blends between them.
        float mip = specularRoughness * max(environmentParams.z - 1.0, 0.0);
        float3 prefiltered =
            envReflectionMap.SampleLevel(envReflectionSmp, reflectionUv, mip).rgb *
            envScale;

        // Split sum: the prefiltered radiance times the BRDF's response over
        // the hemisphere. Fresnel here uses the roughness-aware form, so a
        // rough surface does not gain a rim it should not have.
        float3 F_ibl = F0 + (max((float3)(1.0 - specularRoughness), F0) - F0) *
                                pow(clamp(1.0 - NdotV, 0.0, 1.0), 5.0);
        float2 dfg = phEnvBRDFApprox(NdotV, specularRoughness);
        float3 specularIBL = prefiltered * (F_ibl * dfg.x + dfg.y);

        float3 kD_ibl = ((float3)1.0 - F_ibl) * (1.0 - metalness);
        float3 diffuseIBL = kD_ibl * albedo * irradiance;

        ambient = (diffuseIBL + specularIBL) * occlusion * coatAttenuation;
    }
    else
    {
        ambient = ambientColor.rgb * albedo * occlusion * coatAttenuation;
    }
    float3 emissive = surfaceEmissive(uv, emissionColor.rgb, surfaceParams.w,
                                      flags2.x != 0);
    return float4(ambient + Lo + emissive, alpha);
#endif

#endif // PH_SURFACE_UNLIT
}
