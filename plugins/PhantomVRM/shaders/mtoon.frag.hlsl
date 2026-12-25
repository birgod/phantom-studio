// VRM's toon shader, MToon, as VRMC_materials_mtoon 1.0 describes it: each
// light steps the surface from its shade colour to its lit colour, as sharply
// as shadingToony says; the light from everywhere is evened out by
// giEqualization; a rim and a matcap are added on top. Built twice: the
// surface, and with PH_MTOON_OUTLINE its outline, coloured by outlineColor
// and as much of the surface's light as outlineLightingMix says.

// The material's eight maps, then the environment's two, then the shadow and
// cookie atlases lighting.hlsli declares (PhVrmMToonMaterial3dResource's
// fragmentSamplerCount: 12).
#define PH_SHADOW_TEX_REG t10
#define PH_SHADOW_SMP_REG s10
#define PH_COOKIE_TEX_REG t11
#define PH_COOKIE_SMP_REG s11
#include "environment.hlsli"
#include "lighting.hlsli"
#define PH_FOG_REG b2
#define PH_FOG_SPACE space3
#include "fog.hlsli"

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
    bool frontFace : SV_IsFrontFace;
};

Texture2D baseColorMap : register(t0, space2);
SamplerState baseColorSmp : register(s0, space2);
Texture2D shadeMultiplyMap : register(t1, space2);
SamplerState shadeMultiplySmp : register(s1, space2);
Texture2D shadingShiftMap : register(t2, space2);
SamplerState shadingShiftSmp : register(s2, space2);
Texture2D normalMap : register(t3, space2);
SamplerState normalSmp : register(s3, space2);
Texture2D emissiveMap : register(t4, space2);
SamplerState emissiveSmp : register(s4, space2);
Texture2D matcapMap : register(t5, space2);
SamplerState matcapSmp : register(s5, space2);
Texture2D rimMultiplyMap : register(t6, space2);
SamplerState rimMultiplySmp : register(s6, space2);
Texture2D uvAnimationMaskMap : register(t7, space2);
SamplerState uvAnimationMaskSmp : register(s7, space2);
Texture2D envIrradianceMap : register(t8, space2);
SamplerState envIrradianceSmp : register(s8, space2);
Texture2D envReflectionMap : register(t9, space2);
SamplerState envReflectionSmp : register(s9, space2);

// Must match MToonBlock in PhVrmMToonMaterial3dResource.cpp.
cbuffer MaterialBlock : register(b0, space3)
{
    float4 baseColor;     // rgb, a=opacity
    float4 shadeColor;    // rgb, a=shadingToony
    float4 shading;       // x=shift, y=shift map scale, z=giEqualization,
                          // w=normal map scale
    float4 emissive;      // rgb
    float4 matcapColor;   // rgb
    float4 rimColor;      // rgb, a=rimLightingMix
    float4 rim;           // x=fresnel power, y=lift
    float4 outlineColor;  // rgb, a=outlineLightingMix
    float4 uvTransform;   // xy=scale, zw=offset
    float4 uvAnimation;   // x=scroll x, y=scroll y, z=rotation (turns), w=time
    float4 cameraPos;     // xyz=camera world position
    float4 alpha;         // x=cutoff (0: none), y=1 when blended
    int4 maps;            // x: bit per map, in register order
};

bool hasMap(int bit) { return ((maps.x >> bit) & 1) != 0; }

float3 decoded(float3 c) { return pow(max(c, 0.0), 2.2); }

float2 surfaceUv(Input input)
{
    float2 uv = input.texCoord * uvTransform.xy + uvTransform.zw;
    float mask = hasMap(7) ? uvAnimationMaskMap.Sample(uvAnimationMaskSmp, uv).b
                           : 1.0;
    float t = uvAnimation.w * mask;
    uv += uvAnimation.xy * t;
    // Turns about the middle of the texture.
    float angle = uvAnimation.z * t * 6.28318530718;
    float s = sin(angle), c = cos(angle);
    uv = mul(float2x2(c, -s, s, c), uv - 0.5) + 0.5;
    return uv;
}

// Tangent frame from screen-space derivatives, as the engine's surfaces do.
float3 surfaceNormal(Input input, float2 uv)
{
    float3 N = normalize(input.worldNormal);
    if (!input.frontFace)
        N = -N;
    if (!hasMap(3))
        return N;
    float3 t = normalMap.Sample(normalSmp, uv).xyz * 2.0 - 1.0;
    t.xy *= shading.w;
    float3 Q1 = ddx(input.worldPos);
    float3 Q2 = ddy(input.worldPos);
    float2 st1 = ddx(uv);
    float2 st2 = ddy(uv);
    float3 T = normalize(Q1 * st2.y - Q2 * st1.y);
    float3 B = -normalize(cross(N, T));
    return normalize(mul(normalize(t), float3x3(T, B, N)));
}

