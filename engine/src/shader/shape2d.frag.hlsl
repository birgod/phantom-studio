// Solid fill colour modulated by the per-vertex feather alpha; composited over
// the canvas content with standard alpha blending.
#include "color2d.hlsli"

cbuffer TintBlock : register(b0, space3)
{
    float4 tint; // fill colour (rgb) + opacity (a)
    float4 params; // x: fade gamma
};

struct Input
{
    float alpha : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    // Smoothstep the linear feather ramp so its slope is zero where it meets the
    // solid interior (alpha 1) and the outer rim (alpha 0): no visible kink /
    // Mach band at the fade boundaries.
    float feather = pow(smoothstep(0.0, 1.0, input.alpha),
                        max(params.x, 0.01));
    float a = tint.a * feather;
    if (a < 0.001)
        discard;
    return phBlendOutput(float4(phColorToTarget(tint.rgb), a));
}
