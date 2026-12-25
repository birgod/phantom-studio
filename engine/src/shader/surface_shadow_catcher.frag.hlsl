// The shadow CG throws on something real: the stand-in for a floor shows nothing
// itself, only how much darker the scene's lights say it should be. A hole like
// a holdout where it is unshadowed, and a veil over what is behind it -- the
// camera's own frame -- where it is.

#define PH_SHADOW_TEX_REG t0
#define PH_SHADOW_SMP_REG s0
#define PH_COOKIE_TEX_REG t1
#define PH_COOKIE_SMP_REG s1
#define PH_OCCLUSION_TEX_REG t2
#define PH_OCCLUSION_SMP_REG s2
#define PH_LIGHTS_REG t3
#include "environment.hlsli"
#include "lighting.hlsli"

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
};

cbuffer MaterialBlock : register(b0, space3)
{
    float4 shadowColor; // rgb=linear colour of the shadow, a=strength
    float4 cameraPos;   // xyz=camera world position
};

float phLuminance(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

float4 main(Input input) : SV_Target
{
    float3 N = normalize(input.worldNormal);
    // Either side: a stand-in is seen from wherever the camera is.
    if (dot(N, cameraPos.xyz - input.worldPos) < 0.0)
        N = -N;

    // What the lights make of this surface with and without their shadows. The
    // ratio is the shadow, whatever the real surface's colour: that is already
    // in the frame. What no light source accounts for keeps it from going black.
    float3 unlit = phHasEnvironment()
                       ? environmentTint.rgb * environmentParams.x
                       : ambientColor.rgb;
    float open = phLuminance(unlit);
    // Also what stands on it keeps from it of the light from all round.
    const float occlusion = phAmbientOcclusion(input.worldPos);
    const float lamp = phLampOcclusion(occlusion);
    float shaded = open * occlusion;
    const float3 facet = phFacet(input.worldPos);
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
        float arriving = phLuminance(light.radiance) * NdotL;
        open += arriving;
        shaded += arriving * lamp * phShadowFactor(i, input.worldPos, NdotL, facet);
    }
    if (open <= 1e-6)
        return (float4)0.0;

    float remaining = lerp(1.0, saturate(shaded / open), shadowColor.a);
    // ⚠️ The ratio is of light, and the composite multiplies display-encoded
    // values: a layer's alpha is applied to a canvas that is never linearised. A
    // veil of 1 - ratio would make a half-lit floor come out at a fifth of its
    // light rather than half, so the ratio is encoded the way the frame is.
    float alpha = 1.0 - pow(remaining, 1.0 / 2.2);
    return float4(shadowColor.rgb * alpha, alpha); // premultiplied, as the scene is
}
