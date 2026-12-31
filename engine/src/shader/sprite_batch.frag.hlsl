// What sprite.frag.hlsl draws, with what differs between sprites of one texture
// coming from each (PhSpriteBatch2d).
#define PH_COLOR2D_SLOT b0
#include "color2d.hlsli"

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

struct Input
{
    float2 texCoord : TEXCOORD0;
    nointerpolation float4 part : TEXCOORD1; // as ColorBlock2d's texturePart
    nointerpolation float4 tint : TEXCOORD2;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const float2 uv = input.part.z > 0.0
        ? clamp(input.texCoord, input.part.xy, input.part.zw)
        : input.texCoord;
    float4 color = phTexelToTarget(phStraight(colorMap.Sample(colorSmp, uv))) *
                   phColorToTarget(input.tint);
    if (color.a < 0.001) discard;
    return phBlendOutput(color, input.position.xy);
}
