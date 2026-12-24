// A drawing (PhDrawingShape): each corner has the colour of its mark.
// Or a shade of a panel (PhPanelPainter): between its corners is what is between
// their colours.
#include "color2d.hlsli"

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
};

struct Input
{
    float4 color : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float4 color = phColorToTarget(input.color) * phColorToTarget(tint);
    if (color.a < 0.001)
        discard;
    return phBlendOutput(color);
}
