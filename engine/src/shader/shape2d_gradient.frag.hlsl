// A shape filled with a gradient (PhVectorShapeMaterial2d), at the texture
// coordinates of its corners.
// PH_SHAPE_FADE: with a soft edge, as shape2d_sdf has one.
// PH_SHAPE_MIX: with as much of it, and another colour added, as its corners
// have it (shape2d_mixed.vert.hlsl).
#include "color2d.hlsli"
#include "gradient2d.hlsli" // rowX.w: the fade's gamma; or with PH_SHAPE_MIX
                            // rowX.w, rowY.w and how.w: a tint of all of it

#ifdef PH_SHAPE_FADE
Texture2D distanceField : register(t0, space2);
SamplerState distanceSampler : register(s0, space2);
#endif

struct Input
{
    float2 texCoord : TEXCOORD0;
#ifdef PH_SHAPE_MIX
    nointerpolation float2 kept : TEXCOORD1;
    nointerpolation float4 added : TEXCOORD2;
#endif
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    float4 color = phGradientColor(input.texCoord);
#ifdef PH_SHAPE_MIX
    color = color * input.kept.xxxy + input.added;
    color.rgb *= float3(rowX.w, rowY.w, asfloat(how.w));
#endif
    color.a *= focal.w;
#ifdef PH_SHAPE_FADE
    float coverage = distanceField.Sample(distanceSampler, input.texCoord).r;
    color.a *= pow(smoothstep(0.0, 1.0, coverage), max(rowX.w, 0.01));
#endif
    if (color.a < 0.001)
        discard;
    return phLightOutput(phBlendOutput(phColorToTarget(color)),
                         input.position.xy);
}
