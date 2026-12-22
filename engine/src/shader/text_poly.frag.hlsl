#include "color2d.hlsli"

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
};

float4 main() : SV_Target
{
    float4 outColor = phColorToTarget(tint);
    if (outColor.a < 0.001) discard;
    return phBlendOutput(outColor);
}