// The light from everywhere in a direction: the environment, or the flat
// ambient colour without one.
float3 indirect(float3 N)
{
    if (!phHasEnvironment())
        return ambientColor.rgb;
    float2 uv = phEnvEquirectangularUv(phEnvRotateAboutY(N, environmentParams.y));
    return envIrradianceMap.SampleLevel(envIrradianceSmp, uv, 0).rgb *
           environmentTint.rgb * environmentParams.x;
}

float linearStep(float a, float b, float x)
{
    return saturate((x - a) / max(b - a, 1e-4));
}

float4 main(Input input) : SV_Target
{
    float2 uv = surfaceUv(input);
    float4 base = baseColorMap.Sample(baseColorSmp, uv);
    float3 lit = decoded(base.rgb) * baseColor.rgb * input.vertexColor.rgb;
    float opacity = base.a * baseColor.a * input.vertexColor.a;
    if (alpha.x > 0.0 && opacity < alpha.x)
        discard;
    if (alpha.y < 0.5)
        opacity = 1.0;

    float3 N = surfaceNormal(input, uv);
    float3 V = normalize(cameraPos.xyz - input.worldPos);
    float3 shade = shadeColor.rgb * decoded(shadeMultiplyMap.Sample(shadeMultiplySmp, uv).rgb);
    float shift = shading.x;
    if (hasMap(2))
        shift += shadingShiftMap.Sample(shadingShiftSmp, uv).r * shading.y;
    float toony = shadeColor.a;
    const float3 facet = phFacet(input.worldPos);

    // Each light steps from the shade colour to the lit one; only the first
    // brings the shade, so a second light does not shade the first's light.
    // A light's colour is its radiance over pi: the engine's lights are
    // physical, and a lambert surface under one of intensity pi shows its
    // albedo -- MToon's light of colour 1.
    float3 direct = (float3)0.0;
    float3 lightColor = (float3)0.0;
    for (int i = 0; i < lightCount.x; ++i)
    {
        PhLightSample light;
        if (!phSampleLight(i, input.worldPos, light))
            continue;
        float NdotL = dot(N, light.L);
        float step = linearStep(-1.0 + toony, 1.0 - toony, NdotL + shift);
        step *= phShadowFactor(i, input.worldPos, saturate(NdotL), facet);
        float3 color = light.radiance / 3.14159265359;
        direct += (i == 0 ? lerp(shade, lit, step) : lit * step) * color;
        lightColor += color;
    }

    // The light from everywhere, evened out towards its average over all
    // directions as far as giEqualization says.
    float3 even = 0.5 * (indirect(float3(0.0, 1.0, 0.0)) +
                         indirect(float3(0.0, -1.0, 0.0)));
    float3 gi = lerp(indirect(N), even, shading.z) * lit;
    float3 color = direct + gi;

#ifdef PH_MTOON_OUTLINE
    return float4(phFogged(outlineColor.rgb * lerp((float3)1.0, color, outlineColor.a),
                           input.worldPos), opacity);
#else
    // The matcap from the normal as the camera sees it; the rim at the edge
    // of the silhouette.
    float3 right = normalize(cross(float3(0.0, 1.0, 0.0), V) + float3(1e-5, 0.0, 0.0));
    float3 up = cross(V, right);
    float2 matcapUv = float2(dot(N, right), -dot(N, up)) * 0.5 + 0.5;
    float3 rimLight = matcapColor.rgb *
                      (hasMap(5) ? decoded(matcapMap.Sample(matcapSmp, matcapUv).rgb)
                                 : (float3)0.0);
    rimLight += rimColor.rgb * pow(saturate(1.0 - dot(N, V) + rim.y), max(rim.x, 1e-4));
    rimLight *= decoded(rimMultiplyMap.Sample(rimMultiplySmp, uv).rgb);
    rimLight *= lerp((float3)1.0, lightColor + even, rimColor.a);

    float3 emission = emissive.rgb * decoded(emissiveMap.Sample(emissiveSmp, uv).rgb);
    return float4(phFogged(color + rimLight + emission, input.worldPos), opacity);
#endif
}
