// A drawing of outlines (PhPictureShape2d), in the colours of its shapes or in
// one for all.
#include "color2d.hlsli"

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
    float4 oneColor; // w: 1 = instead of the shapes' own
};

struct Input
{
    float2 place : TEXCOORD0;
    nointerpolation float2 paint : TEXCOORD1;
    float4 position : SV_Position;
};

float4 colorAt(float along, int spread, float row)
{
    if (spread == 1) // there and back
        along = 1.0 - abs(frac(along * 0.5) * 2.0 - 1.0);
    else if (spread == 2) // over and over
        along = frac(along);

    // 16 bits of each: the finer half is as far again to the right.
    int2 size;
    colorMap.GetDimensions(size.x, size.y);
    size.x /= 2;
    const float place = saturate(along) * (size.x - 1);
    const int first = min((int)place, size.x - 2), y = (int)(row + 0.5);
    float4 colors[2];
    for (int i = 0; i < 2; ++i)
        colors[i] = (colorMap.Load(int3(first + i, y, 0)) * 256.0 +
                     colorMap.Load(int3(first + i + size.x, y, 0))) / 257.0;
    return lerp(colors[0], colors[1], place - first);
}

float4 main(Input input) : SV_Target
{
    // PhPictureShape2d::Kind
    int kind = (int)(input.paint.y + 0.5);
    float along = (kind & 1) != 0 ? length(input.place) : input.place.x;
    int spread = kind >> 1;
    // All of a gradient that is in the pixel, as gradient2d.hlsli has it: one
    // colour that ends where another begins has no steps then.
    float wide = min(length(float2(ddx(along), ddy(along))), 1.0);
    float4 color;
    if (wide > 1.0 / 4096.0)
    {
        const int count = 8;
        color = 0.0;
        for (int i = 0; i < count; ++i)
        {
            float4 one = colorAt(
                along + ((i + 0.5) / count - 0.5) * wide, spread, input.paint.x);
            color += float4(one.rgb * one.a, one.a) / count;
        }
        color.rgb /= max(color.a, 1e-6);
    }
    else
        color = colorAt(along, spread, input.paint.x);
    color.rgb = lerp(phTexelToTarget(color.rgb), phColorToTarget(oneColor.rgb),
                     oneColor.w);
    color *= phColorToTarget(tint);
    if (color.a < 0.001)
        discard;
    color = phBlendOutput(color);
    // One plain colour is as it is.
    return wide > 1e-6 && (oneColor.w < 1.0 || color.a < 1.0)
               ? phLightOutput(color, input.position.xy)
               : color;
}
