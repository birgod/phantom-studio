// A drawing (PhDrawingShape): each corner has the colour of its mark.
#include "color2d.hlsli"

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
};

struct Input
{
    nointerpolation float4 color : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float4 color = phColorToTarget(input.color) * phColorToTarget(tint);
    if (color.a < 0.001)
        discard;
    return phBlendOutput(color);
}
