// The textured 2D material, compiled three ways (see SHADER_VARIANTS):
//   sprite            texture * tint
//   sprite_grade      + colour correction     (PH_SPRITE_GRADE)
//   sprite_grade_lut  + a lookup table too    (PH_SPRITE_GRADE PH_SPRITE_LUT)
//   sprite_view       a canvas in a view of 8 bits, premultiplied
//                                             (PH_SPRITE_VIEW)
//
// Variants rather than a branch because the sampler count is part of the
// pipeline: a shader that declares the table needs one bound, whether or not
// it reads it.

#include "color2d.hlsli"
#ifdef PH_SPRITE_GRADE
#include "coloradjust.hlsli"
#endif
#ifdef PH_SPRITE_VIEW
#include "made_smaller.hlsli"
#endif

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);
#ifdef PH_SPRITE_LUT
Texture2D lutMap : register(t1, space2);
SamplerState lutSmp : register(s1, space2);
#endif

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
    int4 flags; // flags.x: 1 = sample texture, 0 = tint only
#ifdef PH_SPRITE_GRADE
    float4 gradeR;      // rows of the correction matrix: xyz coefficients,
    float4 gradeG;      // w offset
    float4 gradeB;
    float4 gradeParams; // x: 1 / gamma, y: how much of the table (0..1)
    float4 lutGrid;     // x: table size, y: tile columns, z: tile rows
#endif
};

struct Input
{
    float2 texCoord : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
#ifdef PH_SPRITE_VIEW
    const float4 texel = phMadeSmaller(colorMap, colorSmp, input.texCoord);
#else
    const float4 texel = colorMap.Sample(colorSmp, phInPart(input.texCoord));
#endif
    float4 texColor = flags.x != 0 ? phStraight(texel) : (float4)1.0;
#ifdef PH_SPRITE_GRADE
    // The picture is corrected, then tinted: a tint applied first would move
    // with the contrast pivot, and a layer fading out would change colour on
    // the way. Corrected as a signal, whatever the texture holds: the grade's
    // pivot and gamma are about what the eye sees.
    float3 graded = phColorAdjust(phTexelToSignal(texColor.rgb), gradeR, gradeG,
                                  gradeB, gradeParams.x);
#ifdef PH_SPRITE_LUT
    PhColorLutTaps taps = phColorLutTaps(graded, lutGrid.xyz);
    float3 looked = lerp(lutMap.SampleLevel(lutSmp, taps.uvLow, 0.0).rgb,
                         lutMap.SampleLevel(lutSmp, taps.uvHigh, 0.0).rgb,
                         taps.blend);
    graded = lerp(graded, looked, gradeParams.y);
#endif
    texColor.rgb = phSignalToTarget(graded);
#else
    texColor = phTexelToTarget(texColor);
#endif
    float4 outColor = texColor * phColorToTarget(tint);
    if (outColor.a < 0.001) discard;
#ifdef PH_SPRITE_VIEW
    outColor.rgb *= outColor.a;
    // One of 8 bits too: made smaller or larger it has values between its steps.
    // Those it has as it is stay.
    if (!phTargetLinear())
        outColor = phLightTo8(outColor, input.position.xy);
    return outColor;
#else
    return phBlendOutput(outColor, input.position.xy);
#endif
}
